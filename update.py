"""Merge the newest stable Telegram Desktop tag and build Windows x64."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys


UPSTREAM = 'https://github.com/telegramdesktop/tdesktop.git'
BRANCH = 'codex/custom'


def git(*args):
    return subprocess.check_output(['git', *args], text=True).strip()


def latest_stable():
    tags = git('ls-remote', '--tags', '--refs', UPSTREAM, 'v*')
    candidates = []
    for line in tags.splitlines():
        oid, ref = line.split()
        match = re.fullmatch(r'refs/tags/v([0-9]+)\.([0-9]+)\.([0-9]+)', ref)
        if match:
            candidates.append((tuple(map(int, match.groups())), ref, oid))

    for _, ref, oid in sorted(candidates, reverse=True):
        if subprocess.run(['git', 'cat-file', '-e', oid]).returncode:
            git('fetch', '--no-tags', '--no-recurse-submodules', UPSTREAM, ref)
            if git('rev-parse', 'FETCH_HEAD') != oid:
                sys.exit(f'{ref} changed while fetching. Please retry.')
        version = git('show', f'{oid}:Telegram/build/version')
        fields = dict(line.split(None, 1) for line in version.splitlines()
                      if line.strip())
        if fields.get('BetaChannel') == fields.get('AlphaVersion') == '0':
            tag = ref.removeprefix('refs/tags/')
            if tag != 'v' + fields['AppVersionStr']:
                sys.exit(f'Version metadata does not match {tag}.')
            return tag, oid
    sys.exit('No stable Telegram Desktop release tag found.')


def native_tools():
    installer = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer'
    vs = subprocess.check_output([
        installer / 'vswhere.exe', '-latest', '-products', '*',
        '-requires', 'Microsoft.VisualStudio.Component.VC.CMake.Project',
        '-property', 'installationPath', '-utf8',
    ], encoding='utf-8').strip()
    setup = Path(vs) / 'VC/Auxiliary/Build/vcvars64.bat'
    if not vs or not setup.is_file():
        sys.exit('Missing Visual Studio C++ tools. See docs/custom-windows.md.')
    env = subprocess.check_output(
        f'call "{setup}" 10.0.26100.0 -vcvars_ver=14.44 >nul && set',
        shell=True, text=True)
    for line in env.splitlines():
        name, sep, value = line.partition('=')
        if name and sep and os.environ.get(name) != value:
            os.environ[name] = value
    if (os.environ.get('Platform') != 'x64'
            or not os.environ.get('VCToolsVersion', '').startswith('14.44.')):
        sys.exit('MSVC 14.44 x64 is required.')
    os.environ['PATH'] = str(Path(sys.executable).parent) + os.pathsep + os.environ['PATH']
    os.environ['ForceImportBeforeCppProps'] = str(Path('tools/msvc-14.44.props').resolve())
    os.environ.pop('PSModulePath', None)
    print('Using x64 MSVC', os.environ['VCToolsVersion'], 'and SDK',
          os.environ['WindowsSDKVersion'].rstrip('\\'), flush=True)


def build(*command):
    subprocess.run([
        sys.executable, '.agents/skills/process-inbox/scripts/workspace.py',
        'build-wait',
    ], check=True)
    subprocess.run(command, check=True)


def main():
    os.chdir(Path(__file__).resolve().parent)
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--check', action='store_true',
                      help='Check tools and stable tag without merging or building')
    mode.add_argument('--build-only', action='store_true',
                      help='Build local edits without updating Git')
    parser.add_argument('--debug', action='store_true', help='Build Debug instead of Release')
    args = parser.parse_args()
    native_tools()
    if not args.build_only:
        tag, oid = latest_stable()
        print(f'Latest stable Telegram Desktop release is {tag} ({oid[:12]}).', flush=True)
        if args.check:
            return
        if git('branch', '--show-current') != BRANCH:
            sys.exit(f'Switch to {BRANCH} before updating.')
        if git('status', '--porcelain', '-uno', '--ignore-submodules=none'):
            sys.exit('Commit or stash local changes before updating, or use --build-only.')
    if Path(git('rev-parse', '--git-path', 'MERGE_HEAD')).exists() or git('ls-files', '-u'):
        sys.exit('Finish or abort the pending merge before building.')

    if not args.build_only:
        subprocess.run([
            'git', 'merge', '--no-edit', '--no-overwrite-ignore',
            '-m', f'Merge Telegram Desktop {tag}', oid,
        ], check=True)
        git('submodule', 'sync', '--recursive')
        git('submodule', 'update', '--init', '--recursive')

    os.environ['SKIP_DUMPSYMS'] = '1'
    build(sys.executable, 'Telegram/build/prepare/prepare.py', 'silent')

    api_id = os.getenv('TDESKTOP_API_ID', '')
    api_hash = os.getenv('TDESKTOP_API_HASH', '')
    local = Path('telegram.local.json')
    if not api_id and not api_hash and local.exists():
        try:
            data = json.loads(local.read_text(encoding='utf-8-sig'))
            api_id, api_hash = str(data['api_id']), str(data['api_hash'])
        except (ValueError, KeyError, TypeError):
            sys.exit('Check api_id and api_hash in telegram.local.json.')
    if api_id or api_hash:
        if not re.fullmatch('[1-9][0-9]*', api_id) or not re.fullmatch('[0-9a-fA-F]{32}', api_hash):
            sys.exit('Set both TDESKTOP_API_ID and TDESKTOP_API_HASH correctly.')
        credentials = [
            '-DTDESKTOP_API_TEST=OFF', f'-DTDESKTOP_API_ID={api_id}',
            f'-DTDESKTOP_API_HASH={api_hash}',
        ]
    else:
        print('Using Telegram test credentials for local testing only.', flush=True)
        credentials = ['-DTDESKTOP_API_TEST=ON']

    config = 'Debug' if args.debug else 'Release'
    build(sys.executable, 'Telegram/configure.py', '-G', 'Ninja Multi-Config',
          '-DCMAKE_CONFIGURATION_TYPES=Debug;Release', '-DDESKTOP_APP_SPECIAL_TARGET=win64',
          '-DDESKTOP_APP_ENABLE_LTO:BOOL=OFF', '-DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON',
          '-DDESKTOP_APP_DISABLE_AUTOUPDATE=ON', *credentials)
    cache = Path('out/CMakeCache.txt').read_text(encoding='utf-8').splitlines()
    if 'DESKTOP_APP_ENABLE_LTO:BOOL=OFF' not in cache:
        sys.exit('Expected LTO to be disabled.')
    output = Path('out') / config
    if config == 'Release' and not (output / 'tdata').exists():
        (output / 'TelegramForcePortable').mkdir(parents=True, exist_ok=True)
    build('cmake', '--build', 'out', '--config', config, '--target', 'Telegram')
    print('Built', (output / 'Telegram.exe').resolve(strict=True))


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(f'{error.cmd[0]} failed with exit code {error.returncode}.')

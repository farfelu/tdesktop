"""Merge the newest stable Telegram Desktop tag and build Windows x64."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


UPSTREAM = 'https://github.com/telegramdesktop/tdesktop.git'
BRANCH = 'codex/custom'
PRODUCTION = Path(r'D:\Programs\Telegram')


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


def close_production(exe):
    script = """
        $ErrorActionPreference = 'Stop'
        $exe = $env:TDESKTOP_PRODUCTION_EXE
        $client = Get-Process -Name Telegram -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $exe }
        if ($client) {
            $quit = Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) -ArgumentList '-quit' -WindowStyle Hidden -PassThru
            foreach ($process in $client) {
                if (!$process.WaitForExit(30000)) {
                    throw "Close $exe from the system tray and run the updater again."
                }
            }
            if (!$quit.WaitForExit(10000)) { throw 'Timeout closing the client.' }
        }
        exit 0
    """
    subprocess.run(
        ['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
        env=dict(os.environ, TDESKTOP_PRODUCTION_EXE=str(exe)), check=True)


def deploy(output, target):
    exe = target / 'Telegram.exe'
    profile = target / 'TelegramForcePortable'
    if exe.exists() and not (profile.is_dir() and (target / 'update.bat').is_file()):
        sys.exit(f'Unmanaged installation at {target}. Leaving it untouched.')
    target.mkdir(parents=True, exist_ok=True)
    profile.mkdir(exist_ok=True)
    backup = target / 'previous'
    with tempfile.TemporaryDirectory(dir=target, prefix='.build-') as folder:
        stage = Path(folder)
        shutil.copy2(output / exe.name, stage / exe.name)
        shutil.copytree(output / 'modules', stage / 'modules',
                        ignore=shutil.ignore_patterns('*.pdb'))
        launcher = Path(__file__).with_name('update.bat').resolve(strict=True)
        (stage / 'update.bat').write_text(f'@"{launcher}" %*\n', encoding='ascii')
        files = [file.relative_to(stage) for file in (stage / 'modules').rglob('*')
                 if file.is_file()]
        files.extend([Path('update.bat'), Path(exe.name)])
        if exe.exists():
            print('Closing the production client and backing up its program files.', flush=True)
            close_production(exe)
        for name in files:
            if (target / name).exists():
                saved = backup / name
                saved.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(target / name, saved)
        replaced = []
        try:
            for name in files:
                dest = target / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                existed = dest.exists()
                (stage / name).replace(dest)
                replaced.append((name, existed))
        except OSError:
            for name, existed in reversed(replaced):
                if existed:
                    shutil.copy2(backup / name, target / name)
                else:
                    (target / name).unlink()
            raise
    print('Deployed', exe, flush=True)
    subprocess.Popen([exe], cwd=target, creationflags=subprocess.DETACHED_PROCESS,
                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    os.chdir(Path(__file__).resolve().parent)
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--check', action='store_true',
                      help='Check tools and stable tag without merging or building')
    mode.add_argument('--build-only', action='store_true',
                      help='Build local edits without updating Git')
    parser.add_argument('--debug', action='store_true', help='Build Debug instead of Release')
    parser.add_argument('--deploy', action='store_true',
                        help='Install a successful Release build and launch it')
    args = parser.parse_args()
    if args.deploy and (args.debug or args.check):
        parser.error('--deploy requires a Release build')
    native_tools()
    if not args.build_only:
        tag, oid = latest_stable()
        print(f'Latest stable Telegram Desktop release is {tag} ({oid[:12]}).', flush=True)
        ancestry = subprocess.run(['git', 'merge-base', '--is-ancestor', oid, 'HEAD'])
        if ancestry.returncode not in (0, 1):
            ancestry.check_returncode()
        merged = ancestry.returncode == 0
        if merged:
            print(f'{tag} is already included in HEAD. No merge needed.', flush=True)
        if args.check:
            return
        if git('branch', '--show-current') != BRANCH:
            sys.exit(f'Switch to {BRANCH} before updating.')
        if git('status', '--porcelain', '-uno', '--ignore-submodules=none'):
            sys.exit('Commit or stash local changes before updating, or use --build-only.')
    if Path(git('rev-parse', '--git-path', 'MERGE_HEAD')).exists() or git('ls-files', '-u'):
        sys.exit('Finish or abort the pending merge before building.')

    if not args.build_only:
        if not merged:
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
        if args.deploy:
            sys.exit('Set your personal API credentials before deploying.')
        print('Using Telegram test credentials for local testing only.', flush=True)
        credentials = ['-DTDESKTOP_API_TEST=ON']

    config = 'Debug' if args.debug else 'Release'
    build(sys.executable, 'Telegram/configure.py', '-G', 'Ninja Multi-Config',
          '-DCMAKE_CONFIGURATION_TYPES=Debug;Release', '-DDESKTOP_APP_SPECIAL_TARGET=win64',
          '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT:STRING=$<$<CONFIG:Debug>:ProgramDatabase>',
          '-DDESKTOP_APP_ENABLE_LTO:BOOL=OFF', '-DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON',
          '-DDESKTOP_APP_DISABLE_AUTOUPDATE=ON', *credentials)
    cache = Path('out/CMakeCache.txt').read_text(encoding='utf-8').splitlines()
    if 'DESKTOP_APP_ENABLE_LTO:BOOL=OFF' not in cache:
        sys.exit('Expected LTO to be disabled.')
    if args.deploy and not {
        'TDESKTOP_API_TEST:BOOL=OFF',
        'DESKTOP_APP_DISABLE_AUTOUPDATE:BOOL=ON',
    }.issubset(cache):
        sys.exit('Expected personal credentials and disabled automatic updates.')
    output = Path('out') / config
    if config == 'Release' and not (output / 'tdata').exists():
        (output / 'TelegramForcePortable').mkdir(parents=True, exist_ok=True)
    build('cmake', '--build', 'out', '--config', config, '--target', 'Telegram')
    print('Built', (output / 'Telegram.exe').resolve(strict=True))
    if args.deploy:
        deploy(output, PRODUCTION)


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(f'{error.cmd[0]} failed with exit code {error.returncode}.')
    except OSError as error:
        sys.exit(str(error))

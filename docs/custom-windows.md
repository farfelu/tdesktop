# Updating your Windows x64 build

Launch `D:\Programs\Telegram\Telegram.exe` for daily use. Double-click
`D:\Programs\Telegram\update.bat` or the checkout's `update.bat` to merge the
latest stable tag, build, install and launch it. Both launchers use the same
checkout. Keep the checkout and its sibling build caches in place.

The production client checks GitHub's latest Telegram Desktop release
about 30 seconds after opening and every eight hours while running. It
checks the version file on newer tags and shows one reminder per newer
stable version. A failed connection or locked window delays the check.
Only release metadata is fetched. The built-in installer is disabled.

You can keep using the production client during the build. After a successful
build, the script stages the new program files and asks only the production
client to quit. Finish calls before updating. If it can't close normally,
exit that client from the system tray and rerun the updater. A failed build
leaves the running installation alone.

The updater replaces `Telegram.exe`, files under `modules`, and the local
`update.bat` launcher. It keeps the replaced program files in
`D:\Programs\Telegram\previous` and restores them on a replacement error.
It never copies or replaces `TelegramForcePortable` during deployment.
This folder holds your local account sessions, settings and sticker history.
The program backup does not back up this data.

The script uses Git, Python 3.10 and Visual Studio with MSVC 14.44 x64,
Windows SDK 10.0.26100.0 and C++ CMake tools. It loads the x64 developer
environment itself. You can also run these commands from PowerShell.

| Command | What it does |
| --- | --- |
| `py -3.10 update.py --check` | Check the toolchain and find the latest stable tag without merging or building. |
| `py -3.10 update.py --build-only` | Build your local files, including uncommitted edits, without updating the checkout. |
| `py -3.10 update.py --build-only --debug` | Build the local Debug client in `out/Debug`. |
| `py -3.10 update.py` | Merge the latest stable tag into `codex/custom`, sync pinned submodules and build without deploying. |
| `update.bat` | Merge, build Release, deploy to `D:\Programs\Telegram` and launch. |
| `update.bat --build-only --deploy` | Build and deploy the current checkout without merging. |

Keep the script and your feature changes committed on `codex/custom`.
The updater reads tags from the official Telegram Desktop repository,
orders numeric `vX.Y.Z` versions and skips tags marked beta or alpha in
`Telegram/build/version`. It never pulls a development branch or pushes.
If the release commit is already in the current branch's history, the
updater reports that and skips the merge. It still syncs submodules and
builds the current checkout so local fixes reach the installation. Use
`update.bat --check` to check the release without building or deploying.

Release builds omit MSVC debug information and link with `/DEBUG:NONE`
to avoid the linker database size limit. Debug builds keep their symbols.
The first update with this setting can recompile all Release objects.

The updater stops for pending tracked edits or a merge conflict. Resolve conflicts
and run `git merge --continue`, or cancel with `git merge --abort`.
After resolving a conflict, sync changed submodules with
`git submodule sync --recursive` and `git submodule update --init --recursive`
before rerunning. A failed build leaves a successful merge in place.

The first build runs Telegram's dependency preparation, including patched
Qt, FFmpeg and WebRTC. Allow time and disk space for these builds. Treat
`../Libraries/win64` and `../ThirdParty` as build caches. Preparation
reuses unchanged stages and automatically replaces stale ones. Keep your
own changes out of those directories.

## Using the client

For regular use, get your [API credentials](https://my.telegram.org/apps).
Save them in `telegram.local.json` in the checkout root and rebuild. Keep
the file, build logs, generated files and executable private. The credentials
are compiled into the application. Git ignores `*.local.json`.

```json
{
  "api_id": "",
  "api_hash": ""
}
```

The environment variables `TDESKTOP_API_ID` and `TDESKTOP_API_HASH` take
precedence. If both pairs are blank, the build uses [limited test
credentials](api_credentials.md), which can cause login errors.

Production deployment requires personal credentials. Sign in once in the
production client. It uses its own profile, separate from the installed
Telegram and the development builds. On a new development Release build
the script creates `out/Release/TelegramForcePortable`.
Keep that folder with the executable. It holds the custom client's login,
settings and cache in its own `tdata` folder. Sign in separately. The
installed client keeps its own profile. If the Release folder already
contains a local `tdata`, the script preserves that layout. Keep your
profile safe when cleaning or moving build outputs.

## Popular and recent stickers

The chat sticker picker starts with Favorites, then Popular and Recently
used. Popular appears when a sticker reaches 11 sends in this client. It
shows up to 40 stickers by send count, with the most recent send breaking
ties. Recently used shows up to 40 other stickers, newest first. Favorites
are excluded from both sections. Hover over a sticker in either section
to see its local count.

The first list can include existing Telegram recents with a count of zero.
This client counts sends when you initiate them, even if delivery later
fails. It saves the history separately for each account in the local
profile. Right-click a sticker and select **Remove from Popular** or
**Remove from Recent** to forget its local count and position. Sending it
again starts at one. Telegram's regular cloud history and its clear action
in Settings remain separate from this local history.

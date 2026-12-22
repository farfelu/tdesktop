# Updating your Windows x64 build

Double-click `update.bat` in File Explorer to merge the latest stable tag
and build `out/Release/Telegram.exe`. The built-in updater is disabled.
Close the custom client before rebuilding so Windows can replace its files.

The script uses Git, Python 3.10 and Visual Studio with MSVC 14.44 x64,
Windows SDK 10.0.26100.0 and C++ CMake tools. It loads the x64 developer
environment itself. You can also run these commands from PowerShell.

| Command | What it does |
| --- | --- |
| `py -3.10 update.py --check` | Check the toolchain and find the latest stable tag without merging or building. |
| `py -3.10 update.py --build-only` | Build your local files, including uncommitted edits, without updating the checkout. |
| `py -3.10 update.py --build-only --debug` | Build the local Debug client in `out/Debug`. |
| `py -3.10 update.py` | Merge the latest stable tag into `codex/custom`, sync pinned submodules and build. |

Keep the script and your feature changes committed on `codex/custom`.
The updater reads tags from the official Telegram Desktop repository,
orders numeric `vX.Y.Z` versions and skips tags marked beta or alpha in
`Telegram/build/version`. It never pulls a development branch or pushes.
It stops for pending tracked edits or a merge conflict. Resolve conflicts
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

On a new Release build the script creates `out/Release/TelegramForcePortable`.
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

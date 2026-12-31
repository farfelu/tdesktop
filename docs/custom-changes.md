# Custom Telegram Desktop for Windows

This document describes the local `codex/custom` fork at the Telegram Desktop
[7.6.0 release](https://github.com/telegramdesktop/tdesktop/releases/tag/v7.6.0).
It covers the Windows updater, local sticker ranking, conversation statistics,
Archive visibility and release integration. For everyday use and
installation paths, see [Updating your Windows x64 build](custom-windows.md).

## Reproduce the source

| Revision | Purpose |
| --- | --- |
| `v7.5.4` | Previous upstream baseline |
| `e89c04bee2` | Windows x64 updater and toolchain setup |
| `798c161400` | Local sticker history, sorting and picker UI |
| `8ab08726e2` | Deployment, backup and release reminders |
| `e6ca3c2c3d` | Complete statistics feature, including cache and scope filters |
| `v7.6.0` at `9c7a5c6e2981217889822d18931b10a25316fadd` | Official stable release, version 7006000 |
| `a29db9b2f55a6fb536f55454e9b71eec311628a8` | Integrated 7.6.0 source with both merge conflicts resolved |
| `60034fee85` | Colorful fallback for muted profile photos and top-ten sticker grids |
| `fb26fe3517` | Skip already merged releases and omit Release debug symbols |
| `f5ee47fb7b` | Direct-message account scans, progress, language rankings and interactive reports |
| `808d6af6f1` | Account statistics below Night Mode in the main menu |
| `1b61bc2952` | Light and dark report themes and profile photo preloading |
| `ebb7347dd7` | Per-sticker rankings of senders and recipients |
| `a8f9be3bba` | Export and scan actions in the report header |
| `3b3c62feb0` | Keep Archive in the main menu during chat list reordering |
| `0ed43c5de6` | Persistent account statistics and migration from the shared cache |
| `b0d53e4ae5` | Separate counts for reused, updated and fully scanned chats |

The custom commits are local. A fresh clone from Telegram contains only the
official side of the history. To export the integrated source changes from
this checkout, run the following at its root. Git writes the patch directly
so PowerShell cannot change its encoding.

```powershell
git diff --binary --full-index --output=custom-7.6.0.patch v7.6.0 b0d53e4ae5 -- . ':(exclude)docs/custom-changes.md'
```

Keep a copy of the patch outside the checkout alongside this document.
It contains the complete 30-file implementation delta, including the updater
and its guide. It excludes ignored credentials, account data, dependencies
and build products. Applying it to a clean 7.6.0 index produced Git tree
`9ed0f9a900fd693cb81bf5dfe8c3daea7433269c`, matching the updated code.

To replay it in a separate clean checkout, copy the patch into the parent
directory first. Use a new directory beside the build caches.

```powershell
git clone --branch v7.6.0 https://github.com/telegramdesktop/tdesktop.git tdesktop-replay
Set-Location tdesktop-replay
git switch -c codex/custom
git rev-parse HEAD
git apply --check ../custom-7.6.0.patch
git apply --index ../custom-7.6.0.patch
git diff --cached --check
git diff --cached --stat
git write-tree
git submodule sync --recursive
git submodule update --init --recursive
```

Check the official commit against the table before applying and compare
`git write-tree` with the tree above after applying. Review and
commit the staged changes before using the updater's merge mode. A patch
replay reproduces file contents. To preserve the original commit history
as well, retain the original local branch or a Git bundle of it.

## Conversation statistics

### Entry points and scope

Open **Main menu > Statistics** directly below **Night Mode**, or choose
**Show conversation statistics** from an eligible chat's menu. Each opens
an independent Telegram window with standard minimize, maximize, resize
and close controls. A scan continues when the window loses focus or is
minimized. Closing the window cancels its requests. Locking Telegram or
ending the account session closes the view.

| Conversation | Account scan | Individual scan |
| --- | --- | --- |
| Direct conversation with another person | Included | Available |
| Bot, service account or Saved Messages | Excluded | Available if eligible |
| Basic group, supergroup or forum | Excluded | Available |
| Read-only group or broadcast channel, including a broadcast you administer | Excluded | Available if eligible |
| Archived chat | Excluded | Available if eligible |
| Protected chat, Replies, verification codes or migrated source chat | Excluded | No separate report |

The account scan requests main-folder dialogs with folder ID 0 on every
page. It checks the returned folder again, deduplicates peers and retains
pinned chats from the first page. Only direct chats with other people reach the cache or history
lookup. This also excludes old cached group summaries from the account
report. A topic menu has no separate report.

The scanner reads available server history in pages of 100, newest first.
For a migrated group it follows the predecessor when allowed. Count normal
messages, omit service events and messages marked as protected, and count
Saved Messages as outgoing. Unavailable or deleted history cannot be
reconstructed. **Stop and show results** displays partial results. A failed
request also marks the report partial. When Telegram requests a flood wait,
show the delay and retry the same history page. Report a failed chat name
and error type when available, distinguishing the predecessor of a group.
Continue to the next chat on a permanent failure.

### Metric definitions

| Metric | Definition |
| --- | --- |
| Volume | Total counted messages, sent by you, and total minus sent. Account scope also counts chats with at least one message. |
| Longest conversation | Calendar days from the first through the last message, inclusive. A conversation on one date spans one day. |
| Rankings | The dashboard shows up to ten entries for longest chats, busiest chats, chats by sent count or individual senders. Busiest dates and the fallback tables show up to five entries. |
| Activity | Local calendar date and hour at the time of each message. Active days have at least one message. The hourly peak uses the first hour tied for the maximum. |
| Records | Longest uninterrupted run of active dates, longest run with both directions on each date, rounded messages per active day and peak hour. Account streaks combine all included chats. |
| Conversation starts | In a chat, count the first message and the first after each gap of at least eight hours, credited to the later sender. |
| Median reply time | Elapsed seconds between consecutive messages from different senders less than eight hours apart. Credit the later sender and display the median in minutes with one decimal. This measures turn-taking, regardless of explicit reply links. |
| Media | Photos, videos, GIFs, voice messages, whole minutes of voice duration, other files, stickers, forwards and edits. Forward and edit flags may overlap media totals. |
| Sticker rankings | Group by Telegram sticker document ID. Rank outgoing and incoming sticker messages separately. The podium and remaining tiles show up to ten stickers, with the count below each thumbnail. Use the sticker emoji or document ID while the preview is unavailable. This uses scanned history independently of the picker's local counters. |

### Dashboard and export

The interactive report opens on a recap, with separate Messages, Activity,
People, Conversations (account only), Stickers, Media, Words and Records
sections. The scope picker opens the selected conversation or account report
in its own statistics window. The recap shows the signed-in user’s profile photo with initials as a fallback.
The recap and Messages share the
stacked chart, legend, and selected filters. The account chart groups by chat
and defaults to all eligible chats and outgoing messages when available. The chat chart groups
by sender. Controls select direction, a series, dates, period
and top 5, 10 or 20. Remaining series form **Other**. Percentage mode
normalizes each bar. Filters change the chart, leaving report-wide metrics
and export scope intact.

Years and months use calendar boundaries. Weeks start on Monday. Date
options cover all time, this year, last year, the current month and eleven
preceding months, or a custom inclusive range. Selecting a year drills into
months. Selecting a month or week drills into days.

Chart colors are assigned from a 24-color palette and saved against the
serialized Telegram peer ID in per-account preferences. Existing assignments
survive new contacts, renamed peers, profile photo changes and cache rebuilds.
A legend entry opens its palette and custom color input, with controls to
reset to automatic, isolate or hide the series. Color edits update other
open statistics windows for the account. Names, avatar rings and ranking bars use the same series color as the chart.
Match each person by report index, including in the searchable pickers and
Inside Jokes, so duplicate names remain distinct. Account reports preload up to 100 missing
portraits in order of message volume. Other portraits load when visible.
Replace initials wherever the same person appears as each photo arrives.

The report has separate light and dark palettes. In Telegram it follows
the current window theme. A standalone HTML file follows the browser
preference until the viewer uses its sun or moon button. Keep stored peer
colors for bars and rings and adjust name contrast for each background.

The three most used stickers sit on gold, silver and bronze steps.
Selecting one of the ten stickers shows its count and share of all stickers
in that direction. Timeline opens that selection. Load additional thumbnails
for monthly favorites and shared stickers as those views open. HTML exports
embed the thumbnails available at save time.

In an account report, By person ranks the recipients or senders of the selected
sticker. Divide each count by the sticker total in the chosen direction and
show the opposite count separately. Preserve the selection across Timeline
and By person. Link rows with shared favorites to Inside Jokes. Collect counts
before merging the per-chat sticker summaries, including cached counts.
Only featured stickers need a per-person breakdown in the export. Omit this
tab when the data is absent, including when restyling a legacy HTML file.

The sticker timeline shows monthly totals for the selected sticker and the
most-used sticker for each month in the selected direction. Inside Jokes
shows stickers used in both directions in a private conversation, with
separate sent and received counts. The account report also shows sticker
types found only in the selected conversation among scanned chats. Words
shows outgoing text length and question counts. It counts UTF-16 code units
after trimming and recognizes ASCII, fullwidth and Arabic question marks.
During each scan, the scanner counts case-folded words, two- and three-word
phrases, and standard emoji sequences in outgoing messages and captions. It
keeps counts in the encrypted statistics cache. The first scan of a report
backfills histories whose cache lacks language counts. Later scans reuse
the saved counts and process new messages.
Each category tracks up to 32,768 different entries and displays the top 20.
Reports flag when this limit is reached. The rankings hide common English
words and phrases made entirely of them. Filtering leaves cached counts and
phrases with other words intact.

The top-right header groups **Export as HTML** with the three-dot menu for
rebuilding or resuming an incomplete scan. During scans the top controls
show Stop instead of Export. The native fallback retains top controls until
the interactive report is ready. No bottom toolbar is reserved.

**Export as HTML** writes a standalone UTF-8 snapshot with embedded data,
styles, JavaScript and available profile and sticker thumbnails. Series
include names and daily counts even when hidden in the chart. The interactive
view uses the embedded webview when available and falls back to a text
browser with summary tables. The export includes the same ranked words, phrases, emoji and counts as the
Telegram report. It omits the raw message history and remains on disk
independently of the Telegram cache.

The scan window tracks completed chats and messages read in the current
chat separately. The progress legend and report details distinguish
unchanged chats, incremental updates and full history scans. The legend
also shows unavailable chats and remaining work. When an exact total is
unavailable or the scan is following a checkpoint, it shows messages read
with an indeterminate bar.
Stopping opens a partial report. Resume uses completed chat checkpoints.

### Persistent cache

- Store summaries in a dedicated encrypted database under the account's
  `statistics` directory. It uses the account cache key. Media cache size
  and age limits do not apply. Restarting, updating in place and clearing
  media leave this database intact. Logging out clears it.
- Key each summary by serialized peer and scope. Account summaries group
  by chat and chat summaries group by sender. The two scopes cannot share
  a summary. If a record is absent, try the old shared cache. Migrate
  compatible summaries and remove the old copy after a successful write.
- Use compressed Qt 5.15 data streams with the system time zone, latest
  message ID, server count, sender and time at the boundary, daily totals,
  hourly counts, reply histograms, starts, media counters and sticker
  metadata. Version 2 adds monthly sticker counts and version 3 adds
  writing aggregates. Version 4 adds language counts. A missing language
  section, invalid record or changed time zone requires a fresh scan.
- Save each successfully completed history with a positive checkpoint
  and a compressed entry smaller than 16 MiB. Show a warning for oversized
  records and failed writes. Closing halfway through a chat retains earlier
  completed chats. No page checkpoint is saved for the interrupted chat.
- On reopening, refresh the dialog list. If the newest message matches
  a cached account summary, merge the summary without a history request.
  Otherwise page backwards to the saved ID and merge only newer messages.
  Individual reports check the latest history page even on a cache hit.
- Rebuild that chat if the checkpoint disappears or an exact available
  server count disagrees with the old count plus the new messages. Join
  sender timing across the checkpoint to avoid a spurious start.
- Keep each scope's last saved message ID in encrypted account preferences.
  Edits and deletions involving only newer messages leave that summary
  intact. For a batch, compare the earliest affected message per chat.
  Invalidate the affected summary for changes within its saved history,
  cleared histories and lost access. Some older edits or deletions may
  escape detection, particularly while offline. Use **⋮ → Rebuild
  statistics from history** in the top-right menu to bypass cached
  counts for the current scope.

## Local sticker picker

The standard sticker picker places Favorites, Popular and Recently used
before regular packs, omitting empty sections. The picker footer navigates
to these sections. Masks and custom emoji retain their own paths.

- Count a standard sticker once when sending is initiated in this client,
  even if delivery later fails. Key by document and move it to the front
  on every send. Seed missing history from cloud recents and the custom
  set, deduplicated with zero counts.
- Popular begins at 11 sends. Show at most 40 entries, descending by
  count and then most recent use. Show at most 40 other eligible entries
  in Recently used, newest first. Exclude favorites and apply Telegram's
  premium visibility rule. A document appears in only one section.
- Hover to see the local count. **Remove from Popular** and **Remove from
  Recent** forget the document locally. Sending it again starts at one.
  Permanent pack cleanup prunes matching usage entries. Keep Telegram's
  own cloud history, pack removal and undo controls independent.
- Store the per-account preference `sticker_usage_v1` with QDataStream
  Qt 5.1. Write the application version, then document ID, count, set ID,
  access hash and serialized document for each sticker. Do not mix this
  preference with the statistics cache.

## Archive visibility

The chat list checks its first row to decide whether to hide Archive.
Even when Telegram defers ordinary chat moves, the Archive folder keeps
its fixed position at the top. The widget rechecks visibility during
layout and after rows move. This preserves the main menu setting without
changing which chats belong to the archive.

## Windows update and deployment

The [operations guide](custom-windows.md) lists commands, profile locations
and credential setup. The following rules define the custom behavior.

1. `update.py` selects official numeric `vX.Y.Z` tags in descending numeric
   order. Read `Telegram/build/version` at each candidate, require both
   alpha and beta fields to be zero, and match the version to the tag.
   Check mode reports the selection. Merge mode requires `codex/custom`,
   no pending tracked changes and no unfinished merge. Check whether the
   selected commit is an ancestor of HEAD. Merge only if absent, then sync
   submodules even if already merged. Build-only skips both Git operations.
2. Use x64 MSVC 14.44, SDK 10.0.26100.0, Ninja Multi-Config, Python 3.10,
   project dependency preparation and the win64 target. The MSBuild props
   file maps v143 projects under VS 18 to the installed v145 toolset while
   preserving the selected compiler version. Keep LTO, crash reporting
   and the official auto-updater disabled for this build. Set the MSVC debug
   information format to ProgramDatabase only for Debug. Release omits
   compiler debug information and links with `/DEBUG:NONE` to avoid LNK1140.
3. Environment credentials override ignored `telegram.local.json`.
   Test credentials are allowed for development. Deployment requires
   personal credentials. Never include a profile, credentials, build logs
   or compiled binaries in the source patch.
4. Running `update.bat` without arguments requests a Release deployment.
   Stage the executable, modules excluding PDB files, and launcher under
   `D:\Programs\Telegram`. Refuse an unmanaged existing installation.
   Ask only that installation to quit, back up replaced program files
   under `previous`, and restore replaced files if a replacement fails.
   Preserve `TelegramForcePortable` and launch after success. The program
   backup does not cover the user profile.
5. The in-app reminder runs when the official updater is disabled and
   `update.bat` exists beside the executable. Check GitHub release metadata
   after 30 seconds and every eight hours. Reject drafts, prereleases,
   malformed versions and mismatched version files. Retry connection
   failures or an unavailable or locked window after 15 minutes. Store
   the last advertised version in `custom_release_shown` to avoid repeat
   notices. The reminder never installs software.

## Source map

Paths below are relative to the repository root or to
[`Telegram/SourceFiles`](../Telegram/SourceFiles/).

| Concern | Files and integration points |
| --- | --- |
| Archive visibility | `dialogs/dialogs_list.cpp` in `List::adjustByDate` and `dialogs/dialogs_inner_widget.cpp` in `InnerWidget::setNarrowRatio` and `InnerWidget::handleChatListEntryRefreshes` |
| Statistics access | `window/window_main_menu.cpp` in `MainMenu::setupMenu` and `window/window_peer_menu.cpp` in `Filler::addExportChat` |
| Scan, UI, aggregation and export | [info_conversation_statistics.cpp](../Telegram/SourceFiles/info/statistics/info_conversation_statistics.cpp), its header and `info/info.style` |
| Report resources | [statistics.js](../Telegram/Resources/export_html/statistics.js), [statistics.css](../Telegram/Resources/export_html/statistics.css) and `Telegram/Resources/qrc/telegram/export.qrc` |
| Persistent statistics database | `storage/storage_account.h` and `storage/storage_account.cpp` in `Account::statisticsCache` and `Account::reset` |
| Cache identity and invalidation | `data/data_conversation_cache.h` and `data/data_session.cpp` |
| Sticker accounting | `data/stickers/data_sticker_usage.h`, `data/stickers/data_stickers.cpp` and its header |
| Picker | `chat_helpers/stickers_list_widget.cpp` and its header, `chat_helpers/stickers_list_footer.cpp`, `chat_helpers/chat_helpers.style` |
| Release notification | `core/application.cpp` in `Application::run`, `core/update_reminder.cpp` and its header |
| Shared registration | `Telegram/CMakeLists.txt` and `Telegram/Resources/langs/lang.strings` |
| Windows automation | [update.py](../update.py), `update.bat`, `tools/msvc-14.44.props` and [custom-windows.md](custom-windows.md) |

## Release integration and checks

The 7.6.0 merge changed nine submodule pins. Keep the tag's submodules
together. Two source conflicts required manual resolution.

- In `core/application.cpp`, keep the upstream include ordering and add
  the reminder header once beside the update checker. Start the reminder
  once after saved window restoration starts.
- In `data/stickers/data_stickers.h`, retain both the custom `_usage` and
  `_usageLoaded` members and upstream's `_removalUndo` map.

The 7.5.4 Windows cache used `tg_owt` at `b0f60203`. Telegram 7.6.0's
`tgcalls` uses `DesktopCaptureOptions::set_stop_on_display_change`. Use the
`tg_owt` revision `6ead2b16525ec47a88c5fabce5169c5267577df7` specified by
`Telegram/build/prepare/prepare.py` and rebuild the matching library.
The 7.6.0 patches repository is pinned to
`0d3c64f3fc7703e7f54379b178bf8568ba6dda77`. For a fresh build, the
preparation stage in the updater handles the dependency set.

From the checkout root on Windows, the following performs a Debug build
of the current source without merging or deploying. It may rebuild stale
dependencies in the shared Windows cache. Use a configured development
environment as described in the operations guide.

```powershell
python .agents/skills/process-inbox/scripts/workspace.py build-wait
py -3.10 update.py --build-only --debug
```

For an already prepared, configured checkout in the x64 developer prompt,
use the shorter verification path below.

```powershell
python .agents/skills/process-inbox/scripts/workspace.py build-wait
python .agents/shared/scripts/build.py
```

The expected result is `out/Debug/Telegram.exe`. To audit the merge, run
these checks in the original repository. The two patch IDs matched at
integration. This comparison checks the custom delta independently of
line offsets. It does not check runtime behavior.

```powershell
git merge-base --is-ancestor v7.6.0 a29db9b2f5
git diff --check v7.6.0 a29db9b2f5
git diff -U0 v7.5.4 e6ca3c2c3d | git patch-id --stable
git diff -U0 v7.6.0 a29db9b2f5 | git patch-id --stable
node --check Telegram/Resources/export_html/statistics.js
```

### Windows 7.6.0 verification record

The check used the existing x64 Ninja Multi-Config tree with MSVC
14.44.35207, Windows SDK 10.0.26100.0 and Qt 6.12.1. The nine changed
submodules matched the release. The existing Windows WebRTC checkout
was updated to the pin above and its Debug library rebuilt incrementally.
Other prebuilt libraries were reused. This verifies the development
configuration, without certifying a fresh dependency build or production
deployment.

MSVC encountered C1090 while writing the shared compiler database. A
fresh database and precompiled header got through most of the build.
The final three files (`window_session_controller.cpp`, `mainwidget.cpp`
and `apiwrap.cpp`) compiled with `/Z7 /Y-` in the build process only.
This embeds their debug information in object files and skips precompiled
headers. The expected D9025 warnings reported the switch from `/Zi` to
`/Z7`. The final link succeeded without linker warnings.

If the same C1090 recurs on remaining translation units in an otherwise
configured Debug tree, retry in a fresh x64 developer PowerShell session.
These options apply only to that shell. Close it after the retry. They
are not checked into the CMake settings.

```powershell
$env:_CL_ = '/Z7 /Y-'
python .agents/skills/process-inbox/scripts/workspace.py build-wait
python .agents/shared/scripts/build.py
```

| Check | Observed result |
| --- | --- |
| Source replay | All 30 files applied to a temporary index based on v7.6.0. The replay matched the source at `b0d53e4ae5` with this document excluded. |
| Archive visibility | The Debug build linked. An isolated C++ test with simulated chats reproduced the visible Archive after deferred sorting on the previous revision. The fix passed deferred sorting, initial layout, row movement and normal and collapsed display checks. |
| Debug executable | File version 7.6.0.0. An isolated copy with an empty portable profile reported 7.6 Stable and reached `launch_finished`. Both the legacy `-quit` command and the client exited with code zero. |
| C++ fixtures | Stable release parsing, sticker thresholds, ordering, limits, removal, chat eligibility, date span, eight-hour boundary, median, cache round trip and version rejection passed. Peer and protocol inputs were simulated. |
| Dashboard | Headless Chrome passed checks with synthetic data for calendar days, all four periods, drill-down, filters, person selection, tabs and matching profile colors in bars and legend. |
| Updater | Check-only mode found 7.6.0. Synthetic tags and temporary files verified stable ordering, backup, rollback and profile preservation with process launch and shutdown mocked. |

No signed-in history, live permissions, actual sticker sends, production
deployment or Release build were exercised. The following checklist covers
those interactive checks for a suitable test account.

### Regression checklist for future upgrades

| Exercise | Expected result |
| --- | --- |
| Move Archive to the main menu, restart, then let new messages reorder chats while the list is scrolled away from the top. Return to the top. | Archive remains accessible from the menu and absent from the list. Choosing Move to chat list restores it. |
| Mix a pinned private chat, bot, Saved Messages, writable forum, archived chat and broadcast | Account totals include only the private chat. Archive it and reopen to check the cache cannot reintroduce it. |
| Minimize, restore, then close partway through a large scan | Other windows remain usable. Minimize keeps scanning. Reopen reuses completed chats and retries the interrupted one. |
| Restart after scanning, clear only the media cache, then reopen statistics | Unchanged chats reuse saved counts. A sticker sent since the checkpoint adds one use. Editing only newer messages retains the checkpoint. |
| Add one message, reopen, then run a full rebuild | Both results agree, including the reply across the old checkpoint. Delete the checkpoint and verify that the affected chat recovers. |
| Use two senders with two replies by the same sender after 60 and 120 seconds, followed by an eight-hour gap | The median for that sender is 1.5 minutes. Exactly eight hours starts a new conversation. |
| Switch year, month, week and day, then change direction and isolate a series | Correct dates, counts and percentage bars. The legend and bars match when the avatar arrives. Missing photos retain fallback colors. |
| Export, disconnect and open in a browser | Tabs, chart filters and available thumbnails work offline. Escaped names display literally. Hidden series can still be selected. |
| Send a sticker 10 times, once more, favorite it, unfavorite it, forget it and send it again | Threshold at 11, no duplicates across sections, reset to one. Verify account isolation after restart and try Telegram's pack removal undo. |
| Simulate newer stable, beta, draft and already seen releases | Only a verified newer stable release prompts, once. Check mode never deploys. |
| Simulate a failed file replacement in an isolated installation | Existing program files recover, the profile remains intact and no client launches on failure. |

# Ringlet user guide

[Back to Ringlet and installation](../README.md)

## Where to start

1. Run `ringlet --quick` to check common cleanup locations. Press **F** for a full scan or start with `ringlet ~/Downloads` to inspect one folder.
2. Use **↑ / ↓** to select a result, **Enter** to inspect it and **←** to return. Press **i** for details.
3. Press **Space** to mark an item and **6** to review the basket. **?** shows all shortcuts. **q** closes a view or exits.

With no path, `ringlet` starts in the current directory and `ringlet --quick` starts in your home directory.

```sh
ringlet --quick --color --nerd-font --timings
ringlet --quick ~/Documents/code
ringlet --treemap --color --timings ~/Documents/code
```

Choose a **Nerd Font Mono** in your terminal to display the optional icons. Toggle them with **N** or set `RINGLET_NERD_FONT=1` in your shell. `--no-nerd-font` overrides the setting. JSON is unaffected.

Quick scans look for Downloads, user and package caches, Xcode DerivedData, dependencies, environments, build output and marked project results. Discovery follows familiar workspaces such as `Documents/code`, `src` and `Projects` and checks up to five intermediate levels. Pass a workspace explicitly if it lives elsewhere. Large matching trees still take time to read. **Quick totals are partial**, including for search and duplicate checks. Press **F** to scan the same root in full. Switching scope clears the comparison and review basket. Press **r** to repeat the current scope.

### While a scan runs

The first five rows show the largest entries seen so far. Their sizes and order change as results arrive. At the root and one folder down, sizes include descendants scanned so far. Deeper previews show direct sizes until the scan finishes. On supported terminals at least 44 × 22, the map updates in the background. “Other seen” combines smaller entries. Unread bytes have no area on the map.

- **↑ / ↓** prioritize a folder as you select it. **p** gives the current folder row priority. **Enter** or a map click opens a folder and prioritizes its remaining work. **←** goes up, **m** changes maps and **q** cancels.
- The first scan favors common cleanup locations. On a rescan Ringlet also prioritizes branches with high byte and entry counts in the last scan. This history stays in memory unless you explicitly export a snapshot.
- The percentage marked **est.** uses entries read, directories processed, pending folders and measured throughput. Discovery of nested folders makes the total uncertain. A same-scope rescan uses previous counts. The estimate only advances when work is reported. **100%** means the selected scan has ended. Press **e** to check scope, read errors, measured timings and reader counts.

### How to read Cleanup

After scanning, **Cleanup** shows review targets, total bytes by category and a check to make before acting. Press `o` for targets whose newest observed modification is at least 90 days old. Modification time cannot tell you when you last used something.

The ranking is a heuristic. It starts with bytes, gives extra weight to caches and recognizable build output (4×), dependencies, environments, build sets and downloaded installers (3×), downloaded archives and disk images (2×), and other large downloads (1.5×). Ordinary large files and project results keep their original weight. Entries modified less than a week ago get half weight. At 30 and 90 days the multipliers are 1.5× and 2× respectively. Folders with omissions get half weight and an asterisk. Displayed sizes always use unweighted bytes.

Targets must be at least 1 MiB. Ordinary downloads must reach 64 MiB and general large files and project results must reach 256 MiB. Ringlet recognizes project markers and folders like `artifacts`, `runs`, `outputs` and `checkpoints`. These and grouped CMake build configurations are for inspection only. Open them to review individual items. Each branch counts once. Review totals describe the scope of the list and can include valuable data.

### Hide a recommendation

In Cleanup, **d** hides the selected recommendation from Cleanup, Groups and Projects. Press **D** to see the dismissed paths, then **d** to restore one. The row stays dismissed across rescans if its path and filesystem identity still match. Exiting clears the list.

Use `--ignore` to start with specific paths dismissed. Repeat it for more than one path. Paths are absolute or relative to the scan root, and apply to recommendations at or below each matching path. A larger recommended parent can still include that data. For example, `ringlet --ignore site/node_modules --ignore orbit/build ~/Projects` leaves those directories in the map, search, duplicates, comparison and disk totals. The same option works with `--cleanup` and `--grouped`. To skip reading matching names entirely, use `--exclude 'pattern'`.

### Compare scans over time

Press **r** to repeat a scan and **5** to compare it with the previous one. Press **+** to see up to 500 of the largest increases anywhere in the scan. Enter opens a folder's individual changes, and Left returns to the ranking. **+** switches back to the folder comparison. On the next rescan, the latest live scan becomes the baseline.

For comparisons across sessions, save a binary snapshot through shell redirection. Pick a new filename outside the folder being measured. Redirection can overwrite existing files and a snapshot inside the scan can count toward the next total.

```sh
ringlet --snapshot ~/Projects > ~/projects-before.ringlet
# After a build or a few days of work
ringlet --compare ~/projects-before.ringlet ~/Projects
ringlet --compare ~/projects-before.ringlet --text -n 10 ~/Projects
ringlet --compare ~/projects-before.ringlet --json -n 0 ~/Projects
```

Use the same directory and the same `--apparent`, `--quick`, `--cross-mounts` and `--exclude` settings for both scans. Ringlet checks them before scanning. Snapshots contain the absolute root, names, sizes, scan time, options and coverage counts. They omit file contents. Keep them private. Ordinary scans create no history files.

The browser starts with the directory comparison. Text and JSON rank increases and decreases together by absolute size across the tree. Ringlet groups recognizable projects, build directories, per-app caches and app data by their net change. Other folders are explored down to individual changes, including inside a parent with zero net change. Entirely new or removed folders count once. The root delta includes directory block usage in allocated mode. Ranked entries may omit directory overhead and are limited to 20 by default. JSON timestamps are Unix seconds and `delta_bytes` is signed. Inspect `before_skipped` and `skipped` for read errors.

## Review a disk without changing it

The header shows available space and total capacity for the volume holding the scan root. The numbers are sampled on each scan. Press `?` for help. Selections and search results stay in memory for this session.

- **4 Groups** breaks down recommendations by category. Press Enter to see projects, then Enter again for the individual items. **P** jumps straight to all projects. Ringlet looks for project markers and falls back to a containing folder. CMake configurations inside a build set are reviewed separately here. Their totals can differ from the whole build folder in Cleanup.
- **5 Changes** compares the last two scans. Press `r` to rescan, then `5` to explore additions, removals and size differences by path. Enter drills down into a folder, including a removed folder. A zero net change can hide offsetting changes below it. Renames appear as a removal and an addition. Changing permissions and hard link attribution can also affect these numbers. After a rescan, memory includes one previous index.
- **Space** toggles the selected item in the review basket. **6 Basket** shows the total, available space and a potential upper bound. Adding a parent replaces its descendants and a covered child cannot be counted twice. File sizes can overstate potential savings because of clones, snapshots and other links. Projection is disabled for apparent sizes and scans crossing mounts. Ringlet never runs a deletion command.
- **7 Dupes** starts a background content check across the scan. Keep browsing, return with `7`, or cancel with `x`. Results are reused until the next scan. Enter shows all paths with identical contents. The group size uses logical bytes for all copies beyond one. It does not estimate reclaimable storage.
- **/** searches all indexed names. Combine terms such as `archive ext:zip size>1GB age>180d`. Use a slash in a term to match a path. Size supports decimal GB, binary GiB and plain bytes, with `<`, `<=`, `>` or `>=`. Age is whole days since the newest observed modification. Matching ignores ASCII case. Results show the total and up to 500 of the largest matches. Press Enter to finish typing, then Enter to open the selection. Esc goes back.

Only a duplicate check reads candidate file contents. Ringlet groups nonempty regular files by logical length, samples both ends of larger files and hashes surviving candidates in full. It verifies matches byte for byte. It skips unreadable or changed files and recognized macOS cloud placeholders. Hard links to the same inode already count once. Large checks can generate substantial read traffic. Review copies before taking action elsewhere.

### Get a command for the basket

1. Press **Space** on the files and folders you want to review. Open **6 Basket** and press **c** to see the command for the entire basket.
2. Check the absolute paths. **Running the command permanently removes items and bypasses Trash.** A folder includes everything inside it, including newly added files and items omitted by a quick scan or an exclusion.
3. Press **y** in the preview to request a clipboard copy without a trailing newline. If your terminal blocks OSC 52, press **p** to exit Ringlet and print the command in your terminal. **Esc** returns to the basket without exporting anything.

Only you can run the command in a shell. It quotes paths for shells such as zsh and bash. It uses `/bin/rm` with confirmation prompts, groups files separately from recursive folder removals and requests that recursion stay on the same filesystem. Linux commands use GNU `rm` options. Ringlet rechecks the selected paths before export and rejects the entire command if a selected item changed identity, became inaccessible or contains invalid text or control characters. Folder contents and paths can still change after export. Review them again before running the command.

## High-resolution maps

Run this in an iTerm2 or WezTerm window, outside a terminal multiplexer.

```sh
ringlet --color --map ~/Documents/code
ringlet --color --treemap ~/Documents/code
ringlet --color --flame ~/Documents/code
```

Use **z** to switch between the expanded map and the split folder list. The largest child starts at 12 o'clock. Read clockwise. Inner arcs match rows and outer bands show deeper levels. Files end at their own ring. The center shows the selected name, size and share of the current folder. Press Enter to inspect it. Use `--explore` to start in the split view.

The chart is drawn and encoded in memory. A 100 × 28 window with standard 1:2 cells gets a 1920 × 880 expanded image. Ringlet adjusts to your window, adds side labels where space allows, and scales down if necessary to fit the terminal protocol. Rapid scrolling applies queued movements in order before drawing the new selection. Up to four recent images stay in memory for the current folder and window size. The example below shows a macOS SDK include directory.

![Ringlet's optional folder map](folders.png)

Press **m** to cycle between the sunburst, treemap and flame graph. Rectangle area represents space in the treemap. In the flame graph, width represents bytes and each higher row shows another level of the folder hierarchy. Small neighboring items can share a single block.

![Treemap of the macOS SDK include directory](treemap.png)

![Flame graph of the macOS SDK include directory](flame.png)

| Key | Action |
| --- | --- |
| 1 / 2 / 3 or Tab | Cleanup / Folders / Largest |
| 4 / P | Group recommendations by category / by project |
| d / D | Dismiss a suggestion / see dismissed paths and restore with d |
| 5 / + | Compare scans / toggle the largest increases in Changes |
| Space / 6 | Mark or unmark an item / review the basket |
| c in Basket | Preview a delete command. Use y to copy or p to print and exit |
| 7 / x | Check duplicates / cancel the active check |
| b / B | Toggle a bookmark / open session bookmarks |
| y | Request a clipboard copy of the selected path via OSC 52 |
| m | Switch between sunburst, treemap and flame graph |
| N | Toggle Nerd Font icons |
| F | Expand a quick scan to a full scan |
| p | Give the selected folder priority during scanning |
| z | Open the expanded map or return to the split list |
| o | Toggle 90 days or older in Cleanup |
| s | Toggle priority and size in Cleanup, or oldest and size elsewhere |
| ↑ / ↓ or k / j | Select a row |
| → / Enter or l | Open a folder or view file details |
| ← / Backspace or h | Clear the filter, exit file ranking, or go up |
| f | Toggle the 200 largest files below this folder. Enter jumps to the file's parent |
| / | Search the entire scan with optional filters |
| `\` | Filter the current list |
| i / e | Item details / scan details and omissions |
| r | Rescan the original path and return to the current folder if it exists |
| ? / q | Show keys / close the current page or quit |

Hover to preview the name and size under the pointer. Keyboard actions use the selected row. Click a breadcrumb to return to an ancestor. Click a sector, side label or row to select the corresponding top-level item. Click the selected item again to open it. Right-click goes up. Use `--no-mouse` to keep normal terminal text selection.

A ◆ marks a hidden item of at least 256 MiB. A ✓ marks an item in the basket and a ★ marks a bookmark. Bookmarks and basket items survive a rescan when the path and filesystem identity still match. Clipboard access requires terminal support and permission for OSC 52. Paths containing control characters or invalid text are excluded from clipboard requests.

Other terminals and multiplexers get a full-width list with size bars. Use `--no-graphics` to select it explicitly. If automatic detection misses a compatible terminal, `--graphics` forces the [iTerm2 inline image protocol](https://iterm2.com/documentation-images.html). The text list works down to 40 × 12. `NO_COLOR` or `--no-color` selects the list. `--color` overrides the environment.

## Reports and scripts

```sh
ringlet --cleanup --min-age 90 ~/Documents/code
ringlet --grouped --json --limit 0 ~/Documents/code
ringlet --duplicates --min-size 1048576 ~/Downloads
ringlet --cleanup --json --limit 0 ~/Downloads
ringlet --largest -n 15 ~/Downloads
ringlet -t --depth 2 --limit 5 --exclude '.git' .
ringlet --json -n 0 . > /tmp/usage.json
ringlet --apparent --depth 0 .
```

Redirecting output, piping, or using a report option selects a noninteractive report. The default is 20 entries per directory and one level. Use `-n 0` for all entries and `-d 0` for the summary alone. Depth and limit affect output only. With `--largest`, the limit applies to files across the entire tree. Percentages in text reports are relative to the scan root.

The `--grouped` report applies the limit before grouping ranked suggestions. Use `-n 0` to include everything. Its JSON nests projects and suggestions under categories. For `--duplicates`, the limit applies to groups and `--min-size` is a minimum logical length in bytes. Duplicate JSON includes separate counts for scan errors and unverified candidates.

Use `--timings` to print `first_result_ms` and `scan_ms` to stderr. In the browser this reports the latest scan on exit. The first result is the first visible name with a nonzero size or the finished view, whichever comes first. The scan timer ends when indexing finishes. A live map adds `first_map_ms` and `preview_frames`. Batch reports measure through the final output flush, which includes ranking and any duplicate checks.

Quick JSON reports include `"scope":"quick"` and `pruned`, the count of entries or whole branches intentionally omitted. Standard JSON has root totals, omission counts, a sample of read errors, and a flat `entries` array with absolute paths and integer byte counts. Cleanup JSON has a ranked `suggestions` array with reason, modification age and inspection flags. `--min-age DAYS` implies a cleanup report across the entire tree. Check `skipped` for read errors even when the command succeeds. A failed root scan or invalid invocation returns nonzero. Invalid UTF-8 bytes are replaced in output. Run `ringlet --help` for all flags.

## What the numbers mean

- Allocated space includes directory blocks. `--apparent` counts logical file lengths only. Neither number guarantees reclaimable space. APFS clones can share blocks, and snapshots can retain data.
- Hidden names are included. Exclude whole branches by repeating `-x 'pattern'` for basename globs.
- The initial path is resolved once. Symlinks inside the tree and special files are skipped. Hard-linked files count once, under the first encountered name. Additional mounts are skipped unless you pass `--cross-mounts`. A macOS startup scan avoids the duplicate Data volume path.
- The scan uses your existing permissions. Press `e` for omissions. A changing filesystem can produce partial results.
- The scanner starts with up to 12 directory readers, bounded by hardware concurrency. Under sustained load, it compares throughput in windows of at least 150 ms and adjusts the reader limit. Use `--jobs 1` for serial scans, choose a fixed 1–32 workers or use `--jobs 0` for automatic tuning. More parallelism can cost CPU and memory. Hard links may be credited to different folders between scans.
- macOS uses `getattrlistbulk` where available. The portable path uses `readdir` and `fstatat`. The index holds metadata in blocks and names in 256 KiB pages. Memory grows with entry count, including in report mode. The index uses 32-bit node IDs and name offsets, limiting combined name storage to just under 4 GiB.

## Verify and benchmark

Install Expect before configuring to include interactive terminal tests. From the source directory, run the following after building.

```sh
ctest --test-dir build --output-on-failure
c++ -O2 -std=c++20 tools/bench.cpp -o build/bench
./build/bench ./build/ringlet /path/to/readable/tree 7
```

Tests use temporary fixtures. When Expect is installed, the suite also drives the real terminal browser through navigation and file inspection. The benchmark alternates Ringlet's summary and `du -sk` after warming both, reporting median wall and CPU times and maximum peak RSS. Pass a previous executable after the round count to check for identical JSON summaries and rotate all three programs. Use a readable tree on one filesystem. Tools can handle symlinks and filesystem metadata differently.

To compare two builds on cleanup and map navigation, save the earlier executable as `build/ringlet-baseline` before rebuilding. Run these commands on a stable directory tree.

```sh
./build/bench --cleanup ./build/ringlet /path/to/readable/tree 4 ./build/ringlet-baseline
c++ -O2 -std=c++20 tools/bench_ui.cpp -lutil -o build/bench_ui
./build/bench_ui ./build/ringlet src 10 5 ./build/ringlet-baseline
```

Measure the launch-to-display target of 250 ms in a 100 × 28 pseudo-terminal. Use a nonempty directory with allocated data. The timer starts before process launch and excludes terminal emulator rendering. The graphics run also measures the first PNG and counts live previews. The progress trace shows jumps and holds while the scanner is running.

```sh
c++ -O2 -std=c++20 tools/bench_instant.cpp -lutil -o build/bench_instant
./build/bench_instant ./build/ringlet /path/to/tree 7
./build/bench_instant --graphics ./build/ringlet /path/to/tree 7
./build/bench_instant --progress ./build/ringlet /path/to/tree
```

The cleanup benchmark compares complete JSON rankings before timing alternating scans. It stops on any difference. Changes to the directory, a file crossing a whole-day age boundary, or a hard link being counted under a different folder can all affect the comparison.

The map benchmark runs graphics-enabled builds in a 100 × 28 pseudo-terminal, sends ten down movements together, verifies the final selection, and measures time through the final PNG, bytes and frame count. This excludes the scan, first draw and terminal emulator display time. Use `1` in place of `10` to measure a single move.

[MIT license](../LICENSE)

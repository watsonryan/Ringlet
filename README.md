# Ringlet

**Find what’s filling your disk and decide what’s worth cleaning up.**

Ringlet is a free, read-only disk explorer for macOS and Linux terminals. Follow a large folder down to the build, cache or download behind it. Compare scans to see what grew, verify duplicate files, and put items in a basket to see how much space they take up together.

![Ringlet’s terminal sunburst shows Projects using 7.9 GiB, with orbit and site in the next ring](docs/overview.png)

*In this sample scan, Projects takes up 29.6% of the space. Each ring takes you one folder deeper. Press Enter to open Projects or click a segment to select it.*

## Install with Homebrew

Review the [Ringlet formula](https://github.com/watsonryan/homebrew-ringlet/blob/main/Formula/ringlet.rb) before [trusting it](https://docs.brew.sh/Manpage#trust-options-target-). Older Homebrew versions without `brew trust` can skip the first line.

```sh
brew trust --formula watsonryan/ringlet/ringlet
brew install watsonryan/ringlet/ringlet
ringlet --quick
```

**Quick** starts in your home directory and checks common cleanup locations. Its totals are partial. Press **F** for a full scan, **?** for help or **q** to exit. You can browse and prioritize folders while results arrive.

[Download a release](https://github.com/watsonryan/Ringlet/releases/latest) or build from source below.

<details>
<summary>Build from source with CMake</summary>

From the source directory, build with CMake 3.16 or newer and a C++20 compiler. On macOS, use Apple’s Command Line Tools and CMake. On Ubuntu 24.04, install `build-essential cmake pkg-config libcairo2-dev`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/ringlet --quick
```

To use `ringlet` anywhere, run `cmake --install build --prefix "$HOME/.local"` and put `~/.local/bin` on your PATH. You can also use `./build/ringlet` in the examples below.

</details>

<details>
<summary>Install with Homebrew from this checkout</summary>

To try a local checkout, generate a source archive and inspect the formula. Python 3 is used only for packaging. Ringlet itself is a native C++ executable.

```sh
python3 tools/homebrew.py
cat build-homebrew/Formula/ringlet.rb
```

Create the [local tap](https://docs.brew.sh/Manpage#tap-new-options-userrepo) once. Copy the formula into it and, if you trust the code, [allow that formula](https://docs.brew.sh/Manpage#trust-options-target-) before installing. Older Homebrew versions without `brew trust` can skip that line.

```sh
brew tap-new --no-git local/ringlet
cp build-homebrew/Formula/ringlet.rb "$(brew --repository local/ringlet)/Formula/"
brew trust --formula local/ringlet/ringlet
brew install local/ringlet/ringlet
brew test local/ringlet/ringlet
```

Keep the source archive in `build-homebrew/` for local reinstalls. The packaging script makes no changes to Homebrew.

</details>

<details>
<summary>Use a prebuilt archive from GitHub Releases</summary>

From [GitHub Releases](https://github.com/watsonryan/Ringlet/releases), choose `macos-arm64` for Apple Silicon, `macos-x86_64` for Intel Macs or the matching `linux-arm64` or `linux-x86_64` archive. The release builds target macOS 15 and Ubuntu 24.04. Linux binaries require Cairo. The macOS archives lack Developer ID signing and notarization. If macOS blocks a download, use the source build above.

Download `SHA256SUMS` alongside the archive. This example verifies the Apple Silicon build before extracting it. On Linux use `sha256sum -c` in place of `shasum -a 256 -c`.

```sh
archive=ringlet-0.1.0-macos-arm64.tar.gz
grep -F "  $archive" SHA256SUMS | shasum -a 256 -c &&
    tar -xzf "$archive" &&
    "./${archive%.tar.gz}/bin/ringlet" --quick
```

</details>

## Where should I look first?

| What you want to know | Start here |
| --- | --- |
| Which folders take up the most space? | `ringlet --map ~` and **m** to switch maps |
| Which projects have large builds or dependencies? | `ringlet ~/Projects` and **P** to group by project |
| What’s been sitting in Downloads for months? | `ringlet ~/Downloads` and **o** for suggestions at least 90 days old |
| Which files are identical? | `ringlet ~/Downloads` and **7** to verify contents |
| Which large archives are buried in subfolders? | Press **/** and type `ext:zip size>1GB` |
| How much space do my selections use together? | **Space** marks items and **6** opens the basket |

![Cleanup ranks an old 4.9 GiB build above recent downloads, with a reminder to check it can be rebuilt](docs/terminal.png)

**Cleanup explains each suggestion.** Here, the first item is a 4.9 GiB build last modified 244 days ago. Check that you can rebuild it and that it contains no unique exports. Use **Enter** to inspect it, **←** to return and **i** for details.

**Know you’re keeping it?** Press **d** to dismiss a recommendation. Press **D** to see dismissed paths and **d** to restore one. To start future scans with a folder hidden from suggestions, use `ringlet --ignore orbit/build ~/Projects`. The folder still counts in totals and appears in maps and search.

**You control what happens next.** Ringlet never deletes files or runs a cleanup command. The basket counts overlapping selections once. Shared storage can make actual savings smaller. Press **c** in the basket to [preview a shell command](docs/guide.md#get-a-command-for-the-basket). Running it yourself permanently removes selected paths, including any unscanned contents of selected folders.

## What grew since the last scan?

Press **r** to rescan, **5** to compare folders and **+** to rank increases across the whole scan. A growing cache can stand out even if the folder above it stayed the same size.

![What Grew ranks increases in builds, app caches and downloads, with previous sizes and positive deltas](docs/growth.png)

For a comparison across sessions, save a baseline outside the scanned folder. Run the second command after a build, an update or a few days of work.

```sh
ringlet --snapshot ~/Projects > ~/projects-before.ringlet
ringlet --compare ~/projects-before.ringlet ~/Projects
```

Use the same scan settings both times. Add `--text` or `--json` to the second command for a ranked report of increases and decreases. Ordinary scans keep no history on disk. Snapshots contain names, paths and sizes, so keep them private. [How comparisons work](docs/guide.md#compare-scans-over-time)

## Pick a view

| Treemap · compare areas | Flame graph · follow a folder through its parents |
| --- | --- |
| [![Treemap sized by bytes](docs/treemap.png)](docs/treemap.png) | [![Flame graph showing storage by folder depth](docs/flame.png)](docs/flame.png) |
| `ringlet --treemap .` | `ringlet --flame .` |

For inline maps, use iTerm2 or WezTerm outside a multiplexer. Press **z** to switch between a full map and a split list. Other terminals get a full-width list with size bars. Select a Nerd Font Mono in your terminal and press **N** for file icons. [Map controls and terminal support](docs/guide.md#high-resolution-maps)

## More ways to use Ringlet

- [User guide](docs/guide.md) covers shortcuts, scan progress, ranking, omissions and how disk usage is measured.
- [Reports and scripts](docs/guide.md#reports-and-scripts) covers JSON, filters and timing measurements.
- [Testing and benchmarks](docs/guide.md#verify-and-benchmark) describes the terminal tests and how to measure time to first result.

The screenshots use sample files with synthetic sizes and a macOS SDK directory. The displayed scan times apply to those examples. When reporting a bug, include your Ringlet version, OS, terminal and the steps to reproduce it. Redact private paths and filenames.

[MIT license](LICENSE)

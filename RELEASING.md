# Releasing Ringlet

The examples use **v0.1.0**. Run these commands from the root of the Ringlet repository. The local package build has no publishing step.

## Check the candidate

Run `./tools/package.sh v0.1.0` with CMake, a native C++20 toolchain and Expect. Linux also needs pkg-config and Cairo development files. The script checks the tag against `project(Ringlet VERSION ...)`, looks for matching release notes, runs the full suite, and verifies the checksum and extracted executable. The archive and its SHA-256 file land in `build-release/packages/`.

Run `python3 tests/homebrew.py` to generate the local Homebrew formula, check the source archive, build from the extracted files and test a small scan. This runs offline without installing Ringlet. The local formula in `build-homebrew/Formula/` contains paths to your checkout. Keep it local.

Try the extracted binary on a directory you can inspect. Check the quick scan label, text view, keyboard help and a map in a supported terminal. Mark an item with Space, open **6 Basket**, preview with **c** and close with Esc. Check that the scan root and screenshots contain no personal paths before sharing them.

## First push for a new repository

Review the files and the author name and email that Git will publish. The example below stages only the project paths. Check the staged diff before committing.

```sh
git status --short --untracked-files=all
git add -- .clang-format .gitignore .github CMakeLists.txt LICENSE README.md RELEASING.md docs src tests tools
git diff --cached --check
git diff --cached --stat
git diff --cached
```

For a new repository, [create an empty GitHub repository](https://github.com/new) called Ringlet. Leave the README, license and gitignore initialization unchecked. Replace `OWNER` with the account or organization name.

```sh
git commit -m "Prepare Ringlet 0.1.0"
git remote add origin https://github.com/OWNER/Ringlet.git
git push -u origin main
```

## Draft and publish

Wait for **Build and test** to pass on the commit you intend to release. Inspect the packages attached to the workflow run. Check `git status --short` and `git log -1 --oneline` before tagging that commit.

```sh
git tag -a v0.1.0 -m "Ringlet 0.1.0"
git push origin refs/tags/v0.1.0
```

Pushing the tag runs the checks again. Only a version tag push enables the release job. It uses notes from `docs/releases/`. The repository must allow Actions and the release job needs write access to repository contents. The tag itself is public immediately.

By default the workflow [creates a draft](https://cli.github.com/manual/gh_release_create). To authorize publication upon successful verification, use the exact annotated tag subject `Publish Ringlet 0.1.0` when creating the tag, for example `git tag -a v0.1.0 -m "Publish Ringlet 0.1.0"`. Choose one tag command before pushing. Lightweight tags and other subjects leave a draft for manual review.

On tag builds the read-only Ubuntu x86_64 job runs `python3 tools/homebrew.py --github "$GITHUB_REPOSITORY" --tag "$GITHUB_REF_NAME"`. It checks that the release source archive matches the archive it built and tested. The release job verifies the release URL and source checksum in the formula.

In **Releases**, verify the release points to the intended tag. Download the four native archives for macOS and Linux on arm64 and x86_64, `ringlet-0.1.0-source.tar.gz`, `ringlet.rb` and `SHA256SUMS`. Run `shasum -a 256 -c SHA256SUMS` or `sha256sum -c SHA256SUMS` in the download directory. All six files should pass. Review `ringlet.rb` and check that the release notes describe platform requirements, macOS signing status and the read-only workflow. If you chose a draft, publish it when satisfied.

## Publish the Homebrew formula

Wait until the release source archive is publicly downloadable. The workflow leaves the [Homebrew tap](https://docs.brew.sh/How-to-Create-and-Maintain-a-Tap) under maintainer control. For the first release, create a public GitHub repository named `homebrew-ringlet` under the same owner. Initialize it with a README on `main`.

From the download directory, copy the verified release formula into a fresh clone of the tap. Replace `OWNER` with the GitHub account name. Review the staged formula before committing and pushing.

```sh
git clone https://github.com/OWNER/homebrew-ringlet.git
mkdir -p homebrew-ringlet/Formula
cp ringlet.rb homebrew-ringlet/Formula/ringlet.rb
git -C homebrew-ringlet add Formula/ringlet.rb
git -C homebrew-ringlet diff --cached
git -C homebrew-ringlet commit -m "ringlet 0.1.0"
git -C homebrew-ringlet push origin main
```

Check the public installation on a machine without a local Ringlet install. Review the tapped formula before [trusting it](https://docs.brew.sh/Manpage#trust-options-target-). Older versions of Homebrew without `brew trust` can skip that command.

```sh
brew tap OWNER/ringlet
cat "$(brew --repository OWNER/ringlet)/Formula/ringlet.rb"
brew trust --formula OWNER/ringlet/ringlet
brew install OWNER/ringlet/ringlet
brew test OWNER/ringlet/ringlet
```

For subsequent releases, update the CMake project version, add `docs/releases/vX.Y.Z.md`, update the README download example and substitute the new version in these steps.

#!/bin/sh
# Build and test a native release archive. Pass a git tag to enforce its version.
set -eu
cd "$(dirname "$0")/.."
source_dir=$PWD
build=${RINGLET_BUILD_DIR:-build-release}
cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    -DRINGLET_GRAPHICS=ON -DRINGLET_REQUIRE_FULL_TESTS=ON
cmake --build "$build" --config Release --parallel
cd "$build"
version=$(./ringlet --version)
version=${version#ringlet }
if [ "$#" -gt 0 ] && [ "$1" != "v$version" ]; then
    echo "Expected tag v$version for this build, got $1" >&2
    exit 1
fi
if [ "$#" -gt 0 ] && [ ! -s "$source_dir/docs/releases/$1.md" ]; then
    echo "Missing release notes for $1" >&2
    exit 1
fi
ctest -C Release --output-on-failure --timeout 60
cpack -G TGZ -C Release
cd packages
name=$(cat ../package-name.txt)
archive="$name.tar.gz"
if command -v sha256sum >/dev/null; then
    sha256sum -c "$archive.sha256"
else
    shasum -a 256 -c "$archive.sha256"
fi
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
tar -xzf "$archive" -C "$scratch"
prefix="$scratch/$name"
test -f "$prefix/share/doc/ringlet/LICENSE"
test -f "$prefix/share/doc/ringlet/README.md"
for doc in guide.md terminal.png overview.png growth.png; do
    test -s "$prefix/share/doc/ringlet/docs/$doc"
done
test "$("$prefix/bin/ringlet" --version)" = "ringlet $version"
"$prefix/bin/ringlet" --json "$prefix/bin" | grep -F '"files":1,' >/dev/null
printf 'Verified %s/%s\n' "$PWD" "$archive"

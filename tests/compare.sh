#!/bin/sh
set -eu
app=$1
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
root="$dir/tree"
snapshot="$dir/baseline"
mkdir -p "$root/work/project/build" "$root/Library/Caches/Editor" "$root/flat"
touch "$root/work/project/package.json"
printf 12 > "$root/work/project/build/a"
printf abcde > "$root/flat/old"
printf a > "$root/Library/Caches/Editor/a"
"$app" --apparent --snapshot "$root" > "$snapshot"
test -s "$snapshot"

printf 123456 >> "$root/work/project/build/a"
printf 1234 > "$root/work/project/build/b"
printf 1234 >> "$root/Library/Caches/Editor/a"
printf 1234 > "$root/Library/Caches/Editor/b"
mv "$root/flat/old" "$root/flat/new"
"$app" -a --compare "$snapshot" --json "$root" > "$dir/report"
grep -F '"before_bytes":8,"after_bytes":26,"delta_bytes":18' "$dir/report"
grep -F '/work/project","before_bytes":2,"after_bytes":12,"delta_bytes":10' "$dir/report"
grep -F '/Library/Caches/Editor","before_bytes":1,"after_bytes":9,"delta_bytes":8' "$dir/report"
grep -F '/flat/old","before_bytes":5,"after_bytes":0,"delta_bytes":-5' "$dir/report"
grep -F '/flat/new","before_bytes":0,"after_bytes":5,"delta_bytes":5' "$dir/report"
if grep -F '/project/build' "$dir/report"; then exit 1; fi
"$app" --compare "$snapshot" -a -n 1 "$root" > "$dir/limited"
grep -F '+10 B' "$dir/limited"
if grep -F 'Editor' "$dir/limited"; then exit 1; fi
"$app" --compare "$snapshot" -a --text "$root" | grep -F 'flat/new'

rejected() {
    if "$app" "$@" > "$dir/out" 2> "$dir/error"; then exit 1; fi
    test ! -s "$dir/out"
    grep -F 'ringlet:' "$dir/error"
}
rejected --compare "$snapshot" "$root"
rejected -a --compare "$snapshot" "$root/flat"
rejected -a --compare "$snapshot" --quick "$root"
rejected -a --compare "$snapshot" --exclude build "$root"
rejected -a --compare "$snapshot" --cleanup "$root"
rejected --compare "$dir/absent" "$root"
rejected --compare "$dir/report" "$root"
rejected --snapshot --json "$root"
rejected --snapshot --compare "$snapshot" "$root"
rejected --snapshot --largest "$root"
"$app" -a --quick --snapshot "$root" > "$dir/quick"
"$app" -a --quick --compare "$dir/quick" -j "$root" | grep -F '"changes":[]'

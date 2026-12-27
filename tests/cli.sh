#!/bin/sh
set -eu
app=$1
if [ "$#" -ge 2 ]; then
    test "$("$app" --version)" = "ringlet $2"
fi
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir "$dir/a b" "$dir/empty"
printf abc > "$dir/a b/small"
printf 123456 > "$dir/big"
printf 01 > "$dir/.hidden"
ln -s .. "$dir/a b/loop"
"$app" -a "$dir" | grep -F '11 B apparent' >/dev/null
"$app" -a -f -n 1 "$dir" | grep -F ' big' >/dev/null
test "$("$app" -a -f -n 1 "$dir" | grep -c 'small' || true)" = 0
"$app" --json -a -d 2 "$dir" | grep -F 'a b/small","bytes":3' >/dev/null
"$app" --json -a -x '.*' -d 0 "$dir" | grep -E '"bytes":9,.*"symlinks":1,.*"excluded":1,.*"entries":\[\]' >/dev/null
if "$app" --trash "$dir" 2>"$dir/error"; then exit 1; fi
grep -F 'unknown option --trash' "$dir/error" >/dev/null
for flag in '--unknown' '-n' '-d'; do
    if "$app" -t "$flag" "$dir" 2>/dev/null; then exit 1; fi
done
if "$app" --json "$dir/big" 2>/dev/null; then exit 1; fi
mkdir "$dir/Downloads"
dd if=/dev/zero of="$dir/Downloads/demo.dmg" bs=1024 count=1025 2>/dev/null
"$app" --jobs 2 --cleanup --json -a "$dir" | grep -E '"count":1,.*"kind":"Disk image".*"bytes":1049600' >/dev/null
if "$app" --jobs 33 -t "$dir" 2>/dev/null; then exit 1; fi
"$app" --min-age 90 --json -a "$dir" | grep -F '"count":0' >/dev/null
touch -t 202001010000 "$dir/Downloads/demo.dmg"
"$app" --min-age 90 --json -a "$dir" | grep -F '"count":1' >/dev/null
"$app" --grouped --json -a "$dir" | grep -F '"categories":[' >/dev/null
"$app" --ignore ./Downloads/ --cleanup -j -a "$dir" | grep -F '"count":0' >/dev/null
"$app" --ignore other --ignore "$dir/Downloads" --grouped -j -a "$dir" | grep -F '"categories":[]' >/dev/null
"$app" --ignore Downloads -j -a "$dir" | grep -F 'Downloads' >/dev/null
cp "$dir/big" "$dir/big.copy"
"$app" --duplicates --json "$dir" | grep -E '"bytes":6,.*big.*big.copy' >/dev/null
"$app" --duplicates --json --min-size 7 "$dir" | grep -F '"groups":[]' >/dev/null
if "$app" --duplicates --largest "$dir" 2>/dev/null; then exit 1; fi
if "$app" --min-size 12 "$dir" 2>/dev/null; then exit 1; fi
# Partial coverage must be clear in each format, even for a single known target.
mkdir "$dir/unrelated"
printf other > "$dir/unrelated/private.txt"
HOME="$dir" "$app" --quick -a --json --timings 2>"$dir/times" > "$dir/report"
grep -F '"scope":"quick"' "$dir/report" >/dev/null
grep -F '"pruned":' "$dir/report" >/dev/null
grep -F 'Downloads' "$dir/report" >/dev/null
if grep -F 'unrelated' "$dir/report" >/dev/null; then exit 1; fi
grep -E 'first_result_ms=[0-9.]+ +scan_ms=[0-9.]+' "$dir/times" >/dev/null
for view in --cleanup --grouped --duplicates --largest; do
    "$app" --quick -a "$view" -j "$dir" | grep -F '"scope":"quick"' >/dev/null
    "$app" --quick -a "$view" "$dir" | grep -F 'Quick scan' >/dev/null
done
"$app" --quick --nerd-font --text "$dir" | grep -F 'Downloads/' >/dev/null
touch "$dir/plain" "$dir/icons"
"$app" --quick --nerd-font --json -a "$dir" > "$dir/icons"
"$app" --quick --no-nerd-font --json -a "$dir" > "$dir/plain"
cmp "$dir/icons" "$dir/plain"

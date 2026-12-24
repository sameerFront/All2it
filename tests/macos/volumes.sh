#!/bin/bash
# volumes.sh <folder with test programs>: integration tests on APFS, HFS+ and exFAT disk images, then detaching a watched one.
set -euo pipefail
bin=$(cd "$1" && pwd); work=$(cd "$(mktemp -d)" && pwd -P); failed=0
cleanup() { for m in "$work"/*/; do hdiutil detach "$m" -force -quiet 2>/dev/null || true; done; rm -rf "$work"; }; trap cleanup EXIT
# The disk image service of a busy machine refuses now and then ("Resource busy").
retry() { local what=$1 i; shift; for i in 1 2 3 4 5; do "$@" > "$work/retry.log" 2>&1 && return 0; echo "$what, attempt $i: $(tail -n 1 "$work/retry.log")"; sleep 3; done; echo "FAILED: $what the disk image (not the program)"; return 1; }
for fs in APFS HFS+ ExFAT; do
  hdiutil create -size 200m -fs "$fs" -volname "a2$fs" "$work/$fs.dmg" -quiet; mkdir -p "$work/$fs"
  hdiutil attach "$work/$fs.dmg" -mountpoint "$work/$fs" -nobrowse -quiet
  filter='*'; [ "$fs" = ExFAT ] && filter='Scanner.SeesTheSame*:CoordinatorTest.*-*HardLink*:*Links*'
  echo "== $fs"; A2_DISK_IMAGE=1 TMPDIR=$work/$fs "$bin/a2_integration_tests" --gtest_brief=1 --gtest_filter="$filter" || failed=1
done
m=$work/APFS; echo x > "$m/holiday.jpg"
"$bin/a2cli" --index "$work/i" --root "$m" --watch holiday > "$work/watch.log" 2>&1 & pid=$!
sleep 4; retry "detaching" hdiutil detach "$m" -force; sleep 4
retry "attaching again" hdiutil attach "$work/APFS.dmg" -mountpoint "$m" -nobrowse; echo y > "$m/holiday two.jpg"; sleep 8
kill $pid; cat "$work/watch.log"
grep -q "holiday two.jpg" "$work/watch.log" || { echo "FAILED: the drive was not picked up again"; failed=1; }
exit $failed

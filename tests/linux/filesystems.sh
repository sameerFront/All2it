#!/bin/bash
# filesystems.sh <folder with test programs>: runs the integration tests on real file systems in loop devices, then
# unmounts one while it is being watched, and fills one up. Needs root through sudo; touches only its own image files.
set -euo pipefail
bin=$(realpath "$1"); work=$(mktemp -d); failed=0
mounted=(); cleanup() { for m in "${mounted[@]}"; do sudo umount -l "$m" 2>/dev/null || true; done; rm -rf "$work"; }; trap cleanup EXIT
volume() { # type size-in-MB mkfs-command...
  local type=$1 size=$2; shift 2
  truncate -s "${size}M" "$work/$type.img"; "$@" "$work/$type.img" > /dev/null 2>&1; mkdir -p "$work/$type"
  local opt=loop; case $type in vfat|exfat) opt=loop,uid=$(id -u),gid=$(id -g);; esac
  sudo mount -t "$type" -o "$opt" "$work/$type.img" "$work/$type" || { echo "SKIP $type: this kernel cannot mount it"; return 1; }
  mounted+=("$work/$type"); sudo chown "$(id -u):$(id -g)" "$work/$type" 2>/dev/null || true
}
for spec in "ext4 300 mkfs.ext4 -q" "xfs 400 mkfs.xfs -q" "btrfs 300 mkfs.btrfs -q" "exfat 300 mkfs.exfat" "vfat 300 mkfs.vfat -F 32"; do
  set -- $spec; type=$1
  volume "$@" || continue
  # FAT knows neither hard links, permissions, nor all names.
  filter='*'; case $type in vfat|exfat) filter='Scanner.SeesTheSame*:CoordinatorTest.*-*HardLink*:*Links*';; esac
  echo "== $type"
  TMPDIR=$work/$type "$bin/a2_integration_tests" --gtest_brief=1 --gtest_filter="$filter" || failed=1
done

echo "== unmounting a watched drive and connecting it again"
volume ext3 100 mkfs.ext3 -q; m=$work/ext3; echo x > "$m/holiday.jpg"
"$bin/a2cli" --index "$work/i" --root "$m" --watch holiday > "$work/watch.log" 2>&1 & pid=$!
sleep 3; sudo umount "$m"; sleep 4
sudo mount -o loop "$work/ext3.img" "$m"; echo y > "$m/holiday two.jpg"; sleep 6
kill $pid; cat "$work/watch.log"
grep -q "holiday two.jpg" "$work/watch.log" || { echo "FAILED: the drive was not picked up again"; failed=1; }

echo "== full disk"
volume ext2 20 mkfs.ext2 -q; m=$work/ext2; mkdir "$m/data"; for i in $(seq 200); do echo x > "$m/data/file $i"; done
"$bin/a2cli" --index "$m/index" --root "$m/data" --count file
before=$(sha256sum "$m/index" | cut -c1-64)
dd if=/dev/zero of="$m/fill" bs=1M 2>/dev/null || true; dd if=/dev/zero of="$m/fill2" bs=1k 2>/dev/null || true
rm "$m/data/file 1"; touch "$m/data/renamed" 2>/dev/null || true
"$bin/a2cli" --index "$m/index" --root "$m/data" --count file || failed=1
rm "$m/fill" "$m/fill2"
"$bin/a2cli" --index "$m/index" --root "$m/data" --count file || failed=1
[ ! -e "$m/index.damaged" ] || { echo "FAILED: the index was damaged by the full disk"; failed=1; }
echo "index before: $before"
exit $failed

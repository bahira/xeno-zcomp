#!/bin/sh
# Load the XENO-backed zram and verify a real device round-trip.
#   ./test.sh <kernel-source-tree> [xeno_zcomp_kernel.ko]
# Needs root, and a kernel whose running build matches the tree.
set -eu

KDIR=${1:?usage: test.sh <kernel tree> [scomp module]}
SCOMP=${2:-}
ZRAM="$KDIR/drivers/block/zram/zram.ko"

[ -f "$ZRAM" ] || { echo "build zram first: $ZRAM" >&2; exit 1; }

modprobe -r zram 2>/dev/null || true
insmod "$ZRAM"
if [ -n "$SCOMP" ]; then
    insmod "$SCOMP"
fi

algo=$(cat /sys/block/zram0/comp_algorithm)
echo "comp_algorithm: $algo"
echo "$algo" | grep -q xeno || { echo "xeno backend not available" >&2; exit 1; }
echo xeno > /sys/block/zram0/comp_algorithm
echo "selected: $(cat /sys/block/zram0/comp_algorithm)"

echo $((64 * 1024 * 1024)) > /sys/block/zram0/disksize
DEV=/dev/zram0
if [ ! -e "$DEV" ]; then
    MAJ=$(cut -d: -f1 /sys/block/zram0/dev)
    MIN=$(cut -d: -f2 /sys/block/zram0/dev)
    mknod "$DEV" b "$MAJ" "$MIN"
fi

T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# Mixed workload: text, zeros, random, 64 pages each of the three.
for i in $(seq 1 64); do
    yes "xeno zram page $i" | head -c 4096
    head -c 4096 /dev/zero
    head -c 4096 /dev/urandom
done > "$T/in"

dd if="$T/in" of="$DEV" bs=4096 conv=notrunc status=none
dd if="$DEV" of="$T/out" bs=4096 count=$(($(stat -c %s "$T/in") / 4096)) status=none
cmp "$T/in" "$T/out"
echo "zram round-trip: OK bit-exact ($(stat -c %s "$T/in") bytes)"

echo "--- mm_stat: orig_data_size compr_data_size mem_used ... ---"
cat /sys/block/zram0/mm_stat

echo 1 > /sys/block/zram0/reset
modprobe -r zram 2>/dev/null || true

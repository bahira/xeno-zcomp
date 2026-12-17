# XENO as a zram backend

`zram` since 6.11 uses its own backend registry (`drivers/block/zram/zcomp.c`,
a static `backends[]` array) instead of the crypto API. There is no
registration hook for out-of-tree backends, so this directory carries a small
in-tree patch that adds XENO (`xt_tans.h`) as a zram compressor.

## Apply and build

```sh
cd /path/to/linux-source
zcat /proc/config.gz > .config        # use the running kernel's exact config
make olddefconfig
/path/to/xeno-zcomp/zram/apply.sh .
make -j"$(nproc)" vmlinux             # Module.symvers with the real CRCs
make drivers/block/zram/zram.ko
```

Then, with the matching kernel running:

```sh
insmod drivers/block/zram/zram.ko
cat /sys/block/zram0/comp_algorithm      # -> "xeno ..." appears
echo xeno > /sys/block/zram0/comp_algorithm
echo $((64*1024*1024)) > /sys/block/zram0/disksize
mkfs.ext4 /dev/zram0 && mount /dev/zram0 /mnt
# write, read back, cmp; /sys/block/zram0/mm_stat shows the compressed size
```

## Honest limits

- This is a proof-of-integration patch, not an upstreamable series: the
  backend is compiled unconditionally into `zram.ko` (no Kconfig option yet).
- `xt_tans.h` is copied into `drivers/block/zram/` by `apply.sh` so the in-tree
  build sees the same single codec file as the scomp module and the userspace
  test.
- The codec is GPR-only, no FPU state, so it is safe in atomic contexts.

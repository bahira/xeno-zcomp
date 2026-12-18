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

## Build-environment fidelity (what loading actually requires)

`insmod` checks more than the vermagic string. Measured on WSL2
6.18.58.1-microsoft-standard-WSL2:

- vermagic must match exactly: `6.18.58.1-microsoft-standard-WSL2 SMP preempt
  mod_unload modversions` (ours does).
- `.gnu.linkonce.this_module` must have the running kernel's
  `sizeof(struct module)`. Its fields are config-gated, e.g.
  `CONFIG_DEBUG_INFO_BTF_MODULES` adds one (`include/linux/module.h`), so a
  config that "only drops debug info" can still produce an unloadable module.
- Every modversion CRC must match. The official Microsoft `zram.ko`
  (`/lib/modules/$(uname -r)/kernel/drivers/block/zram/zram.ko`) is the ground
  truth: `modprobe --dump-modversions` on both files tells you how close you
  are (68/88 symbols matched in our first faithful-config attempt, with
  `module_layout` differing, so several structs still had different layouts).
- The lesson: build from the exact tag, keep the exact config, and compare
  CRCs against the official `.ko` before claiming the module can load.

`.github/workflows/zram-kernel.yml` does the full build in CI (no local load)
and gates the `module_layout` CRC against the official value.

## QEMU proof (2026-12-18) - the backend really works in zram

Loading `zram.ko` into the *running* WSL kernel is blocked by the modversion
CRCs (see above), so we booted our own build in QEMU instead - a full kernel
with zram+zsmalloc builtin, our backend compiled in - and ran a real device
round-trip inside the VM:

```
comp_algorithm: [lzo-rle] lzo xeno
selected: lzo-rle lzo [xeno]
RESULT: zram round-trip OK bit-exact (786432 bytes)
mm_stat:   786432   388394   393216        0   393216       64        0       64       64
```

So XENO is selectable as a zram compressor, a 768 KiB mixed workload
(text + zeros + urandom) round-trips bit-exactly, and it compresses to
388394 bytes = 49.4% (the urandom third is incompressible, so this is a
floor, not a champion ratio). Reproduced by the CI workflow's QEMU step.

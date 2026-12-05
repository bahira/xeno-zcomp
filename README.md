# XENO zcomp

A GPR-only tANS compressor for the Linux kernel `zram`/`zcomp` path, so memory
compression needs no `kernel_fpu_begin()` and no preemption disabling.

[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)

## Status: not implemented

This repository is the home for the kernel module when it exists. Nothing here
runs yet.

## Why it is feasible

The 11-bit zero-gap tANS decoder in [xeno](https://github.com/bahira/xeno) uses
`uint64_t`, `_bzhi_u64` and an 8 KiB L1 table: **zero FPU/XMM/YMM registers**.
That is exactly what a `zcomp` backend needs, where using the FPU requires
saving state and disabling preemption.

Measured on CPU: 47.64% on a 32 MiB corpus, `memcmp == 0`, decode 0.43-0.71 GiB/s
depending on cores.

## Plan

1. Port the tANS-11 encoder/decoder to kernel C (no libc, no malloc).
2. Implement the `zcomp_ops` interface (`zcomp_create`, `compress`, `decompress`,
   `destroy`).
3. Benchmark against `lzo`, `lz4`, `zstd` and `deflate` on real page workloads.
4. Upstream as an out-of-tree module first.

## Honest limits

- This machine has no Linux kernel build tree and no WSL kernel headers for
  modules; the work is untested here.
- The CPU decoder is fast, but kernel gains depend on the page workload.

## License

MIT.

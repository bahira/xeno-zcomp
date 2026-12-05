# XENO zcomp

A GPR-only tANS compressor for the Linux kernel `zram`/`zcomp` path, so memory
compression needs no `kernel_fpu_begin()` and no preemption disabling.

[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)

## Status

- **Codec core: implemented and verified** in [`xp_zcomp.c`](xp_zcomp.c): the
  11-bit zero-gap tANS-11 engine (8 lanes, `_bzhi_u64`, 8 KiB L1 table, no
  FPU/XMM/YMM state) behind a 4-byte length header with zero padding to a
  multiple of 8.
- **Kernel module: not implemented.** `zcomp_ops` needs a kernel build tree and
  module headers, which this machine does not have; nothing here pretends to be
  the kernel glue.

## Measured on this machine (i7-7660U, 2 cores, WSL Ubuntu, gcc 13.3)

1 MiB per corpus, `-O3 -march=native -mbmi2`:

| corpus | compressed | ratio | enc MB/s | dec MB/s | round-trip |
|---|---:|---:|---:|---:|---|
| zeros | 0.000 MiB | 0.00% | 173.3 | 227.5 | OK |
| random | 1.001 MiB | 100.08% | 54.4 | 178.2 | OK |
| text | 0.547 MiB | 54.72% | 90.3 | 114.9 | OK |
| page, 75% zero | 0.351 MiB | 35.09% | 66.0 | 285.6 | OK |
| low entropy (3 bit) | 0.375 MiB | 37.51% | 73.6 | 284.3 | OK |

`memcmp == 0` on all five corpora. Clean under ASan + UBSan after replacing the
engine's unaligned pointer casts with `memcpy` (the compiler keeps the same
x86 instruction, but the code is now defined behaviour and portable).

## Honest limits

- Raw byte model, no LZ front-end: incompressible data expands slightly
  (100.08%), as expected for a pure entropy coder.
- The 8-lane tail only codes `N/8` groups; the wrapper stores the length and
  zero-pads, which avoids the known short-stream tail edge case of tANS-11.
- Decode speed is corpus-dependent (115-285 MB/s here); the 0.43-0.71 GiB/s
  figure of the earlier report was on a different corpus and is not reproduced.
- Kernel gains depend on the page workload and cannot be measured without the
  module.

## Build and run

Linux or WSL (POSIX, AVX2 + BMI2):

```bash
gcc -O3 -march=native -mbmi2 xp_zcomp.c -o xp_zcomp
./xp_zcomp
```

Exits 0 when every corpus round-trips.

## Plan (kernel side, blocked here)

1. Port the codec to kernel C (no libc, no malloc).
2. Implement the `zcomp_ops` interface (`zcomp_create`, `compress`,
   `decompress`, `destroy`).
3. Benchmark against `lzo`, `lz4`, `zstd` and `deflate` on real page workloads.
4. Upstream as an out-of-tree module first.

## License

MIT.

<div align="center">

# `xeno-zcomp`

**GPR-Only `tANS-11` Compressor for the Linux Kernel `zram` / `scomp` Path (Zero FPU State, Zero Preemption Disable)**

[![CI](https://github.com/bahira/xeno-zcomp/actions/workflows/ci.yml/badge.svg)](https://github.com/bahira/xeno-zcomp/actions/workflows/ci.yml)
[![zram-kernel](https://github.com/bahira/xeno-zcomp/actions/workflows/zram-kernel.yml/badge.svg)](https://github.com/bahira/xeno-zcomp/actions/workflows/zram-kernel.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Ko-fi](https://img.shields.io/badge/Support-Ko--fi-ff5e5b?logo=ko-fi&logoColor=white)](https://ko-fi.com/bahira)

**[Architecture](#architecture)** · **[QEMU `zram` Verification](#status--qemu-zram-boot)** · **[Measured Benchmarks](#measured-benchmarks)** · **[Build & Run](#build-and-run)** · **[Honest Limits](#honest-limits)** · **[Observatory (20 Sites)](#xeno-20-site-ecosystem-observatory)**

</div>

---

A GPR-only 11-bit zero-gap `tANS-11` compressor targeting the Linux kernel `zram` / crypto `scomp` path — requiring **no `kernel_fpu_begin()`**, no XMM/YMM state, and no preemption disabling.

## Architecture

```mermaid
flowchart LR
    PG["4 KiB Kernel Page"] --> SC["xeno_zcomp_kernel.c<br/>crypto scomp ('xeno')"]
    SC --> TANS["xt_tans.h (shared GPR-only)<br/>8-lane tANS-11 · 8 KiB L1 table<br/>zero FPU/XMM/YMM"]
    TANS --> ZS["zsmalloc / zram0<br/>bit-exact QEMU boot verified"]
```

## Status & QEMU `zram` Boot

- **Codec core ([`xp_zcomp.c`](xp_zcomp.c)):** 11-bit zero-gap `tANS-11` engine (`8` lanes, `_bzhi_u64`, `8 KiB` L1 table, no FPU/XMM/YMM state) behind a 4-byte length header with zero padding to a multiple of 8. Shared kernel/userspace header [`xt_tans.h`](xt_tans.h) passes `xt_tans_test.c` (bit-exact, matching `xp_zcomp` ratios).
- **Kernel module ([`xeno_zcomp_kernel.c`](xeno_zcomp_kernel.c)):** registers crypto `scomp` algorithm `xeno` (modern `zram` path, `kmalloc` tables, no FPU state). Built against Ubuntu `linux-headers-6.8.0-155-generic` (`gcc 13.3`) → `xeno_zcomp_kernel.ko`.
- **QEMU boot verification (`.github/workflows/zram-kernel.yml`, Linux `6.18.58.1` tree):** compiled-in `zram` + `zsmalloc` asserts a real device round-trip (`49.4%` on mixed text+zeros+urandom — incompressible urandom third sets the floor):

```text
comp_algorithm: [lzo-rle] lzo xeno
selected: lzo-rle lzo [xeno]
RESULT: zram round-trip OK bit-exact (786432 bytes)
mm_stat:   786432   388394   393216        0   393216       64        0       64       64
```

See [`zram/README.md`](zram/README.md) for details (note: `zram/backend_xeno.{c,h}` are allowlisted `GPL-2.0-or-later` kernel-integration files).

## Measured Benchmarks

Machine: i7-7660U, 2 cores, WSL Ubuntu, `gcc 13.3`, `1 MiB` per corpus, `-O3 -march=native -mbmi2`:

| Corpus | Compressed | Ratio | Enc MB/s | Dec MB/s | Round-trip |
| :--- | ---: | ---: | ---: | ---: | :--- |
| `zeros` | `0.000 MiB` | `0.00%` | `173.3` | `227.5` | OK (`memcmp == 0`) |
| `random` | `1.001 MiB` | `100.08%` | `54.4` | `178.2` | OK (`memcmp == 0`) |
| `text` | `0.547 MiB` | `54.72%` | `90.3` | `114.9` | OK (`memcmp == 0`) |
| `page, 75% zero` | `0.351 MiB` | `35.09%` | `66.0` | `285.6` | OK (`memcmp == 0`) |
| `low entropy (3 bit)` | `0.375 MiB` | `37.51%` | `73.6` | `284.3` | OK (`memcmp == 0`) |

Clean under `ASan + UBSan` after replacing unaligned pointer casts with `memcpy`.

## Build and Run

```bash
# Userspace proof (Linux / WSL, AVX2 + BMI2)
gcc -O3 -march=native -mbmi2 xp_zcomp.c -o xp_zcomp && ./xp_zcomp
gcc -O3 xt_tans_test.c -o xt_tans_test && ./xt_tans_test

# Kernel module build
make module                       # KDIR=/lib/modules/$(uname -r)/build by default
sudo modprobe xeno_zcomp
echo xeno > /sys/block/zram0/comp_algorithm
```

## Honest Limits

- **Not load-tested into the running WSL kernel:** modversion CRCs cannot be reproduced off Microsoft's build farm (`zram.ko` `module_layout` is `0x173c7815`, ours differs); verification runs inside QEMU with `zram` + `zsmalloc` built in.
- Raw byte model, no LZ front-end: incompressible data expands slightly (`100.08%`).
- 8-lane tail only codes `N/8` groups; the wrapper stores length and zero-pads to avoid short-stream tail edge cases.
- Decode speed is corpus-dependent (`115–285 MB/s` here); the earlier `0.43–0.71 GiB/s` report figure was on a different corpus and is not reproduced.
- One `-Wframe-larger-than` warning remains (`1688 B` in `xt_comp`).
- Pending: load test + `dmesg` on a matching host kernel, and head-to-head page benchmarks vs `lzo`/`lz4`/`zstd`/`deflate`.

## XENO 20-Site Ecosystem Observatory

| Repository | Layer | Live GitHub Pages |
| :--- | :--- | :--- |
| **[`bahira/bahira.github.io`](https://github.com/bahira/bahira.github.io)** | Central Silicon Studio Hub (14 zero-import WASMs) | **[bahira.github.io](https://bahira.github.io/)** |
| **[`bahira/xeno`](https://github.com/bahira/xeno)** | Lossless `BF16`, `DS41-Fast`, `SimpleLoop` `LoopKV`, CUDA | **[bahira.github.io/xeno](https://bahira.github.io/xeno/)** |
| **[`bahira/xeno-lang`](https://github.com/bahira/xeno-lang)** | `XL v2.6.1` (`C99 / AVX-512 VNNI / 0-import WASM32 SIMD128 / CUDA / WGSL, 11-tool MCP + SE(3) WASM + Lean 4 proofs`) | **[bahira.github.io/xeno-lang](https://bahira.github.io/xeno-lang/)** |
| **[`bahira/xeno-osfs`](https://github.com/bahira/xeno-osfs)** | Transparent VFS (`LD_PRELOAD` / Win32 IAT) & `XVM v1`–`v6` | **[bahira.github.io/xeno-osfs](https://bahira.github.io/xeno-osfs/)** |
| **[`bahira/SpearVM`](https://github.com/bahira/SpearVM)** | CPU SIMD math, `SPUR-TERNLOG` W^X JIT, DFlash2 & LFlash | **[bahira.github.io/SpearVM](https://bahira.github.io/SpearVM/)** |
| **[`bahira/xeno-browser`](https://github.com/bahira/xeno-browser)** | Auto-hybrid browser, `PDF-SHIELD`, `GSUB-SHIELD`, `XMVP` | **[bahira.github.io/xeno-browser](https://bahira.github.io/xeno-browser/)** |
| **[`bahira/kernel-forge`](https://github.com/bahira/kernel-forge)** | Exact Bernstein minimax proofs, `KILO-PDF`, `S1` | **[bahira.github.io/kernel-forge](https://bahira.github.io/kernel-forge/)** |
| **[`bahira/xeno-kernel`](https://github.com/bahira/xeno-kernel)** | Bare-metal UEFI x86-64 microkernel (QEMU/OVMF) | **[bahira.github.io/xeno-kernel](https://bahira.github.io/xeno-kernel/)** |
| **[`bahira/Vaektor`](https://github.com/bahira/Vaektor)** | SE(3) `exp`/`log`/6×6 Jacobian (`MIT`) | **[bahira.github.io/Vaektor](https://bahira.github.io/Vaektor/)** |
| **[`bahira/omega-inference`](https://github.com/bahira/omega-inference)** | Exact integer decision certs + `S3` router (`Apache-2.0`) | **[bahira.github.io/omega-inference](https://bahira.github.io/omega-inference/)** |
| **[`bahira/xeno-jepa`](https://github.com/bahira/xeno-jepa)** | BF16 JEPA + `S4` block-SO(3) + `S5` certified rollouts | **[bahira.github.io/xeno-jepa](https://bahira.github.io/xeno-jepa/)** |
| **[`bahira/xeno-video`](https://github.com/bahira/xeno-video)** | `.xv v2` (`I-LZ`/`P-LZ`), `XSV1 v2`, `S6` GF(2) self-healing | **[bahira.github.io/xeno-video](https://bahira.github.io/xeno-video/)** |
| **[`bahira/xeno-db`](https://github.com/bahira/xeno-db)** | Columnar OLAP + `S7` exact `TOP-K` + `S8 PLATO-DB` | **[bahira.github.io/xeno-db](https://bahira.github.io/xeno-db/)** |
| **[`bahira/superspear`](https://github.com/bahira/superspear)** | Symbolic regression (`143` kernels / `90` fast slots) + PULSE v2 | **[bahira.github.io/superspear](https://bahira.github.io/superspear/)** |
| **[`bahira/experiments`](https://github.com/bahira/experiments)** | Open lab & Paper 1 track (`TMLR`/`ICML 2027`) | **[bahira.github.io/experiments](https://bahira.github.io/experiments/)** |
| **[`bahira/xeno-showcase`](https://github.com/bahira/xeno-showcase)** | Public showcase — every claim with raw command/stdout | **[bahira.github.io/xeno-showcase](https://bahira.github.io/xeno-showcase/)** |
| **[`bahira/xeno-audit-cli`](https://github.com/bahira/xeno-audit-cli)** | Readiness audit & receipt-grounding hard-veto CLI | **[bahira.github.io/xeno-audit-cli](https://bahira.github.io/xeno-audit-cli/)** |
| **[`bahira/xeno-arch`](https://github.com/bahira/xeno-arch)** | `XIB-v4` breakthroughs B1–B9 (`MIT`) | **[bahira.github.io/xeno-arch](https://bahira.github.io/xeno-arch/)** |
| **[`bahira/xeno-olap-wasm`](https://github.com/bahira/xeno-olap-wasm)** | Browser-native compressed columnar OLAP WASM | **[bahira.github.io/xeno-olap-wasm](https://bahira.github.io/xeno-olap-wasm/)** |
| **[`bahira/xpv4-quantum-d128`](https://github.com/bahira/xpv4-quantum-d128)** | Exact Pauli-Z ground state & Gibbs (`MIT`) | **[bahira.github.io/xpv4-quantum-d128](https://bahira.github.io/xpv4-quantum-d128/)** |

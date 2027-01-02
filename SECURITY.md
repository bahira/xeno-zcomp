# Security Policy

## Supported Versions

Only the latest release / `main` branch of `bahira/xeno-zcomp` receives security fixes.

## Threat Model & Guarantees

- **Untrusted compressed streams**: `xt_decomp_ws()` / `xt_decomp()` (`xt_tans.h`) enforce strict checks on `in_len`, symbol count `ns`, duplicate symbols, frequency bounds (`1..XT_L`), normalized sum (`== XT_L`), 8-lane lengths against remaining input, and bounded 8-byte loads (`xt_load8_bounded()`).
- **Kernel memory safety & GPR-only execution**: `zram/backend_xeno.c` compiles with `#define XT_NO_ALLOC` and preallocates `struct xt_ws` once in `xeno_create()`, eliminating per-page `kmalloc`/`kfree` calls on `compress`/`decompress` hot paths. No FPU/XMM/YMM state is touched. (The standalone crypto `scomp` wrapper `xeno_zcomp_kernel.c` still performs per-call `kmalloc` pending kernel-header CI migration to `.alloc_ctx`.)
- **CI hardening**: `xt_tans_test.c` and the user-space `zram/backend_xeno.c` mock harness (`zram/test_backend_xeno_mock.c`) run under `-Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all`.

## Reporting a Vulnerability

Please open a private security advisory on GitHub (`Security -> Advisories -> Report a vulnerability`) in [`bahira/xeno-zcomp`](https://github.com/bahira/xeno-zcomp/security/advisories) with a minimal reproducing input, compiler flags / kernel version, and expected vs. observed behavior. Do not post exploit payloads in public issues before triage.

// SPDX-License-Identifier: MIT
// xt_tans_test.c - userspace round-trip proof of the exact codec that runs in
// the zram kernel module (xt_tans.h): same 8-lane tANS-11 engine, same checks.
//
//   gcc -O3 -Wall -Wextra xt_tans_test.c -o xt_tans_test
//   ./xt_tans_test
//
// Exits 0 only if every corpus round-trips with memcmp == 0.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define XT_ALLOC(sz) malloc(sz)
#define XT_FREE(p)   free(p)
#include "xt_tans.h"

static uint64_t zrng = 0x123456789ABCDEFULL;
static uint32_t zrand(void)
{
    zrng = zrng * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint32_t)(zrng >> 32);
}

static void gen_corpus(int kind, u8 *buf, size_t n)
{
    const char *txt = "the quick brown fox jumps over the lazy dog; xeno zcomp page corpus. ";
    size_t tl = strlen(txt);

    for (size_t i = 0; i < n; i++) {
        switch (kind) {
        case 0: buf[i] = 0; break;
        case 1: buf[i] = (u8)zrand(); break;
        case 2: buf[i] = (u8)txt[i % tl]; break;
        case 3: buf[i] = (i % 4096) < 3072 ? 0 : (u8)zrand(); break;
        default: buf[i] = (u8)(zrand() & 7); break;
        }
    }
}

static const char *kind_name[5] = {"zeros", "random", "text", "page-75%-zero", "low-entropy-3bit"};

static int check(const u8 *in, size_t n, u8 *out, size_t outcap, u8 *dec, u8 *sc, int verbose)
{
    int c = xt_comp(in, n, out, outcap, sc);
    if (c < 0) { printf("comp FAIL %d\n", c); return 1; }
    memset(out + c, 0, 8);                 // the tail reads 8-byte words
    if (xt_decomp(out, n, dec) != 0) { printf("decomp FAIL\n"); return 1; }
    if (memcmp(in, dec, n) != 0) { printf("MEMCMP FAIL\n"); return 1; }
    if (verbose)
        printf("  n=%zu -> %d B (%.2f%%)  round-trip OK\n", n, c, 100.0 * c / n);
    return 0;
}

int main(void)
{
    const size_t N = 1u << 20;
    u8 *in = malloc(N), *out = malloc(2 * N + 4096), *dec = malloc(N), *sc = malloc(2 * N + 4096);
    int failures = 0;

    if (!in || !out || !dec || !sc) { fprintf(stderr, "OOM\n"); return 1; }
    printf("XENO tANS-11 shared codec (xt_tans.h) - userspace proof\n");
    printf("%-16s %10s %8s  %s\n", "corpus", "comp(B)", "ratio", "round-trip");
    for (int kind = 0; kind < 5; kind++) {
        gen_corpus(kind, in, N);
        int c = xt_comp(in, N, out, 2 * N + 4096, sc);
        memset(out + (c < 0 ? 0 : c), 0, 8);
        int f = c < 0 || xt_decomp(out, N, dec) != 0 || memcmp(in, dec, N) != 0;
        failures += f;
        printf("%-16s %10d %7.2f%%  %s\n", kind_name[kind], c,
               100.0 * c / N, f ? "FAIL" : "OK memcmp==0");
    }
    // Edge sizes, including the single-symbol path and a non-power-of-two.
    printf("edge sizes:\n");
    size_t sizes[] = {8, 16, 4096, 4104, 65536};
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        gen_corpus(2, in, sizes[k]);
        failures += check(in, sizes[k], out, 2 * N + 4096, dec, sc, 1);
    }
    memset(in, 0x5A, 64);                  // one symbol only (0xFF path)
    failures += check(in, 64, out, 2 * N + 4096, dec, sc, 1);
    printf(failures ? "\nFAILURES: %d\n" : "\nALL PASS (bit-exact)\n", failures);
    free(in); free(out); free(dec); free(sc);
    return failures ? 1 : 0;
}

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
    if (xt_decomp(out, (size_t)c, n, dec) != 0) { printf("decomp FAIL\n"); return 1; }
    if (memcmp(in, dec, n) != 0) { printf("MEMCMP FAIL\n"); return 1; }
    if (verbose)
        printf("  n=%zu -> %d B (%.2f%%)  round-trip OK\n", n, c, 100.0 * c / n);
    return 0;
}

static int test_malformed(void)
{
    int fail = 0;
    u8 sample[64];
    u8 out[4096], dec[64], sc[4096];
    for (size_t i = 0; i < sizeof sample; i++) sample[i] = (u8)(i * 37u + 1u);

    // cap = 0, 1, and too-small for header (ns > 1)
    u8 *tiny = malloc(16);
    if (!tiny) return 1;
    if (xt_comp(sample, sizeof sample, tiny, 0, sc) != -28) { printf("cap=0 FAIL\n"); fail++; }
    if (xt_comp(sample, sizeof sample, tiny, 1, sc) != -28) { printf("cap=1 FAIL\n"); fail++; }
    if (xt_comp(sample, sizeof sample, tiny, 10, sc) != -28) { printf("cap=10 FAIL\n"); fail++; }
    memset(sample, 0x77, sizeof sample);
    if (xt_comp(sample, sizeof sample, tiny, 0, sc) != -28) { printf("rle cap=0 FAIL\n"); fail++; }
    if (xt_comp(sample, sizeof sample, tiny, 1, sc) != -28) { printf("rle cap=1 FAIL\n"); fail++; }
    if (xt_comp(sample, sizeof sample, tiny, 2, sc) != 2) { printf("rle cap=2 FAIL\n"); fail++; }
    // Non-multiple-of-8 N
    if (xt_comp(sample, 7, out, sizeof out, sc) != -22) { printf("N%%8 FAIL\n"); fail++; }
    free(tiny);

    // Truncated headers (in_len = 0, 1, partial symbol table)
    u8 empty[2] = {0x01, 0xFF};
    if (xt_decomp(empty, 0, 64, dec) != -22) { printf("in_len=0 FAIL\n"); fail++; }
    if (xt_decomp(empty, 1, 64, dec) != -22) { printf("in_len=1 FAIL\n"); fail++; }
    if (xt_decomp(empty, 2, 64, dec) != -22) { printf("ns=256 trunc FAIL\n"); fail++; }

    // Unknown tag
    u8 badtag[4] = {0x42, 0x00, 0x00, 0x00};
    if (xt_decomp(badtag, 4, 64, dec) != -22) { printf("badtag FAIL\n"); fail++; }

    // Valid compressed stream, then truncate at every length < c
    for (size_t i = 0; i < sizeof sample; i++) sample[i] = (u8)(i & 7u);
    int c = xt_comp(sample, sizeof sample, out, sizeof out, sc);
    if (c <= 0) { printf("malformed prep comp FAIL %d\n", c); return 1; }
    // Verify exact unpadded buffer (no 8-byte slack!) works under ASan
    u8 *exact = malloc((size_t)c);
    if (!exact) return 1;
    memcpy(exact, out, (size_t)c);
    if (xt_decomp(exact, (size_t)c, sizeof sample, dec) != 0 || memcmp(sample, dec, sizeof sample) != 0) {
        printf("unpadded exact decomp FAIL\n"); fail++;
    }
    free(exact);
    for (int t = 0; t < c; t++) {
        u8 *tr = t ? malloc((size_t)t) : NULL;
        if (t && !tr) return 1;
        if (t) memcpy(tr, out, (size_t)t);
        if (xt_decomp(tr ? tr : out, (size_t)t, sizeof sample, dec) != -22) {
            printf("trunc t=%d/%d FAIL\n", t, c); fail++;
            free(tr);
            break;
        }
        free(tr);
    }

    // sum(norm) != XT_L
    u8 badsum[2 + 6 + 48 + 8];
    memset(badsum, 0, sizeof badsum);
    badsum[0] = 0x01; badsum[1] = 1; // ns = 2
    badsum[2] = 0; badsum[3] = 0x00; badsum[4] = 0x04; // 1024
    badsum[5] = 1; badsum[6] = 0xFF; badsum[7] = 0x03; // 1023 (sum = 2047)
    if (xt_decomp(badsum, sizeof badsum, 64, dec) != -22) { printf("sum!=2048 FAIL\n"); fail++; }

    // norm[s] > XT_L
    u8 bignorm[2 + 3 + 48 + 8];
    memset(bignorm, 0, sizeof bignorm);
    bignorm[0] = 0x01; bignorm[1] = 0; // ns = 1
    bignorm[2] = 0; bignorm[3] = 0x01; bignorm[4] = 0x08; // 2049
    if (xt_decomp(bignorm, sizeof bignorm, 64, dec) != -22) { printf("norm>2048 FAIL\n"); fail++; }

    // Duplicate symbol in table
    u8 dupsym[2 + 6 + 48 + 8];
    memset(dupsym, 0, sizeof dupsym);
    dupsym[0] = 0x01; dupsym[1] = 1;
    dupsym[2] = 5; dupsym[3] = 0x00; dupsym[4] = 0x04;
    dupsym[5] = 5; dupsym[6] = 0x00; dupsym[7] = 0x04;
    if (xt_decomp(dupsym, sizeof dupsym, 64, dec) != -22) { printf("dupsym FAIL\n"); fail++; }

    // lv = 0xFFFFFFFF
    u8 biglv[2 + 6 + 48 + 8];
    memset(biglv, 0, sizeof biglv);
    biglv[0] = 0x01; biglv[1] = 1;
    biglv[2] = 0; biglv[3] = 0x00; biglv[4] = 0x04; // 1024
    biglv[5] = 1; biglv[6] = 0x00; biglv[7] = 0x04; // 1024
    u32 lv = 0xFFFFFFFFu;
    memcpy(biglv + 8 + 16, &lv, 4);
    if (xt_decomp(biglv, sizeof biglv, 64, dec) != -22) { printf("lv=0xFFFFFFFF FAIL\n"); fail++; }

    // lv = 0 on non-empty N (must reject truncated lane)
    u8 zerolv[2 + 6 + 48];
    memset(zerolv, 0, sizeof zerolv);
    zerolv[0] = 0x01; zerolv[1] = 1;
    zerolv[2] = 0; zerolv[3] = 0x00; zerolv[4] = 0x04;
    zerolv[5] = 1; zerolv[6] = 0x00; zerolv[7] = 0x04;
    if (xt_decomp(zerolv, sizeof zerolv, 64, dec) != -22) { printf("lv=0 FAIL\n"); fail++; }

    // ns = 256 with sum != XT_L and exact header size
    u8 ns256[2 + 256 * 3 + 48];
    memset(ns256, 0, sizeof ns256);
    ns256[0] = 0x01; ns256[1] = 255;
    for (int s = 0; s < 256; s++) {
        ns256[2 + s * 3] = (u8)s;
        ns256[2 + s * 3 + 1] = 8; // sum = 2048
        ns256[2 + s * 3 + 2] = 0;
    }
    ns256[2 + 255 * 3 + 1] = 9; // sum = 2049
    if (xt_decomp(ns256, sizeof ns256, 64, dec) != -22) { printf("ns=256 badsum FAIL\n"); fail++; }

    // N = 0 edge case
    if (xt_comp(sample, 0, out, 2, sc) != 2) { printf("N=0 comp FAIL\n"); fail++; }
    if (xt_decomp(out, 2, 0, dec) != 0) { printf("N=0 decomp FAIL\n"); fail++; }

    printf("malformed / bounds tests: %s\n", fail ? "FAIL" : "OK (all rejected with -EINVAL/-ENOSPC)");
    return fail;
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
        int f = c < 0 || xt_decomp(out, (size_t)c, N, dec) != 0 || memcmp(in, dec, N) != 0;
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
    failures += test_malformed();
    printf(failures ? "\nFAILURES: %d\n" : "\nALL PASS (bit-exact)\n", failures);
    free(in); free(out); free(dec); free(sc);
    return failures ? 1 : 0;
}

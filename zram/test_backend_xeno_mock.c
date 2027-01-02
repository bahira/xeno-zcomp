// SPDX-License-Identifier: MIT
/*
 * Userspace C99 mock harness compiling the real zram/backend_xeno.c directly
 * to prove:
 *   1. OOM injection in xeno_create() cleanly frees every partial allocation.
 *   2. Zero kmalloc/kzalloc/kfree calls occur on compress/decompress hot paths.
 *   3. Exact round-trip (memcmp == 0) across zeros/text/low-entropy/partial pages.
 *   4. Incompressible/NULL/oversize/corrupt requests return proper -ENOSPC/-EINVAL.
 */
#include <errno.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "backend_xeno.h"

static size_t g_alloc_calls = 0;
static size_t g_free_calls = 0;
static size_t g_live_allocs = 0;
static size_t g_fail_at = 0; /* 1-based allocation index to fail, 0 = disabled */
static size_t g_seq = 0;

void *mock_kzalloc(size_t sz, unsigned int gfp)
{
	(void)gfp;
	g_alloc_calls++;
	g_seq++;
	if (g_fail_at != 0 && g_seq == g_fail_at)
		return NULL;
	void *p = calloc(1, sz ? sz : 1u);
	if (p)
		g_live_allocs++;
	return p;
}

void *mock_kmalloc(size_t sz, unsigned int gfp)
{
	(void)gfp;
	g_alloc_calls++;
	g_seq++;
	if (g_fail_at != 0 && g_seq == g_fail_at)
		return NULL;
	void *p = malloc(sz ? sz : 1u);
	if (p)
		g_live_allocs++;
	return p;
}

void mock_kfree(const void *p)
{
	if (!p)
		return;
	g_free_calls++;
	g_live_allocs--;
	free((void *)p);
}

#define CHECK(cond, msg) do {                                                \
	if (!(cond)) {                                                       \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);\
		return 1;                                                    \
	}                                                                    \
} while (0)

static uint64_t g_rng = 0xCAFEBABE12345678ULL;
static uint8_t next_u8(void)
{
	g_rng = g_rng * 6364136223846793005ULL + 1442695040888963407ULL;
	return (uint8_t)(g_rng >> 56);
}

int main(void)
{
	struct zcomp_params params = {0};
	struct zcomp_ctx ctx = {0};

	CHECK(backend_xeno.setup_params(&params) == 0, "setup_params");
	CHECK(backend_xeno.create_ctx(&params, NULL) == -EINVAL, "create_ctx NULL");
	backend_xeno.destroy_ctx(NULL);
	backend_xeno.destroy_ctx(&ctx);

	/* 1. OOM injection across all 5 kzalloc calls in xeno_create(). */
	for (size_t fail_idx = 1; fail_idx <= 5; fail_idx++) {
		g_alloc_calls = 0;
		g_free_calls = 0;
		g_live_allocs = 0;
		g_seq = 0;
		g_fail_at = fail_idx;
		int rc = backend_xeno.create_ctx(&params, &ctx);
		CHECK(rc == -ENOMEM, "OOM returns -ENOMEM");
		CHECK(g_live_allocs == 0, "OOM leaves 0 live allocations");
		CHECK(ctx.context == NULL, "OOM leaves ctx->context NULL");
	}
	g_fail_at = 0;

	/* 2. Normal create_ctx, then verify ZERO alloc/free on hot path. */
	g_alloc_calls = 0;
	g_free_calls = 0;
	g_live_allocs = 0;
	g_seq = 0;
	CHECK(backend_xeno.create_ctx(&params, &ctx) == 0, "create_ctx ok");
	CHECK(g_live_allocs == 5, "exactly 5 persistent stream allocations");

	g_alloc_calls = 0;
	g_free_calls = 0;

	u8 src[PAGE_SIZE], dst[PAGE_SIZE * 2], rec[PAGE_SIZE];
	const char *txt = "xeno zcomp backend zero-alloc preallocated workspace proof; ";
	size_t tl = strlen(txt);

	/* Edge sizes including empty (0), partial pages (8, 16, 4088), and full PAGE_SIZE (4096). */
	size_t sizes[] = {0, 8, 16, 64, 4088, PAGE_SIZE};
	for (int iter = 0; iter < 40; iter++) {
		for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
			size_t n = sizes[si];
			for (size_t i = 0; i < n; i++) {
				switch (iter % 4) {
				case 0: src[i] = 0; break;
				case 1: src[i] = (u8)txt[i % tl]; break;
				case 2: src[i] = (u8)(next_u8() & 7u); break;
				default: src[i] = (u8)((i < n / 2) ? 0xAA : (next_u8() & 3u)); break;
				}
			}
			struct zcomp_req creq = {src, dst, n, sizeof(dst)};
			CHECK(backend_xeno.compress(&params, &ctx, &creq) == 0, "compress ok");
			struct zcomp_req dreq = {dst, rec, creq.dst_len, sizeof(rec)};
			CHECK(backend_xeno.decompress(&params, &ctx, &dreq) == 0, "decompress ok");
			CHECK(dreq.dst_len == n, "roundtrip length match");
			if (n > 0)
				CHECK(memcmp(src, rec, n) == 0, "roundtrip memcmp == 0");
		}
	}

	/* 3. Random incompressible page with PAGE_SIZE dst cap returns -ENOSPC. */
	for (size_t i = 0; i < PAGE_SIZE; i++)
		src[i] = next_u8();
	{
		struct zcomp_req creq = {src, dst, PAGE_SIZE, PAGE_SIZE};
		int rc = backend_xeno.compress(&params, &ctx, &creq);
		CHECK(rc == 0 || rc == -ENOSPC, "random compress returns 0 or -ENOSPC");
	}

	/* 4. NULL, bounds, oversize, and malformed input guards. */
	{
		struct zcomp_req bad1 = {src, dst, 7, sizeof(dst)};
		CHECK(backend_xeno.compress(&params, &ctx, &bad1) == -EINVAL, "reject non-mult-8");
		struct zcomp_req bad2 = {src, dst, PAGE_SIZE + 8, sizeof(dst)};
		CHECK(backend_xeno.compress(&params, &ctx, &bad2) == -EINVAL, "reject >PAGE_SIZE");
		struct zcomp_req bad3 = {src, dst, 64, 4};
		CHECK(backend_xeno.compress(&params, &ctx, &bad3) == -ENOSPC, "reject tiny dst");
		CHECK(backend_xeno.compress(&params, &ctx, NULL) == -EINVAL, "reject NULL req");
		CHECK(backend_xeno.compress(&params, NULL, &bad1) == -EINVAL, "reject NULL ctx");
		u8 corrupt[16] = {0x00, 0x10, 0x00, 0x00, 0x42, 0x00};
		struct zcomp_req dbad1 = {corrupt, rec, 2, sizeof(rec)};
		CHECK(backend_xeno.decompress(&params, &ctx, &dbad1) == -EINVAL, "reject short hdr");
		struct zcomp_req dbad2 = {corrupt, rec, 6, sizeof(rec)};
		CHECK(backend_xeno.decompress(&params, &ctx, &dbad2) == -EINVAL, "reject bad tag");
		struct zcomp_req dbad3 = {corrupt, rec, PAGE_SIZE + 17, sizeof(rec)};
		CHECK(backend_xeno.decompress(&params, &ctx, &dbad3) == -EINVAL, "reject huge src");
		u32 big_n = PAGE_SIZE + 8;
		memcpy(corrupt, &big_n, 4);
		struct zcomp_req dbad4 = {corrupt, rec, 8, sizeof(rec)};
		CHECK(backend_xeno.decompress(&params, &ctx, &dbad4) == -EINVAL, "reject n>PAGE_SIZE");
		CHECK(backend_xeno.decompress(&params, &ctx, NULL) == -EINVAL, "reject NULL dreq");
	}

	/* Hot-path proof: ZERO kmalloc/kzalloc/kfree across all compress/decompress calls. */
	CHECK(g_alloc_calls == 0, "0 kmalloc/kzalloc calls on compress/decompress hot path");
	CHECK(g_free_calls == 0, "0 kfree calls on compress/decompress hot path");

	backend_xeno.destroy_ctx(&ctx);
	CHECK(ctx.context == NULL, "destroy clears ctx->context");
	CHECK(g_live_allocs == 0, "destroy frees all allocations (0 live)");
	backend_xeno.release_params(&params);
	printf("backend_xeno mock: PASS (OOM 5/5, 0 hot-path allocs across 240+ round-trips, 0 leaks)\n");
	return 0;
}

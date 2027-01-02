// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * XENO tANS-11 backend for zram.
 *
 * zram 6.11+ keeps its backends in a static array (drivers/block/zram/zcomp.c),
 * with no registration API for out-of-tree backends, so this backend is built
 * into zram.ko by apply.sh. The codec is xt_tans.h, the exact same file the
 * xeno_zcomp crypto scomp module and the userspace xt_tans_test.c use.
 *
 * Wire format per page: u32 original length, then the tANS stream. zram stores
 * the compressed length itself, the u32 keeps the original length xt_decomp
 * needs (and lets a partial page round-trip).
 *
 * No FPU/XMM/YMM state is touched: the codec is GPR-only.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/errno.h>
#include <linux/types.h>
#include <linux/mm.h>

#include "zcomp.h"
#include "backend_xeno.h"

#define XT_ALLOC(sz) kmalloc((sz), GFP_KERNEL)
#define XT_FREE(p)   kfree(p)
#include "xt_tans.h"

#define XENO_HDR 4

struct xeno_ctx {
	u8 *pad;	/* decompress: compressed stream + 8 zero bytes of slack */
	u8 *out;	/* decompress: padded output, then copied to the page */
	u8 *sc;		/* compress: xt_comp scratch */
};

static int xeno_setup_params(struct zcomp_params *params)
{
	return 0;
}

static void xeno_release_params(struct zcomp_params *params)
{
}

static int xeno_create(struct zcomp_params *params, struct zcomp_ctx *ctx)
{
	struct xeno_ctx *xc = kzalloc(sizeof(*xc), GFP_KERNEL);

	if (!xc)
		return -ENOMEM;
	xc->pad = kzalloc(PAGE_SIZE + 16, GFP_KERNEL);
	xc->out = kzalloc(PAGE_SIZE + 16, GFP_KERNEL);
	xc->sc = kzalloc(PAGE_SIZE + PAGE_SIZE / 4 + 64, GFP_KERNEL);
	if (!xc->pad || !xc->out || !xc->sc) {
		kfree(xc->pad);
		kfree(xc->out);
		kfree(xc->sc);
		kfree(xc);
		return -ENOMEM;
	}
	ctx->context = xc;
	return 0;
}

static void xeno_destroy(struct zcomp_ctx *ctx)
{
	struct xeno_ctx *xc = ctx->context;

	if (!xc)
		return;
	kfree(xc->pad);
	kfree(xc->out);
	kfree(xc->sc);
	kfree(xc);
}

static int xeno_compress(struct zcomp_params *params, struct zcomp_ctx *ctx,
			 struct zcomp_req *req)
{
	struct xeno_ctx *xc = ctx->context;
	u32 n = (u32)req->src_len;
	int ret;

	if (req->src_len > PAGE_SIZE || req->src_len % 8)
		return -EINVAL;
	if (req->dst_len < XENO_HDR + 1)
		return -ENOSPC;
	memcpy(req->dst, &n, XENO_HDR);
	ret = xt_comp(req->src, req->src_len, req->dst + XENO_HDR,
		      req->dst_len - XENO_HDR, xc->sc);
	if (ret < 0)
		return -ENOSPC;	/* zram then stores the page uncompressed */
	req->dst_len = XENO_HDR + (size_t)ret;
	return 0;
}

static int xeno_decompress(struct zcomp_params *params, struct zcomp_ctx *ctx,
			   struct zcomp_req *req)
{
	struct xeno_ctx *xc = ctx->context;
	size_t clen, pad;
	u32 n;

	if (req->src_len < XENO_HDR || req->src_len > PAGE_SIZE + 16)
		return -EINVAL;
	memcpy(&n, req->src, XENO_HDR);
	if (n > req->dst_len || n > PAGE_SIZE)
		return -EINVAL;
	clen = req->src_len - XENO_HDR;
	if (clen > PAGE_SIZE + 8)
		return -EINVAL;
	pad = ((size_t)n + 7) & ~(size_t)7;
	memcpy(xc->pad, req->src + XENO_HDR, clen);
	memset(xc->pad + clen, 0, 8);
	if (xt_decomp(xc->pad, clen, pad, xc->out) != 0)
		return -EINVAL;
	memcpy(req->dst, xc->out, n);
	req->dst_len = n;
	return 0;
}

const struct zcomp_ops backend_xeno = {
	.compress	= xeno_compress,
	.decompress	= xeno_decompress,
	.create_ctx	= xeno_create,
	.destroy_ctx	= xeno_destroy,
	.setup_params	= xeno_setup_params,
	.release_params	= xeno_release_params,
	.name		= "xeno",
};

// SPDX-License-Identifier: MIT
#ifndef XENO_MOCK_ZCOMP_H
#define XENO_MOCK_ZCOMP_H
#include <stddef.h>
#include <linux/types.h>

struct zcomp_params {
	int level;
};

struct zcomp_ctx {
	void *context;
};

struct zcomp_req {
	const u8 *src;
	u8 *dst;
	size_t src_len;
	size_t dst_len;
};

struct zcomp_ops {
	int (*compress)(struct zcomp_params *params, struct zcomp_ctx *ctx,
			struct zcomp_req *req);
	int (*decompress)(struct zcomp_params *params, struct zcomp_ctx *ctx,
			  struct zcomp_req *req);
	int (*create_ctx)(struct zcomp_params *params, struct zcomp_ctx *ctx);
	void (*destroy_ctx)(struct zcomp_ctx *ctx);
	int (*setup_params)(struct zcomp_params *params);
	void (*release_params)(struct zcomp_params *params);
	const char *name;
};
#endif

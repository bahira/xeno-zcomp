// SPDX-License-Identifier: MIT
#ifndef XENO_MOCK_LINUX_SLAB_H
#define XENO_MOCK_LINUX_SLAB_H
#include <stddef.h>
#define GFP_KERNEL 0u
void *mock_kzalloc(size_t sz, unsigned int gfp);
void *mock_kmalloc(size_t sz, unsigned int gfp);
void  mock_kfree(const void *p);
#define kzalloc(sz, gfp) mock_kzalloc((sz), (gfp))
#define kmalloc(sz, gfp) mock_kmalloc((sz), (gfp))
#define kfree(p)         mock_kfree(p)
#endif

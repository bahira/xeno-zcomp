// SPDX-License-Identifier: MIT
// xeno_zcomp_kernel.c - XENO tANS-11 codec as a crypto scomp backend for zram.
//
// The engine lives in xt_tans.h (shared with the userspace round-trip test
// xt_tans_test.c) and is the GPR-only 8-lane tANS-11 from xp_zcomp.c: no libc,
// no floating point, no FPU/XMM/YMM state. This file is only the kernel glue:
// a crypto scomp algorithm named "xeno" that zram can select:
//
//   modprobe xeno_zcomp
//   echo xeno > /sys/block/zram0/comp_algorithm
//
// Build (against the running kernel's headers):
//   make module
//
// Status: compiles against mainline headers; NOT load-tested here because the
// running WSL kernel ships an incomplete headers tree (include/ only).

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/errno.h>
#include <crypto/internal/scompress.h>

#define XT_ALLOC(sz) kmalloc((sz), GFP_KERNEL)
#define XT_FREE(p)   kfree(p)
#include "xt_tans.h"

static int xeno_compress(struct crypto_scomp *tfm, const u8 *src,
                         unsigned int slen, u8 *dst, unsigned int *dlen,
                         void *ctx)
{
    size_t pad = ((size_t)slen + 7) & ~(size_t)7;
    u32 n32 = slen;
    u8 *tmp = NULL, *sc = NULL;
    int ret;

    if (*dlen < 4)
        return -ENOSPC;
    memcpy(dst, &n32, 4);
    tmp = kmalloc(pad ? pad : 8, GFP_KERNEL);
    sc = kmalloc(pad + pad / 4 + 64, GFP_KERNEL);
    if (!tmp || !sc) {
        kfree(tmp);
        kfree(sc);
        return -ENOMEM;
    }
    if (slen)
        memcpy(tmp, src, slen);
    if (pad > slen)
        memset(tmp + slen, 0, pad - slen);
    ret = xt_comp(tmp, pad, dst + 4, *dlen - 4, sc);
    kfree(tmp);
    kfree(sc);
    if (ret < 0)
        return ret;
    *dlen = 4 + (unsigned int)ret;
    return 0;
}

static int xeno_decompress(struct crypto_scomp *tfm, const u8 *src,
                           unsigned int slen, u8 *dst, unsigned int *dlen,
                           void *ctx)
{
    u32 n;
    size_t pad, clen;
    u8 *tmp;
    int ret;

    if (slen < 4)
        return -EINVAL;
    memcpy(&n, src, 4);
    if (n > *dlen)
        return -EINVAL;
    pad = ((size_t)n + 7) & ~(size_t)7;
    clen = (size_t)(slen - 4);

    // The tANS tail reads 8-byte words: give it 8 zero bytes of slack.
    tmp = kmalloc((size_t)slen + 8, GFP_KERNEL);
    if (!tmp)
        return -ENOMEM;
    if (clen)
        memcpy(tmp, src + 4, clen);
    memset(tmp + clen, 0, 8);

    if (pad == n) {
        ret = xt_decomp(tmp, clen, pad, dst);
    } else {
        u8 *o2 = kmalloc(pad, GFP_KERNEL);
        if (!o2) {
            kfree(tmp);
            return -ENOMEM;
        }
        ret = xt_decomp(tmp, clen, pad, o2);
        if (ret == 0)
            memcpy(dst, o2, n);
        kfree(o2);
    }
    kfree(tmp);
    if (ret < 0)
        return ret;
    *dlen = n;
    return 0;
}

static struct scomp_alg xeno_scomp = {
    .compress = xeno_compress,
    .decompress = xeno_decompress,
    .base = {
        .cra_name = "xeno",
        .cra_driver_name = "xeno-scomp",
        .cra_module = THIS_MODULE,
    },
};

static int __init xeno_zcomp_init(void)
{
    return crypto_register_scomp(&xeno_scomp);
}

static void __exit xeno_zcomp_exit(void)
{
    crypto_unregister_scomp(&xeno_scomp);
}

module_init(xeno_zcomp_init);
module_exit(xeno_zcomp_exit);

MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("XENO tANS-11 GPR-only scomp backend for zram");
MODULE_AUTHOR("Romain Abdel-Aal");

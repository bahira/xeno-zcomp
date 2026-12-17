// SPDX-License-Identifier: MIT
// xt_tans.h - XENO tANS-11 codec, shared by the zcomp kernel module and its
// userspace round-trip test. No libc, no FPU state.
//
// The includer provides:
//   - u8, u16, u32, u64 integer types
//   - memcpy, memset
//   - XT_ALLOC(size) and XT_FREE(ptr)
//
// Kernel:   #define XT_ALLOC(sz) kmalloc((sz), GFP_KERNEL)
//           #define XT_FREE(p) kfree(p)
// Userspace: #define XT_ALLOC(sz) malloc(sz)
//            #define XT_FREE(p) free(p)
#ifndef XT_TANS_H
#define XT_TANS_H

#ifndef XT_ALLOC
#error "define XT_ALLOC/XT_FREE before including xt_tans.h"
#endif

#define XT_LOG 11
#define XT_L   (1u << XT_LOG)
#define XT_SP  ((XT_L >> 1) + (XT_L >> 3) + 3)

static inline u32 xt_bitlen32(u32 v) { return 32 - __builtin_clz(v); }

static inline u64 xt_bzhi(u64 w, u32 n)
{
    return n >= 64 ? w : (w & ((1ULL << n) - 1));
}

static void xt_norm(const u32 cnt[256], u16 norm[256])
{
    u64 tot = 0;
    int s, rem = (int)XT_L;

    for (s = 0; s < 256; s++)
        tot += cnt[s];
    if (!tot) {
        memset(norm, 0, 256 * sizeof(u16));
        norm[0] = XT_L;
        return;
    }
    for (s = 0; s < 256; s++) {
        u32 f;
        if (!cnt[s]) {
            norm[s] = 0;
            continue;
        }
        f = (u32)((cnt[s] * (u64)XT_L) / tot);
        if (!f)
            f = 1;
        norm[s] = (u16)f;
        rem -= (int)f;
    }
    while (rem > 0) {
        int b = -1;
        for (s = 0; s < 256; s++)
            if (cnt[s] && (b < 0 || cnt[s] * (u64)norm[b] > cnt[b] * (u64)norm[s]))
                b = s;
        norm[b]++;
        rem--;
    }
    while (rem < 0) {
        int b = -1;
        for (s = 0; s < 256; s++)
            if (norm[s] > 1 && (b < 0 || norm[s] > norm[b]))
                b = s;
        norm[b]--;
        rem++;
    }
}

// N must be a multiple of 8 (the 8-lane tail is not coded).
// Returns the compressed size, or a negative errno-ish code.
static int xt_comp(const u8 *in, size_t N, u8 *out, size_t cap, u8 *sc)
{
    u8 *tabs = 0;
    u32 *cnt;
    u16 *norm;
    u8 *ts = 0;
    u16 *et = 0;
    struct xt_enc {
        u32 ss[256], nsub[256];
        int dNb[256], dFS[256];
    } *e = 0;
    size_t hp, ln, ts_o = 0, need;
    u32 tot = 0;
    u32 p = 0;
    int s, l, ret = -28; // -ENOSPC

    // cnt/norm on the heap: keeping them on the stack gave a 1688-byte frame.
    tabs = XT_ALLOC(256 * (sizeof(u32) + sizeof(u16)));
    if (!tabs)
        return -12;
    cnt = (u32 *)tabs;
    norm = (u16 *)(tabs + 256 * sizeof(u32));
    memset(cnt, 0, 256 * sizeof(u32));

    for (size_t i = 0; i < N; i++)
        cnt[in[i]]++;
    xt_norm(cnt, norm);

    {
        u16 ns = 0;
        for (s = 0; s < 256; s++)
            if (norm[s])
                ns++;
        if (ns == 1) {
            if (cap < 2) {
                goto out;
            }
            out[0] = 0xFF;
            out[1] = in[0];
            ret = 2;
            goto out;
        }
        out[0] = 0x01;
        out[1] = (u8)(ns - 1);
    }

    ts = XT_ALLOC(XT_L);
    et = XT_ALLOC(XT_L * sizeof(u16));
    e = XT_ALLOC(sizeof *e);
    if (!ts || !et || !e) {
        ret = -12; // -ENOMEM
        goto out;
    }
    memset(e, 0, sizeof *e);

    for (s = 0; s < 256; s++)
        for (u16 k = 0; k < norm[s]; k++) {
            ts[p] = (u8)s;
            p = (p + XT_SP) & (XT_L - 1);
        }
    for (s = 0; s < 256; s++) {
        e->ss[s] = tot;
        tot += norm[s];
        e->nsub[s] = norm[s];
    }
    for (u32 i = 0; i < XT_L; i++) {
        u8 sym = ts[i];
        et[e->ss[sym] + (e->nsub[sym]++ - norm[sym])] = (u16)(XT_L + i);
    }
    for (s = 0; s < 256; s++) {
        u32 f = norm[s];
        int m;
        if (!f)
            continue;
        m = XT_LOG - (xt_bitlen32(f) - 1);
        e->dNb[s] = (m << 16) - (int)(f << m);
        e->dFS[s] = (int)e->ss[s] - (int)f;
    }

    hp = 2;
    for (s = 0; s < 256; s++)
        if (norm[s]) {
            out[hp++] = (u8)s;
            out[hp++] = (u8)(norm[s] & 0xFF);
            out[hp++] = (u8)(norm[s] >> 8);
        }

    ln = N / 8;
    need = hp + 16 + 48 + ((ln * 8 * 11 + 7) / 8) + 16;
    if (need > cap) {
        ret = -28;
        goto out;
    }

    {
        u8 *hdrb = out + hp, *lenb = out + hp + 16, *so = out + hp + 48;

        for (l = 0; l < 8; l++) {
            u32 st = XT_L, rp = 0;
            u64 bb = 0;
            int bc = 0;

            for (int step = (int)ln - 1; step >= 0; step--) {
                u8 sym = in[(size_t)step * 8 + l];
                u32 nb = (u32)(((int)st + e->dNb[sym]) >> 16);

                bb = (bb << nb) | (st & ((1u << nb) - 1u));
                bc += (int)nb;
                while (bc >= 8) {
                    bc -= 8;
                    sc[rp++] = (u8)((bb >> bc) & 0xFF);
                    bb &= (1ULL << bc) - 1ULL;
                }
                st = et[e->dFS[sym] + (int)(st >> nb)];
            }
            {
                u32 ibp = 0, sl = 0, lv;
                u16 hv;

                if (bc > 0) {
                    so[ts_o + sl++] = (u8)((bb << (8 - bc)) & 0xFF);
                    ibp = (u32)(8 - bc);
                }
                for (int k = (int)rp - 1; k >= 0; k--)
                    so[ts_o + sl++] = sc[k];
                hv = (u16)(((st - XT_L) & 0x7FF) | ((ibp & 7u) << 11));
                lv = sl;
                memcpy(hdrb + 2 * l, &hv, 2);
                memcpy(lenb + 4 * l, &lv, 4);
                ts_o += sl;
            }
        }
        memset(so + ts_o, 0, 16);
    }
    ret = (int)(hp + 48 + ts_o);

out:
    XT_FREE(ts);
    XT_FREE(et);
    XT_FREE(e);
    XT_FREE(tabs);
    return ret;
}

// The input must have at least 8 readable zero bytes after the stream
// (the tail reads 8-byte words per lane).
static int xt_decomp(const u8 *in, size_t N, u8 *out)
{
    u16 norm[256] = {0};
    u16 ns;
    size_t pos = 2;
    u8 *ts = 0;
    u32 *tbl = 0, *nsub = 0;
    u32 p = 0;
    const u8 *hdrb, *lenb, *cur, *ptrs[8];
    u32 st[8], bp[8];
    size_t ln, step = 0;
    int s, l, ret = -22; // -EINVAL

    if (in[0] == 0xFF) {
        memset(out, in[1], N);
        return 0;
    }
    ns = (u16)in[1] + 1;
    for (u16 k = 0; k < ns; k++) {
        u8 sym = in[pos++];
        norm[sym] = (u16)in[pos] | ((u16)in[pos + 1] << 8);
        pos += 2;
    }

    ts = XT_ALLOC(XT_L);
    tbl = XT_ALLOC(XT_L * sizeof(u32));
    nsub = XT_ALLOC(256 * sizeof(u32));
    if (!ts || !tbl || !nsub) {
        ret = -12;
        goto out;
    }

    for (s = 0; s < 256; s++)
        for (u16 k = 0; k < norm[s]; k++) {
            ts[p] = (u8)s;
            p = (p + XT_SP) & (XT_L - 1);
        }
    for (s = 0; s < 256; s++)
        nsub[s] = norm[s];
    for (u32 i = 0; i < XT_L; i++) {
        u8 sym = ts[i];
        u32 sub = nsub[sym]++;
        u32 nb = XT_LOG - (xt_bitlen32(sub) - 1);

        tbl[i] = (((sub << nb) - XT_L) << 20) | (nb << 16) | sym;
    }

    hdrb = in + pos;
    lenb = in + pos + 16;
    cur = in + pos + 48;
    for (l = 0; l < 8; l++) {
        u16 hv;
        u32 lv;

        memcpy(&hv, hdrb + 2 * l, 2);
        memcpy(&lv, lenb + 4 * l, 4);
        ptrs[l] = cur;
        cur += lv;
        st[l] = hv & 0x7FF;
        bp[l] = (hv >> 11) & 7;
    }

    ln = N / 8;
    while (step + 5 <= ln) {
        u64 w0, w1, w2, w3, w4, w5, w6, w7;

        memcpy(&w0, ptrs[0], 8); memcpy(&w1, ptrs[1], 8);
        memcpy(&w2, ptrs[2], 8); memcpy(&w3, ptrs[3], 8);
        memcpy(&w4, ptrs[4], 8); memcpy(&w5, ptrs[5], 8);
        memcpy(&w6, ptrs[6], 8); memcpy(&w7, ptrs[7], 8);
        for (int k = 0; k < 5; k++) {
            u32 e0 = tbl[st[0]], e1 = tbl[st[1]], e2 = tbl[st[2]], e3 = tbl[st[3]];
            u32 e4 = tbl[st[4]], e5 = tbl[st[5]], e6 = tbl[st[6]], e7 = tbl[st[7]];
            u64 pk = (u64)(u8)e0 | ((u64)(u8)e1 << 8) | ((u64)(u8)e2 << 16) | ((u64)(u8)e3 << 24) |
                     ((u64)(u8)e4 << 32) | ((u64)(u8)e5 << 40) | ((u64)(u8)e6 << 48) | ((u64)(u8)e7 << 56);
            u32 n0 = (e0 >> 16) & 0xF, n1 = (e1 >> 16) & 0xF, n2 = (e2 >> 16) & 0xF, n3 = (e3 >> 16) & 0xF;
            u32 n4 = (e4 >> 16) & 0xF, n5 = (e5 >> 16) & 0xF, n6 = (e6 >> 16) & 0xF, n7 = (e7 >> 16) & 0xF;

            memcpy(out + (step + k) * 8, &pk, 8);
            st[0] = (e0 >> 20) + (u32)xt_bzhi(w0 >> bp[0], n0); bp[0] += n0;
            st[1] = (e1 >> 20) + (u32)xt_bzhi(w1 >> bp[1], n1); bp[1] += n1;
            st[2] = (e2 >> 20) + (u32)xt_bzhi(w2 >> bp[2], n2); bp[2] += n2;
            st[3] = (e3 >> 20) + (u32)xt_bzhi(w3 >> bp[3], n3); bp[3] += n3;
            st[4] = (e4 >> 20) + (u32)xt_bzhi(w4 >> bp[4], n4); bp[4] += n4;
            st[5] = (e5 >> 20) + (u32)xt_bzhi(w5 >> bp[5], n5); bp[5] += n5;
            st[6] = (e6 >> 20) + (u32)xt_bzhi(w6 >> bp[6], n6); bp[6] += n6;
            st[7] = (e7 >> 20) + (u32)xt_bzhi(w7 >> bp[7], n7); bp[7] += n7;
        }
        for (l = 0; l < 8; l++) {
            ptrs[l] += (bp[l] >> 3);
            bp[l] &= 7;
        }
        step += 5;
    }
    if (step < ln) {
        u64 ws[8];

        for (l = 0; l < 8; l++)
            memcpy(&ws[l], ptrs[l], 8);
        while (step < ln) {
            u64 pk = 0;

            for (l = 0; l < 8; l++) {
                u32 e = tbl[st[l]];
                u32 nb = (e >> 16) & 0xF;

                pk |= ((u64)(u8)e) << (l * 8);
                st[l] = (e >> 20) + (u32)xt_bzhi(ws[l] >> bp[l], nb);
                bp[l] += nb;
            }
            memcpy(out + step * 8, &pk, 8);
            step++;
        }
    }
    ret = 0;

out:
    XT_FREE(ts);
    XT_FREE(tbl);
    XT_FREE(nsub);
    return ret;
}

#endif // XT_TANS_H

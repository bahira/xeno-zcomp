// SPDX-License-Identifier: MIT
// xt_tans.h - XENO tANS-11 codec, shared by the zcomp kernel module and its
// userspace round-trip test. No libc, no FPU state.
//
// The includer provides:
//   - u8, u16, u32, u64 integer types
//   - memcpy, memset
//   - Either #define XT_NO_ALLOC (for xt_comp_ws / xt_decomp_ws only, 0 allocs)
//     or XT_ALLOC(size) and XT_FREE(ptr) (also enables xt_comp / xt_decomp).
//
// Kernel (zram): #define XT_NO_ALLOC (preallocate struct xt_ws in create_ctx)
// Kernel (scomp): #define XT_ALLOC(sz) kmalloc((sz), GFP_KERNEL)
//                 #define XT_FREE(p) kfree(p)
// Userspace: #define XT_ALLOC(sz) malloc(sz)
//            #define XT_FREE(p) free(p)
#ifndef XT_TANS_H
#define XT_TANS_H

#if !defined(XT_NO_ALLOC) && (!defined(XT_ALLOC) || !defined(XT_FREE))
#error "define XT_NO_ALLOC or XT_ALLOC/XT_FREE before including xt_tans.h"
#endif

#define XT_LOG 11
#define XT_L   (1u << XT_LOG)
#define XT_SP  ((XT_L >> 1) + (XT_L >> 3) + 3)

struct xt_enc_tbl {
    u32 ss[256], nsub[256];
    int dNb[256], dFS[256];
};

/* Reusable preallocated workspace: 11776 B, zero per-page allocations. */
struct xt_ws {
    u8 ts[XT_L];
    union {
        struct {
            u32 cnt[256];
            u16 norm[256];
            u16 et[XT_L];
            struct xt_enc_tbl enc;
        } c;
        struct {
            u32 tbl[XT_L];
            u32 nsub[256];
        } d;
    } u;
};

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
// Caller provides preallocated struct xt_ws (zero heap/kmalloc calls).
// Returns the compressed size, or a negative errno-ish code.
static int xt_comp_ws(const u8 *in, size_t N, u8 *out, size_t cap, u8 *sc, struct xt_ws *ws)
{
    u32 *cnt;
    u16 *norm;
    u8 *ts;
    u16 *et;
    struct xt_enc_tbl *e;
    size_t hp, ln, ts_o = 0, need, out_limit;
    u32 tot = 0;
    u32 p = 0;
    u16 ns = 0;
    int s, l;

    if (!in || !out || !ws || (N % 8) != 0 || (N > 0 && !sc))
        return -22; // -EINVAL
    if (cap < 2)
        return -28; // -ENOSPC
    if (N == 0) {
        out[0] = 0xFF;
        out[1] = 0;
        return 2;
    }

    cnt = ws->u.c.cnt;
    norm = ws->u.c.norm;
    memset(cnt, 0, sizeof(ws->u.c.cnt));

    for (size_t i = 0; i < N; i++)
        cnt[in[i]]++;
    xt_norm(cnt, norm);

    for (s = 0; s < 256; s++)
        if (norm[s])
            ns++;
    if (ns == 1) {
        out[0] = 0xFF;
        out[1] = in[0];
        return 2;
    }

    hp = 2 + (size_t)ns * 3;
    ln = N / 8;
    // Upper bound per lane is ceil(ln * 11 / 8) <= ln * 11 / 8 + 1 bytes
    // (8 lanes => ln * 11 + 8), plus 48-byte lane headers/lengths and 16-byte slack.
    if (hp > (size_t)-1 - (16 + 48 + 16) ||
        ln > ((size_t)-1 - (hp + 16 + 48 + 16)) / 11) {
        return -28;
    }
    need = hp + 16 + 48 + (ln * 11) + 16;
    if (need > cap)
        return -28;

    ts = ws->ts;
    et = ws->u.c.et;
    e = &ws->u.c.enc;
    memset(e, 0, sizeof(*e));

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

    out[0] = 0x01;
    out[1] = (u8)(ns - 1);
    hp = 2;
    for (s = 0; s < 256; s++)
        if (norm[s]) {
            out[hp++] = (u8)s;
            out[hp++] = (u8)(norm[s] & 0xFF);
            out[hp++] = (u8)(norm[s] >> 8);
        }

    out_limit = cap - hp - 48 - 16;
    {
        u8 *hdrb = out + hp, *lenb = out + hp + 16, *so = out + hp + 48;

        for (l = 0; l < 8; l++) {
            u32 st = XT_L, rp = 0;
            u64 bb = 0;
            int bc = 0;

            for (size_t step = ln; step-- > 0;) {
                u8 sym = in[step * 8 + (size_t)l];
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
                size_t lane_bytes = (size_t)rp + (bc > 0 ? 1u : 0u);

                if (lane_bytes > out_limit - ts_o)
                    return -28;
                if (bc > 0) {
                    so[ts_o + sl++] = (u8)((bb << (8 - bc)) & 0xFF);
                    ibp = (u32)(8 - bc);
                }
                for (u32 k = rp; k-- > 0;)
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
    if (hp + 48 + ts_o > 0x7FFFFFFFu)
        return -28;
    return (int)(hp + 48 + ts_o);
}

#ifndef XT_NO_ALLOC
static int xt_comp(const u8 *in, size_t N, u8 *out, size_t cap, u8 *sc)
{
    struct xt_ws *ws;
    int ret;

    if (!in || !out || (N % 8) != 0 || (N > 0 && !sc))
        return -22;
    if (cap < 2)
        return -28;
    if (N == 0) {
        out[0] = 0xFF;
        out[1] = 0;
        return 2;
    }
    ws = XT_ALLOC(sizeof *ws);
    if (!ws)
        return -12;
    ret = xt_comp_ws(in, N, out, cap, sc, ws);
    XT_FREE(ws);
    return ret;
}
#endif

static inline u64 xt_load8_bounded(const u8 *p, const u8 *end)
{
    size_t avail = (p < end) ? (size_t)(end - p) : 0;
    u64 w = 0;

    if (avail >= 8) {
        memcpy(&w, p, 8);
        return w;
    }
    if (avail > 0)
        memcpy(&w, p, avail);
    return w;
}

// Bounds-checked tANS-11 decoder. in_len is the byte length of the compressed
// stream (excluding any caller-provided trailing slack).
// Caller provides preallocated struct xt_ws (zero heap/kmalloc calls).
// Returns 0 or negative errno.
static int xt_decomp_ws(const u8 *in, size_t in_len, size_t N, u8 *out, struct xt_ws *ws)
{
    u16 norm[256] = {0};
    u8 seen[256] = {0};
    u16 ns;
    u32 norm_sum = 0;
    size_t pos = 2, rem, used = 0;
    u8 *ts;
    u32 *tbl, *nsub;
    u32 p = 0;
    const u8 *hdrb, *lenb, *cur, *ptrs[8], *ends[8];
    u32 st[8], bp[8];
    size_t ln, step = 0;
    int s, l;

    if (!in || !out || !ws || (N % 8) != 0 || in_len < 2)
        return -22;
    if (in[0] == 0xFF) {
        if (N > 0)
            memset(out, in[1], N);
        return 0;
    }
    if (in[0] != 0x01)
        return -22;
    if (N == 0)
        return 0;

    ns = (u16)in[1] + 1;
    if ((size_t)ns * 3 > in_len - pos)
        return -22;
    for (u16 k = 0; k < ns; k++) {
        u8 sym = in[pos++];
        u16 f = (u16)in[pos] | ((u16)in[pos + 1] << 8);
        pos += 2;
        if (seen[sym] || f == 0 || f > XT_L)
            return -22;
        seen[sym] = 1;
        norm[sym] = f;
        norm_sum += f;
    }
    if (norm_sum != XT_L)
        return -22;
    if (in_len - pos < 48)
        return -22;

    hdrb = in + pos;
    lenb = in + pos + 16;
    cur = in + pos + 48;
    rem = in_len - (pos + 48);
    for (l = 0; l < 8; l++) {
        u16 hv;
        u32 lv;

        memcpy(&hv, hdrb + 2 * l, 2);
        memcpy(&lv, lenb + 4 * l, 4);
        if ((size_t)lv > rem - used)
            return -22;
        ptrs[l] = cur + used;
        used += (size_t)lv;
        ends[l] = cur + used;
        st[l] = hv & 0x7FF;
        bp[l] = (hv >> 11) & 7;
    }

    ts = ws->ts;
    tbl = ws->u.d.tbl;
    nsub = ws->u.d.nsub;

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

    ln = N / 8;
    while (step + 5 <= ln) {
        u64 w0 = xt_load8_bounded(ptrs[0], ends[0]);
        u64 w1 = xt_load8_bounded(ptrs[1], ends[1]);
        u64 w2 = xt_load8_bounded(ptrs[2], ends[2]);
        u64 w3 = xt_load8_bounded(ptrs[3], ends[3]);
        u64 w4 = xt_load8_bounded(ptrs[4], ends[4]);
        u64 w5 = xt_load8_bounded(ptrs[5], ends[5]);
        u64 w6 = xt_load8_bounded(ptrs[6], ends[6]);
        u64 w7 = xt_load8_bounded(ptrs[7], ends[7]);

        for (int k = 0; k < 5; k++) {
            u32 e0 = tbl[st[0]], e1 = tbl[st[1]], e2 = tbl[st[2]], e3 = tbl[st[3]];
            u32 e4 = tbl[st[4]], e5 = tbl[st[5]], e6 = tbl[st[6]], e7 = tbl[st[7]];
            u64 pk = (u64)(u8)e0 | ((u64)(u8)e1 << 8) | ((u64)(u8)e2 << 16) | ((u64)(u8)e3 << 24) |
                     ((u64)(u8)e4 << 32) | ((u64)(u8)e5 << 40) | ((u64)(u8)e6 << 48) | ((u64)(u8)e7 << 56);
            u32 n0 = (e0 >> 16) & 0xF, n1 = (e1 >> 16) & 0xF, n2 = (e2 >> 16) & 0xF, n3 = (e3 >> 16) & 0xF;
            u32 n4 = (e4 >> 16) & 0xF, n5 = (e5 >> 16) & 0xF, n6 = (e6 >> 16) & 0xF, n7 = (e7 >> 16) & 0xF;

            memcpy(out + (step + (size_t)k) * 8, &pk, 8);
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
            u32 adv = bp[l] >> 3;
            if ((size_t)adv > (size_t)(ends[l] - ptrs[l]))
                return -22;
            ptrs[l] += adv;
            bp[l] &= 7;
        }
        step += 5;
    }
    if (step < ln) {
        u64 ws8[8];

        for (l = 0; l < 8; l++)
            ws8[l] = xt_load8_bounded(ptrs[l], ends[l]);
        while (step < ln) {
            u64 pk = 0;

            for (l = 0; l < 8; l++) {
                u32 e = tbl[st[l]];
                u32 nb = (e >> 16) & 0xF;

                pk |= ((u64)(u8)e) << (l * 8);
                st[l] = (e >> 20) + (u32)xt_bzhi(ws8[l] >> bp[l], nb);
                bp[l] += nb;
            }
            memcpy(out + step * 8, &pk, 8);
            step++;
        }
        for (l = 0; l < 8; l++) {
            u32 adv = bp[l] >> 3;
            if ((size_t)adv > (size_t)(ends[l] - ptrs[l]))
                return -22;
            ptrs[l] += adv;
            bp[l] &= 7;
        }
    }
    for (l = 0; l < 8; l++) {
        if (ptrs[l] > ends[l] || (ptrs[l] == ends[l] && bp[l] > 0))
            return -22;
    }
    return 0;
}

#ifndef XT_NO_ALLOC
static int xt_decomp(const u8 *in, size_t in_len, size_t N, u8 *out)
{
    struct xt_ws *ws;
    int ret;

    if (!in || !out || (N % 8) != 0 || in_len < 2)
        return -22;
    if (in[0] == 0xFF) {
        if (N > 0)
            memset(out, in[1], N);
        return 0;
    }
    if (in[0] != 0x01)
        return -22;
    if (N == 0)
        return 0;
    ws = XT_ALLOC(sizeof *ws);
    if (!ws)
        return -12;
    ret = xt_decomp_ws(in, in_len, N, out, ws);
    XT_FREE(ws);
    return ret;
}
#endif

#endif // XT_TANS_H

// xp_zcomp.c - user-space tANS-11 codec core for the zcomp backend.
//
// What is verifiable on this machine is the codec: round-trip, ratio, speed.
// The kernel module (zcomp_ops, no libc, no malloc) is NOT built here: this
// machine has no kernel build tree or headers for modules, so nothing in this
// file pretends to be the kernel glue.
//
// The tANS-11 engine is the one from XENO-2765 usecases/part3/xeno_common.h
// (11-bit zero-gap table, 8 lanes, _bzhi_u64, no FPU/XMM/YMM state).

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <immintrin.h>

static inline double zc_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static inline int xeno_bitlen32(uint32_t v) { return 32 - __builtin_clz(v); }

#define XENO_TLOG 11
#define XENO_L11 (1u << XENO_TLOG)
#define XENO_SP11 ((XENO_L11 >> 1) + (XENO_L11 >> 3) + 3)

static inline void xeno_norm11(const uint32_t cnt[256], uint16_t norm[256]) {
    uint64_t tot=0; for(int s=0;s<256;s++) tot+=cnt[s];
    if(!tot){ memset(norm,0,512); norm[0]=XENO_L11; return; }
    int rem=XENO_L11;
    for(int s=0;s<256;s++){ if(!cnt[s]) norm[s]=0; else { uint32_t f=(uint32_t)((cnt[s]*(uint64_t)XENO_L11)/tot); if(!f)f=1; norm[s]=(uint16_t)f; rem-=(int)f; } }
    while(rem>0){ int b=-1; for(int s=0;s<256;s++) if(cnt[s]&&(b<0||cnt[s]*(uint64_t)norm[b]>cnt[b]*(uint64_t)norm[s]))b=s; norm[b]++; rem--; }
    while(rem<0){ int b=-1; for(int s=0;s<256;s++) if(norm[s]>1&&(b<0||norm[s]>norm[b]))b=s; norm[b]--; rem++; }
}

// N must be a multiple of 8 (the 8-lane tail is not coded).
static inline size_t xeno_tans11_comp(const uint8_t *in, size_t N, uint8_t *out, uint8_t *sc) {
    uint32_t cnt[256]={0}; for(size_t i=0;i<N;i++) cnt[in[i]]++;
    uint16_t norm[256]; xeno_norm11(cnt, norm);
    uint16_t ns=0; for(int s=0;s<256;s++) if(norm[s]) ns++;
    if(ns==1){ out[0]=0xFF; out[1]=in[0]; return 2; }
    uint8_t ts[XENO_L11]; uint32_t p=0;
    for(int s=0;s<256;s++) for(uint16_t k=0;k<norm[s];k++){ ts[p]=(uint8_t)s; p=(p+XENO_SP11)&(XENO_L11-1); }
    uint32_t tot=0, ss[256], nsub[256]; for(int s=0;s<256;s++){ ss[s]=tot; tot+=norm[s]; nsub[s]=norm[s]; }
    uint16_t et[XENO_L11]; for(uint32_t i=0;i<XENO_L11;i++){ uint8_t s=ts[i]; et[ss[s]+(nsub[s]++-norm[s])]=(uint16_t)(XENO_L11+i); }
    int32_t dNb[256]={0}, dFS[256]={0};
    for(int s=0;s<256;s++){ uint32_t f=norm[s]; if(!f)continue; int m=XENO_TLOG-(xeno_bitlen32(f)-1); dNb[s]=(m<<16)-(int)(f<<m); dFS[s]=(int)ss[s]-(int)f; }
    out[0]=0x01; out[1]=(uint8_t)(ns-1); size_t hp=2;
    for(int s=0;s<256;s++) if(norm[s]){ out[hp++]=(uint8_t)s; out[hp++]=(uint8_t)(norm[s]&0xFF); out[hp++]=(uint8_t)(norm[s]>>8); }
    uint8_t *hdrb=out+hp, *lenb=out+hp+16; uint8_t *so=out+hp+48;
    size_t ln=N/8, ts_o=0;
    for(int l=0;l<8;l++){
        uint32_t st=XENO_L11; uint64_t bb=0; int bc=0; uint32_t rp=0;
        for(int64_t step=(int64_t)ln-1;step>=0;step--){
            uint8_t s=in[(size_t)step*8+l]; uint32_t nb=(uint32_t)((int32_t)st+dNb[s])>>16;
            bb=(bb<<nb)|(st&((1u<<nb)-1u)); bc+=(int)nb;
            while(bc>=8){ bc-=8; sc[rp++]=(uint8_t)((bb>>bc)&0xFF); bb&=(1ULL<<bc)-1ULL; }
            st=et[dFS[s]+(int32_t)(st>>nb)];
        }
        uint32_t ibp=0, sl=0; if(bc>0){ so[ts_o+sl++]=(uint8_t)((bb<<(8-bc))&0xFF); ibp=(uint32_t)(8-bc); }
        for(int32_t k=(int32_t)rp-1;k>=0;k--) so[ts_o+sl++]=sc[k];
        uint16_t hv=(uint16_t)(((st-XENO_L11)&0x7FF)|((ibp&7u)<<11)); uint32_t lv=(uint32_t)sl;
        memcpy(hdrb+2*l,&hv,2); memcpy(lenb+4*l,&lv,4); ts_o+=sl;
    }
    memset(so+ts_o, 0, 16);
    return hp+48+ts_o;
}

static inline void xeno_tans11_decomp(const uint8_t *in, size_t N, uint8_t *out) {
    if(in[0]==0xFF){ memset(out, in[1], N); return; }
    uint16_t norm[256]={0}, ns=(uint16_t)in[1]+1; size_t pos=2;
    for(uint16_t k=0;k<ns;k++){ uint8_t s=in[pos++]; norm[s]=(uint16_t)in[pos]|((uint16_t)in[pos+1]<<8); pos+=2; }
    uint8_t ts[XENO_L11]; uint32_t p=0;
    for(int s=0;s<256;s++) for(uint16_t k=0;k<norm[s];k++){ ts[p]=(uint8_t)s; p=(p+XENO_SP11)&(XENO_L11-1); }
    uint32_t nsub[256], tbl[XENO_L11]; for(int s=0;s<256;s++) nsub[s]=norm[s];
    for(uint32_t i=0;i<XENO_L11;i++){ uint8_t s=ts[i]; uint32_t sub=nsub[s]++; uint32_t nb=XENO_TLOG-(xeno_bitlen32(sub)-1); tbl[i]=(((sub<<nb)-XENO_L11)<<20)|(nb<<16)|s; }
    const uint8_t *hdrb=in+pos, *lenb=in+pos+16;
    const uint8_t *cur=in+pos+48, *ptrs[8]; uint32_t st[8], bp[8];
    for(int l=0;l<8;l++){ uint16_t hv; uint32_t lv; memcpy(&hv,hdrb+2*l,2); memcpy(&lv,lenb+4*l,4); ptrs[l]=cur; cur+=lv; st[l]=hv&0x7FF; bp[l]=(hv>>11)&7; }
    size_t ln=N/8, step=0;
    while(step+5<=ln){
        uint64_t w0,w1,w2,w3,w4,w5,w6,w7;
        memcpy(&w0,ptrs[0],8); memcpy(&w1,ptrs[1],8); memcpy(&w2,ptrs[2],8); memcpy(&w3,ptrs[3],8);
        memcpy(&w4,ptrs[4],8); memcpy(&w5,ptrs[5],8); memcpy(&w6,ptrs[6],8); memcpy(&w7,ptrs[7],8);
        for(int k=0;k<5;k++){
            uint32_t e0=tbl[st[0]],e1=tbl[st[1]],e2=tbl[st[2]],e3=tbl[st[3]],e4=tbl[st[4]],e5=tbl[st[5]],e6=tbl[st[6]],e7=tbl[st[7]];
            *(uint64_t*)(out+(step+k)*8)=((uint64_t)(uint8_t)e0)|((uint64_t)(uint8_t)e1<<8)|((uint64_t)(uint8_t)e2<<16)|((uint64_t)(uint8_t)e3<<24)|
                ((uint64_t)(uint8_t)e4<<32)|((uint64_t)(uint8_t)e5<<40)|((uint64_t)(uint8_t)e6<<48)|((uint64_t)(uint8_t)e7<<56);
            uint32_t n0=(e0>>16)&0xF,n1=(e1>>16)&0xF,n2=(e2>>16)&0xF,n3=(e3>>16)&0xF,n4=(e4>>16)&0xF,n5=(e5>>16)&0xF,n6=(e6>>16)&0xF,n7=(e7>>16)&0xF;
            st[0]=(e0>>20)+(uint32_t)_bzhi_u64(w0>>bp[0],n0); bp[0]+=n0; st[1]=(e1>>20)+(uint32_t)_bzhi_u64(w1>>bp[1],n1); bp[1]+=n1;
            st[2]=(e2>>20)+(uint32_t)_bzhi_u64(w2>>bp[2],n2); bp[2]+=n2; st[3]=(e3>>20)+(uint32_t)_bzhi_u64(w3>>bp[3],n3); bp[3]+=n3;
            st[4]=(e4>>20)+(uint32_t)_bzhi_u64(w4>>bp[4],n4); bp[4]+=n4; st[5]=(e5>>20)+(uint32_t)_bzhi_u64(w5>>bp[5],n5); bp[5]+=n5;
            st[6]=(e6>>20)+(uint32_t)_bzhi_u64(w6>>bp[6],n6); bp[6]+=n6; st[7]=(e7>>20)+(uint32_t)_bzhi_u64(w7>>bp[7],n7); bp[7]+=n7;
        }
        for(int l=0;l<8;l++){ ptrs[l]+=(bp[l]>>3); bp[l]&=7; } step+=5;
    }
    if(step<ln){ uint64_t ws[8]; for(int l=0;l<8;l++) memcpy(&ws[l],ptrs[l],8);
        while(step<ln){ uint64_t pk=0; for(int l=0;l<8;l++){ uint32_t e=tbl[st[l]]; pk|=((uint64_t)(uint8_t)e)<<(l*8); uint32_t nb=(e>>16)&0xF; st[l]=(e>>20)+(uint32_t)_bzhi_u64(ws[l]>>bp[l],nb); bp[l]+=nb; } *(uint64_t*)(out+step*8)=pk; step++; }
    }
}

// --- zcomp page codec: 4-byte length + padded tANS-11 stream --------------

static size_t zc_pack(const uint8_t *in, size_t n, uint8_t *out, uint8_t *tmp, uint8_t *sc) {
    uint32_t n32 = (uint32_t)n;
    memcpy(out, &n32, 4);
    size_t pad = (n + 7) & ~(size_t)7;
    memcpy(tmp, in, n);
    if (pad > n) memset(tmp + n, 0, pad - n);
    return 4 + xeno_tans11_comp(tmp, pad, out + 4, sc);
}

static int zc_unpack(const uint8_t *in, size_t inlen, uint8_t *out, size_t cap, uint8_t *tmp) {
    (void)inlen;
    uint32_t n;
    memcpy(&n, in, 4);
    if (n > cap) return -1;
    size_t pad = (n + 7) & ~(size_t)7;
    xeno_tans11_decomp(in + 4, pad, tmp);
    memcpy(out, tmp, n);
    return 0;
}

// --- benchmark corpora ----------------------------------------------------

static uint64_t zrng = 0x123456789ABCDEFULL;
static uint32_t zrand(void) { zrng = zrng * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)(zrng >> 32); }

static void gen_corpus(int kind, uint8_t *buf, size_t n) {
    const char *txt = "the quick brown fox jumps over the lazy dog; xeno zcomp page corpus. ";
    size_t tl = strlen(txt);
    for (size_t i = 0; i < n; i++) {
        switch (kind) {
        case 0: buf[i] = 0; break;                                   // zero page
        case 1: buf[i] = (uint8_t)zrand(); break;                    // incompressible
        case 2: buf[i] = (uint8_t)txt[i % tl]; break;                // text
        case 3: buf[i] = (i % 4096) < 3072 ? 0 : (uint8_t)zrand(); break; // 75% zero page mix
        default: buf[i] = (uint8_t)(zrand() & 7); break;             // low entropy
        }
    }
}

static const char *kind_name[5] = {"zeros", "random", "text", "page-75%-zero", "low-entropy-3bit"};

int main(void) {
    const size_t N = 1u << 20;
    uint8_t *in = malloc(N), *out = malloc(2 * N + 4096), *tmp = malloc(N + 8), *dec = malloc(N), *sc = malloc(N + N / 4 + 64);
    if (!in || !out || !tmp || !dec || !sc) { fprintf(stderr, "OOM\n"); return 1; }
    int failures = 0;
    printf("XENO zcomp codec (tANS-11, 8 lanes, GPR-only) - 1 MiB per corpus\n");
    printf("%-16s %8s %8s %10s %10s\n", "corpus", "comp(MB)", "ratio", "enc MB/s", "dec MB/s");
    for (int kind = 0; kind < 5; kind++) {
        gen_corpus(kind, in, N);
        double t0 = zc_now();
        size_t c = zc_pack(in, N, out, tmp, sc);
        double t1 = zc_now();
        if (zc_unpack(out, c, dec, N, tmp) != 0) { printf("unpack failed\n"); failures++; continue; }
        double t2 = zc_now();
        int ok = memcmp(in, dec, N) == 0;
        if (!ok) failures++;
        printf("%-16s %8.3f %8.2f%% %10.1f %10.1f  %s\n", kind_name[kind], c / 1048576.0,
               100.0 * (double)c / (double)N, N / (t1 - t0) / 1048576.0, N / (t2 - t1) / 1048576.0,
               ok ? "round-trip OK" : "MEMCMP FAIL");
    }
    free(in); free(out); free(tmp); free(dec); free(sc);
    return failures ? 1 : 0;
}

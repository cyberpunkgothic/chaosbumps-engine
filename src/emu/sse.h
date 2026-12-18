/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* SSE and SSE2, part of cpu.c: our hosts' own code and their C library use them (the games don't).  No MMX registers,
 * no reciprocal estimates, and nothing newer; the status flags in MXCSR are never set. */

typedef union __attribute__((packed, aligned(1), may_alias)) {
    u8 b __attribute__((vector_size(16)));  i8 sb __attribute__((vector_size(16)));
    u16 w __attribute__((vector_size(16))); i16 sw __attribute__((vector_size(16)));
    u32 d __attribute__((vector_size(16))); i32 sd __attribute__((vector_size(16)));
    u64 q __attribute__((vector_size(16))); i64 sq __attribute__((vector_size(16)));
    float f __attribute__((vector_size(16)));
    double g __attribute__((vector_size(16)));
} xmm;
typedef i16 x8w __attribute__((vector_size(16)));
typedef i32 x8d __attribute__((vector_size(32)));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"    /* some have only one of the two forms */

#define XD ((xmm *)((u8 *)c->x + i->d))
#define XS_r ((const xmm *)((u8 *)c->x + i->e))
#define XS_m ((const xmm *)(m + EA))
/* S is the other operand and is read only as far as the instruction reads it: there may be no memory past that */
#define V(name, ...) \
    OP(name##_r) { xmm *D = XD; const xmm *S = XS_r; __VA_ARGS__; NEXT; } \
    OP(name##_m) { xmm *D = XD; const xmm *S = XS_m; __VA_ARGS__; NEXT; }
/* to a whole register, or from one */
#define VG(name, ...) \
    OP(name##_r) { u32 *G = (u32 *)((u8 *)c->r + i->d); const xmm *S = XS_r; __VA_ARGS__; NEXT; } \
    OP(name##_m) { u32 *G = (u32 *)((u8 *)c->r + i->d); const xmm *S = XS_m; __VA_ARGS__; NEXT; }
#define VE(name, ...) \
    OP(name##_r) { xmm *D = XD; u32 *E = (u32 *)((u8 *)c->r + i->e); __VA_ARGS__; NEXT; } \
    OP(name##_m) { xmm *D = XD; t32 *E = Ep_m(32); __VA_ARGS__; NEXT; }
/* storing */
#define VS(name, ...) \
    OP(name##_r) { xmm *D = XD, *S = (xmm *)((u8 *)c->x + i->e); __VA_ARGS__; NEXT; } \
    OP(name##_m) { xmm *D = XD, *S = (xmm *)(m + EA); __VA_ARGS__; NEXT; }

/* --- moving ------------------------------------------------------------------------------------------------------------ */

V(x_mov, *D = *S)
VS(x_movst, *S = *D)
OP(x_movss_r) { XD->d[0] = XS_r->d[0]; NEXT; }
OP(x_movss_m) { xmm r = {.d = {XS_m->d[0]}}; *XD = r; NEXT; }
OP(x_movsd_r) { XD->q[0] = XS_r->q[0]; NEXT; }
OP(x_movsd_m) { xmm r = {.q = {XS_m->q[0]}}; *XD = r; NEXT; }
VS(x_movssst, S->d[0] = D->d[0])
VS(x_movsdst, S->q[0] = D->q[0])
OP(x_movl_r) { XD->q[0] = XS_r->q[1]; NEXT; }           /* movhlps, or the low half from memory */
OP(x_movl_m) { XD->q[0] = XS_m->q[0]; NEXT; }
V(x_movh, D->q[1] = S->q[0])
VS(x_movhst, S->q[0] = D->q[1])
V(x_movq, xmm r = {.q = {S->q[0]}}; *D = r)
VS(x_movqst, u64 v = D->q[0]; S->q[0] = v; if (i->sh == 9) S->q[1] = 0)    /* (to a register: clears its top; see sse) */
VE(x_movd, xmm r = {.d = {*E}}; *D = r)
VE(x_movdst, *E = D->d[0])
OP(x_pinsrw_r) { XD->w[i->imm & 7] = (u16)*(u32 *)((u8 *)c->r + i->e); NEXT; }
OP(x_pinsrw_m) { XD->w[i->imm & 7] = *Ep_m(16); NEXT; }
VG(x_pextrw, *G = S->w[i->imm & 7])
VG(x_movmskps, *G = (S->d[0] >> 31) | (S->d[1] >> 31) << 1 | (S->d[2] >> 31) << 2 | (S->d[3] >> 31) << 3)
VG(x_movmskpd, *G = (u32)(S->q[0] >> 63) | (u32)(S->q[1] >> 63) << 1)
static inline u32 bytemask(u64 q) { return (u32)(((q >> 7 & 0x0101010101010101ull) * 0x0102040810204080ull) >> 56); }
VG(x_pmovmskb, *G = bytemask(S->q[0]) | bytemask(S->q[1]) << 8)

/* --- floating point ------------------------------------------------------------------------------------------------------- */

#define ARITH(name, op) \
    V(x_##name##ps, D->f = D->f op S->f) V(x_##name##pd, D->g = D->g op S->g) \
    V(x_##name##ss, D->f[0] = D->f[0] op S->f[0]) V(x_##name##sd, D->g[0] = D->g[0] op S->g[0])
ARITH(add, +) ARITH(sub, -) ARITH(mul, *) ARITH(div, /)
#define PICK(name, op) \
    V(x_##name##ps, xmm s = *S; for (int k = 0; k < 4; k++) D->f[k] = D->f[k] op s.f[k] ? D->f[k] : s.f[k]) \
    V(x_##name##pd, xmm s = *S; for (int k = 0; k < 2; k++) D->g[k] = D->g[k] op s.g[k] ? D->g[k] : s.g[k]) \
    V(x_##name##ss, float s = S->f[0]; D->f[0] = D->f[0] op s ? D->f[0] : s) \
    V(x_##name##sd, double s = S->g[0]; D->g[0] = D->g[0] op s ? D->g[0] : s)
PICK(min, <) PICK(max, >)
V(x_sqrtps, xmm s = *S; for (int k = 0; k < 4; k++) D->f[k] = sqrtf(s.f[k]))
V(x_sqrtpd, xmm s = *S; for (int k = 0; k < 2; k++) D->g[k] = sqrt(s.g[k]))
V(x_sqrtss, D->f[0] = sqrtf(S->f[0]))
V(x_sqrtsd, D->g[0] = sqrt(S->g[0]))

static inline int fcmp(u32 n, double a, double b)
{
    int un = a != a || b != b, r;
    switch (n & 3) {
    case 0: r = a == b; break;
    case 1: r = a < b; break;
    case 2: r = a <= b; break;
    default: r = un;
    }
    return n & 4 ? !r : r;
}
V(x_cmpps, xmm s = *S; for (int k = 0; k < 4; k++) D->d[k] = fcmp(i->imm, D->f[k], s.f[k]) ? ~0u : 0)
V(x_cmppd, xmm s = *S; for (int k = 0; k < 2; k++) D->q[k] = fcmp(i->imm, D->g[k], s.g[k]) ? ~0ull : 0)
V(x_cmpss, D->d[0] = fcmp(i->imm, D->f[0], S->f[0]) ? ~0u : 0)
V(x_cmpsd, D->q[0] = fcmp(i->imm, D->g[0], S->g[0]) ? ~0ull : 0)
static inline void comi(CPU *c, double a, double b)
{
    int un = a != a || b != b;
    set_szp(c, (u32)(un || a == b) << 6 | (u32)un << 2);
    SET_CO(un || a < b, 0u);
    c->af = 0;
}
V(x_comiss, comi(c, D->f[0], S->f[0]))
V(x_comisd, comi(c, D->g[0], S->g[0]))

static inline u32 toint(const CPU *c, double v, int cut)
{
    if (!(v > -2147483649.0 && v < 2147483648.0)) return 0x80000000u;
    switch (cut ? 3 : c->mxcsr >> 13 & 3) {
    case 0: v = rint(v); break;
    case 1: v = floor(v); break;
    case 2: v = ceil(v); break;
    default: v = trunc(v);
    }
    return v >= 2147483648.0 ? 0x80000000u : (u32)(i32)v;
}
VE(x_cvtsi2ss, D->f[0] = (float)(i32)*E)
VE(x_cvtsi2sd, D->g[0] = (i32)*E)
VG(x_cvttss2si, *G = toint(c, S->f[0], 1))
VG(x_cvttsd2si, *G = toint(c, S->g[0], 1))
VG(x_cvtss2si, *G = toint(c, S->f[0], 0))
VG(x_cvtsd2si, *G = toint(c, S->g[0], 0))
V(x_cvtps2pd, double a = S->f[0], b = S->f[1]; D->g[0] = a; D->g[1] = b)
V(x_cvtpd2ps, xmm r = {.f = {(float)S->g[0], (float)S->g[1]}}; *D = r)
V(x_cvtss2sd, D->g[0] = S->f[0])
V(x_cvtsd2ss, D->f[0] = (float)S->g[0])
V(x_cvtdq2ps, xmm s = *S; for (int k = 0; k < 4; k++) D->f[k] = (float)s.sd[k])
V(x_cvtps2dq, xmm s = *S; for (int k = 0; k < 4; k++) D->d[k] = toint(c, s.f[k], 0))
V(x_cvttps2dq, xmm s = *S; for (int k = 0; k < 4; k++) D->d[k] = toint(c, s.f[k], 1))
V(x_cvtdq2pd, double a = S->sd[0], b = S->sd[1]; D->g[0] = a; D->g[1] = b)
V(x_cvttpd2dq, xmm r = {.d = {toint(c, S->g[0], 1), toint(c, S->g[1], 1)}}; *D = r)
V(x_cvtpd2dq, xmm r = {.d = {toint(c, S->g[0], 0), toint(c, S->g[1], 0)}}; *D = r)
V(x_shufps, u32 n = i->imm; xmm a = *D, s = *S; D->d[0] = a.d[n & 3]; D->d[1] = a.d[n >> 2 & 3]; D->d[2] = s.d[n >> 4 & 3]; D->d[3] = s.d[n >> 6 & 3])
V(x_shufpd, u32 n = i->imm; xmm a = *D, s = *S; D->q[0] = a.q[n & 1]; D->q[1] = s.q[n >> 1 & 1])
OP(x_ldmxcsr) { c->mxcsr = *Ep_m(32); NEXT; }
OP(x_stmxcsr) { *Ep_m(32) = c->mxcsr; NEXT; }

/* --- whole numbers ---------------------------------------------------------------------------------------------------------- */

V(x_and, D->q &= S->q) V(x_andn, D->q = ~D->q & S->q) V(x_or, D->q |= S->q) V(x_xor, D->q ^= S->q)
V(x_paddb, D->b += S->b) V(x_paddw, D->w += S->w) V(x_paddd, D->d += S->d) V(x_paddq, D->q += S->q)
V(x_psubb, D->b -= S->b) V(x_psubw, D->w -= S->w) V(x_psubd, D->d -= S->d) V(x_psubq, D->q -= S->q)
V(x_pcmpeqb, D->sb = D->b == S->b) V(x_pcmpeqw, D->sw = D->w == S->w) V(x_pcmpeqd, D->sd = D->d == S->d)
V(x_pcmpgtb, D->sb = D->sb > S->sb) V(x_pcmpgtw, D->sw = D->sw > S->sw) V(x_pcmpgtd, D->sd = D->sd > S->sd)
V(x_paddsb, D->sb = __builtin_elementwise_add_sat(D->sb, S->sb)) V(x_paddsw, D->sw = __builtin_elementwise_add_sat(D->sw, S->sw))
V(x_paddusb, D->b = __builtin_elementwise_add_sat(D->b, S->b)) V(x_paddusw, D->w = __builtin_elementwise_add_sat(D->w, S->w))
V(x_psubsb, D->sb = __builtin_elementwise_sub_sat(D->sb, S->sb)) V(x_psubsw, D->sw = __builtin_elementwise_sub_sat(D->sw, S->sw))
V(x_psubusb, D->b = __builtin_elementwise_sub_sat(D->b, S->b)) V(x_psubusw, D->w = __builtin_elementwise_sub_sat(D->w, S->w))
V(x_pminub, D->b = __builtin_elementwise_min(D->b, S->b)) V(x_pmaxub, D->b = __builtin_elementwise_max(D->b, S->b))
V(x_pminsw, D->sw = __builtin_elementwise_min(D->sw, S->sw)) V(x_pmaxsw, D->sw = __builtin_elementwise_max(D->sw, S->sw))
V(x_pmullw, D->w *= S->w)
V(x_pmulhw, x8d r = __builtin_convertvector(D->sw, x8d) * __builtin_convertvector(S->sw, x8d) >> 16; D->sw = __builtin_convertvector(r, x8w))
V(x_pmulhuw, xmm s = *S; for (int k = 0; k < 8; k++) D->w[k] = (u16)((u32)D->w[k] * s.w[k] >> 16))
V(x_pmuludq, u64 a = (u64)D->d[0] * S->d[0], b = (u64)D->d[2] * S->d[2]; D->q[0] = a; D->q[1] = b)
V(x_pmaddwd, xmm a = *D, s = *S; for (int k = 0; k < 4; k++) D->d[k] = (u32)(a.sw[2 * k] * s.sw[2 * k]) + (u32)(a.sw[2 * k + 1] * s.sw[2 * k + 1]))
V(x_pavgb, xmm s = *S; for (int k = 0; k < 16; k++) D->b[k] = (u8)((D->b[k] + s.b[k] + 1) >> 1))
V(x_pavgw, xmm s = *S; for (int k = 0; k < 8; k++) D->w[k] = (u16)((D->w[k] + s.w[k] + 1) >> 1))
V(x_psadbw, xmm a = *D, s = *S; for (int h = 0; h < 2; h++) { u32 n = 0; for (int k = 0; k < 8; k++) { int e = a.b[8 * h + k] - s.b[8 * h + k]; n += (u32)(e < 0 ? -e : e); } D->q[h] = n; })

V(x_punpcklbw, D->b = __builtin_shufflevector(D->b, S->b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23))
V(x_punpckhbw, D->b = __builtin_shufflevector(D->b, S->b, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31))
V(x_punpcklwd, D->w = __builtin_shufflevector(D->w, S->w, 0, 8, 1, 9, 2, 10, 3, 11))
V(x_punpckhwd, D->w = __builtin_shufflevector(D->w, S->w, 4, 12, 5, 13, 6, 14, 7, 15))
V(x_punpckldq, D->d = __builtin_shufflevector(D->d, S->d, 0, 4, 1, 5))
V(x_punpckhdq, D->d = __builtin_shufflevector(D->d, S->d, 2, 6, 3, 7))
V(x_punpcklqdq, D->q[1] = S->q[0])
V(x_punpckhqdq, u64 a = D->q[1], b = S->q[1]; D->q[0] = a; D->q[1] = b)
static inline int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
V(x_packsswb, xmm a = *D, s = *S; for (int k = 0; k < 8; k++) { D->sb[k] = (i8)clamp(a.sw[k], -128, 127); D->sb[k + 8] = (i8)clamp(s.sw[k], -128, 127); })
V(x_packuswb, xmm a = *D, s = *S; for (int k = 0; k < 8; k++) { D->b[k] = (u8)clamp(a.sw[k], 0, 255); D->b[k + 8] = (u8)clamp(s.sw[k], 0, 255); })
V(x_packssdw, xmm a = *D, s = *S; for (int k = 0; k < 4; k++) { D->sw[k] = (i16)clamp(a.sd[k], -32768, 32767); D->sw[k + 4] = (i16)clamp(s.sd[k], -32768, 32767); })
V(x_pshufd, u32 n = i->imm; xmm s = *S; for (int k = 0; k < 4; k++) D->d[k] = s.d[n >> 2 * k & 3])
V(x_pshuflw, u32 n = i->imm; xmm s = *S; for (int k = 0; k < 4; k++) D->w[k] = s.w[n >> 2 * k & 3]; D->q[1] = s.q[1])
V(x_pshufhw, u32 n = i->imm; xmm s = *S; for (int k = 0; k < 4; k++) D->w[k + 4] = s.w[4 + (n >> 2 * k & 3)]; D->q[0] = s.q[0])

/* shifts: by a constant (n: the instruction's number, as below) or by another register's low half */
enum { SH_RLW, SH_RAW, SH_LLW, SH_RLD, SH_RAD, SH_LLD, SH_RLQ, SH_LLQ, SH_RDQ, SH_LDQ };
static inline void xshift(xmm *D, int op, u64 n64)
{
    static const u8 TOP[10] = {16, 16, 16, 32, 32, 32, 64, 64, 16, 16};
    u32 top = TOP[op], n = n64 > top ? top : (u32)n64;
    if (n == top) {
        if (op == SH_RAW) D->sw >>= 15; else if (op == SH_RAD) D->sd >>= 31; else D->q ^= D->q;
        return;
    }
    switch (op) {
    case SH_RLW: D->w >>= (u16)n; break;
    case SH_RAW: D->sw >>= (i16)n; break;
    case SH_LLW: D->w <<= (u16)n; break;
    case SH_RLD: D->d >>= n; break;
    case SH_RAD: D->sd >>= (i32)n; break;
    case SH_LLD: D->d <<= n; break;
    case SH_RLQ: D->q >>= (u64)n; break;
    case SH_LLQ: D->q <<= (u64)n; break;
    default: {
        u8 v[48] = {0};                                 /* whole bytes: look at it further along, zeros either side */
        memcpy(v + 16, D, 16);
        memcpy(D, op == SH_RDQ ? v + 16 + n : v + 16 - n, 16);
    }
    }
}
OP(x_shift_i) { xshift((xmm *)((u8 *)c->x + i->e), i->n, i->imm); NEXT; }
V(x_shift_v, xshift(D, i->n, S->q[0]))

#define CMOV_(SZ, k) OP(cmov_##k##SZ) { U(SZ) v = *Ep_##k(SZ); if (cond(c, i->n)) *Gp(SZ) = v; NEXT; }
CMOV_(16, r) CMOV_(16, m) CMOV_(32, r) CMOV_(32, m)

#pragma clang diagnostic pop

/* --- which is which ------------------------------------------------------------------------------------------------------------- */

#define X(n) {x_##n##_r, x_##n##_m}
#define X4(n) {X(n##ps), X(n##pd), X(n##ss), X(n##sd)}
#define XI(n) {{0}, X(n)}
static const op_t T_SSE[256][4][2] = {                  /* [opcode][none, 66, F3, F2][in memory] */
    [0x10] = {X(mov), X(mov), X(movss), X(movsd)}, [0x11] = {X(movst), X(movst), X(movssst), X(movsdst)},
    [0x12] = {X(movl), {0, x_movl_m}}, [0x13] = {{0, x_movsdst_m}, {0, x_movsdst_m}},
    [0x14] = {X(punpckldq), X(punpcklqdq)}, [0x15] = {X(punpckhdq), X(punpckhqdq)},
    [0x16] = {X(movh), {0, x_movh_m}}, [0x17] = {{0, x_movhst_m}, {0, x_movhst_m}},
    [0x28] = {X(mov), X(mov)}, [0x29] = {X(movst), X(movst)}, [0x2B] = {{0, x_movst_m}, {0, x_movst_m}},
    [0x2A] = {{0}, {0}, X(cvtsi2ss), X(cvtsi2sd)}, [0x2C] = {{0}, {0}, X(cvttss2si), X(cvttsd2si)},
    [0x2D] = {{0}, {0}, X(cvtss2si), X(cvtsd2si)}, [0x2E] = {X(comiss), X(comisd)}, [0x2F] = {X(comiss), X(comisd)},
    [0x50] = {{x_movmskps_r}, {x_movmskpd_r}}, [0x51] = X4(sqrt),
    [0x54] = {X(and), X(and)}, [0x55] = {X(andn), X(andn)}, [0x56] = {X(or), X(or)}, [0x57] = {X(xor), X(xor)},
    [0x58] = X4(add), [0x59] = X4(mul), [0x5C] = X4(sub), [0x5D] = X4(min), [0x5E] = X4(div), [0x5F] = X4(max),
    [0x5A] = {X(cvtps2pd), X(cvtpd2ps), X(cvtss2sd), X(cvtsd2ss)}, [0x5B] = {X(cvtdq2ps), X(cvtps2dq), X(cvttps2dq)},
    [0x60] = XI(punpcklbw), [0x61] = XI(punpcklwd), [0x62] = XI(punpckldq), [0x63] = XI(packsswb),
    [0x64] = XI(pcmpgtb), [0x65] = XI(pcmpgtw), [0x66] = XI(pcmpgtd), [0x67] = XI(packuswb),
    [0x68] = XI(punpckhbw), [0x69] = XI(punpckhwd), [0x6A] = XI(punpckhdq), [0x6B] = XI(packssdw),
    [0x6C] = XI(punpcklqdq), [0x6D] = XI(punpckhqdq), [0x6E] = XI(movd), [0x6F] = {{0}, X(mov), X(mov)},
    [0x70] = {{0}, X(pshufd), X(pshufhw), X(pshuflw)}, [0x74] = XI(pcmpeqb), [0x75] = XI(pcmpeqw), [0x76] = XI(pcmpeqd),
    [0x7E] = {{0}, X(movdst), X(movq)}, [0x7F] = {{0}, X(movst), X(movst)},
    [0xC2] = X4(cmp), [0xC4] = XI(pinsrw), [0xC5] = {{0}, {x_pextrw_r}}, [0xC6] = {X(shufps), X(shufpd)},
    [0xD4] = XI(paddq), [0xD5] = XI(pmullw), [0xD6] = XI(movqst), [0xD7] = {{0}, {x_pmovmskb_r}},
    [0xD8] = XI(psubusb), [0xD9] = XI(psubusw), [0xDA] = XI(pminub), [0xDB] = XI(and),
    [0xDC] = XI(paddusb), [0xDD] = XI(paddusw), [0xDE] = XI(pmaxub), [0xDF] = XI(andn),
    [0xE0] = XI(pavgb), [0xE3] = XI(pavgw), [0xE4] = XI(pmulhuw), [0xE5] = XI(pmulhw),
    [0xE6] = {{0}, X(cvttpd2dq), X(cvtdq2pd), X(cvtpd2dq)}, [0xE7] = {{0}, {0, x_movst_m}},
    [0xE8] = XI(psubsb), [0xE9] = XI(psubsw), [0xEA] = XI(pminsw), [0xEB] = XI(or),
    [0xEC] = XI(paddsb), [0xED] = XI(paddsw), [0xEE] = XI(pmaxsw), [0xEF] = XI(xor),
    [0xF4] = XI(pmuludq), [0xF5] = XI(pmaddwd), [0xF6] = XI(psadbw),
    [0xF8] = XI(psubb), [0xF9] = XI(psubw), [0xFA] = XI(psubd), [0xFB] = XI(psubq),
    [0xFC] = XI(paddb), [0xFD] = XI(paddw), [0xFE] = XI(paddd),
    [0xD1] = XI(shift_v), [0xD2] = XI(shift_v), [0xD3] = XI(shift_v), [0xE1] = XI(shift_v), [0xE2] = XI(shift_v),
    [0xF1] = XI(shift_v), [0xF2] = XI(shift_v), [0xF3] = XI(shift_v),
};

/* decode: an SSE instruction 0F OP; 0 = it isn't one we know */
static int sse(dec *d, insn *k, int op, int rep)
{
    int p = rep == 1 ? 2 : rep == 0 ? 3 : d->w == 1, mem;
    if (op >= 0x71 && op <= 0x73) {                     /* shifts by a constant */
        static const i8 N[3][8] = {{-1, -1, SH_RLW, -1, SH_RAW, -1, SH_LLW, -1}, {-1, -1, SH_RLD, -1, SH_RAD, -1, SH_LLD, -1}, {-1, -1, SH_RLQ, SH_RDQ, -1, -1, SH_LLQ, SH_LDQ}};
        mem = modrm(d, k, 2, 2);
        k->imm = b8(d);
        if (p != 1 || mem || N[op - 0x71][d->reg] < 0) return 0;
        k->n = (u8)N[op - 0x71][d->reg];
        k->e = (u8)(16 * d->rm);
        k->fn = x_shift_i;
        return 1;
    }
    if (op == 0xAE) {                                   /* MXCSR, fences */
        mem = modrm(d, k, 2, 2);
        if (mem ? d->reg != 2 && d->reg != 3 : d->reg < 5) return 0;
        k->fn = !mem ? op_nop : d->reg == 2 ? x_ldmxcsr : x_stmxcsr;
        return 1;
    }
    const op_t *f = T_SSE[op][p];
    if (!f[0] && !f[1]) return 0;
    mem = modrm(d, k, 2, 2);
    if (!f[mem]) return 0;
    k->fn = f[mem];
    int to_g = op == 0x2C || op == 0x2D || op == 0x50 || op == 0xC5 || op == 0xD7, from_g = op == 0x2A || op == 0x6E || op == 0xC4 || (op == 0x7E && p == 1);
    if (!to_g) k->d = (u8)(16 * d->reg);                /* (modrm has set them up for whole registers) */
    if (!mem && !from_g) k->e = (u8)(16 * d->rm);
    if (op == 0x70 || op == 0xC2 || op == 0xC4 || op == 0xC5 || op == 0xC6) k->imm = b8(d);
    if (op == 0xD6 && !mem) k->sh = 9;
    switch (op) {
    case 0xD1: k->n = SH_RLW; break; case 0xE1: k->n = SH_RAW; break; case 0xF1: k->n = SH_LLW; break;
    case 0xD2: k->n = SH_RLD; break; case 0xE2: k->n = SH_RAD; break; case 0xF2: k->n = SH_LLD; break;
    case 0xD3: k->n = SH_RLQ; break; case 0xF3: k->n = SH_LLQ; break;
    }
    return 1;
}

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The processor (cpu.h).  Integer instructions of the 486 and Pentium and the x87's, CMOV, and SSE2 (sse.h), but no MMX
 * (CPUID says so).
 *
 * Flags are worked out when something asks: a result and a "carry vector" are kept, from which every condition
 * follows.  Each decoded instruction is an `insn`; its handler ends by calling the next one's as a tail call, so there
 * is no loop and nothing is looked up again.  Changed code (cpu_flush) turns every decoded instruction into op_resync,
 * which looks itself up afresh, so threads in the middle of old code are safe.
 *
 * Attack of the Mutant's drawing writes numbers into its own instructions before each row of pixels.  So pages with
 * decoded code are kept write-protected (mem_watch), and one that's written to is open from then on, but its blocks
 * start by comparing the code with what was decoded (op_verify), and end after anything that stores. */
#include "cpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct insn insn;
typedef void (*op_t)(CPU *c, const insn *i, u8 *m);
struct insn {
    op_t fn;
    u8 d, e;                    /* the register operand and the other one (when it's a register): byte offsets in r[] */
    u8 b, x, sh;                /* base, index, shift of a memory operand: indexes in r[] */
    u8 n;                       /* small number: a condition, a stack register, ... */
    u32 disp, imm, eip;
    insn *t;                    /* where a jump goes, once known */
};

u8 *g_mem;
volatile int g_attention;

#define OP(name) static void name(CPU *c, const insn *i, u8 *m)
#define TAIL __attribute__((musttail)) return
#define NEXT TAIL i[1].fn(c, i + 1, m)
#define GO(k) do { const insn *k_ = (k); TAIL k_->fn(c, k_, m); } while (0)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

#define EA (u32)(c->r[i->b] + (c->r[i->x] << i->sh) + i->disp)
typedef u8 __attribute__((may_alias)) t8; typedef u16_u t16; typedef u32_u t32;
#define U(SZ) u##SZ
#define S(SZ) i##SZ
#define Gp(SZ) ((t##SZ *)((u8 *)c->r + i->d))           /* the register operand */
#define Ep_r(SZ) ((t##SZ *)((u8 *)c->r + i->e))         /* the other, in a register */
#define Ep_m(SZ) ((t##SZ *)(m + EA))                    /* or in memory */
#define PUSH(v) do { u32 v_ = (v), sp_ = c->r[ESP] - 4; *(t32 *)(m + sp_) = v_; c->r[ESP] = sp_; } while (0)
#define POP(v) do { v = *(t32 *)(m + c->r[ESP]); c->r[ESP] += 4; } while (0)

/* --- flags ---------------------------------------------------------------------------------------------------- */

#define RES(SZ, r) (c->fr = (i64)(S(SZ))(r))
#define FL_ADD(SZ, a, b, r) (RES(SZ, r), c->cv = (u32)(((a) & (b)) | (((a) | (b)) & ~(r))) << (32 - SZ))
#define FL_SUB(SZ, a, b, r) (RES(SZ, r), c->cv = (u32)((~(a) & (b)) | ((~(a) | (b)) & (r))) << (32 - SZ))
#define FL_LOG(SZ, r) (RES(SZ, r), c->cv = 0)
#define CF (c->cv >> 31)
#define OF ((c->cv ^ c->cv << 1) >> 31)
#define ZF ((u32)c->fr == 0)
#define SF ((u32)((u64)c->fr >> 63))
#define SET_CO(cf, of) (c->cv = (u32)(cf) << 31 | (u32)((cf) ^ (of)) << 30)

/* a result's bits 32 to 63 are all the same; set_szp makes bit 32 differ from bit 63 to turn PF over */
static inline u32 flag_p(const CPU *c)
{
    return (~(u32)__builtin_parity((u32)c->fr & 0xFF) ^ (u32)(c->fr >> 32) ^ SF) & 1;
}

static inline int cond(const CPU *c, int n)
{
    switch (n) {
    case 0: return (int)OF;          case 1: return (int)!OF;
    case 2: return (int)CF;          case 3: return (int)!CF;
    case 4: return ZF;               case 5: return !ZF;
    case 6: return CF || ZF;         case 7: return !CF && !ZF;
    case 8: return (int)SF;          case 9: return (int)!SF;
    case 10: return (int)flag_p(c);  case 11: return (int)!flag_p(c);
    case 12: return SF != OF;        case 13: return SF == OF;
    case 14: return ZF || SF != OF;  default: return !ZF && SF == OF;
    }
}

u32 cpu_flags(const CPU *c)
{
    return CF | 2 | flag_p(c) << 2 | (c->af & 1) << 4 | (u32)ZF << 6 | SF << 7 | 0x200 | c->df << 10 | OF << 11 | c->other;
}

static void set_szp(CPU *c, u32 f)
{
    u32 z = f >> 6 & 1, s = f >> 7 & 1, p = f >> 2 & 1, low = z ? 0 : 1;    /* low byte 0: even parity; 1: odd */
    u32 flip = (p ^ (u32)!low) & 1;
    c->fr = (i64)((u64)(s ? 0xFFFFFFFEu : 0) << 32 | (u64)((s ^ flip) & 1) << 32 | low);
}

void cpu_set_flags(CPU *c, u32 f)
{
    set_szp(c, f);
    SET_CO(f & 1, f >> 11 & 1);
    c->af = f >> 4 & 1;
    c->df = f >> 10 & 1;
    c->other = f & 0x240000;                            /* ID and AC can be set: how programs tell a 486 */
}

/* --- finding and leaving code --------------------------------------------------------------------------------- */

static insn **g_page[1 << 20];
static insn *translate(u32 eip);
static inline insn *find(u32 eip)
{
    insn **p = g_page[eip >> 12], *k = p ? p[eip & 4095] : NULL;
    return k ? k : translate(eip);
}
#define CHECK() do { if (UNLIKELY(g_attention)) gil_yield(c); } while (0)
#define CHAIN() do { insn *t_ = i->t; if (UNLIKELY(!t_)) ((insn *)i)->t = t_ = find(i->disp); GO(t_); } while (0)

OP(op_goto) { CHAIN(); }
OP(op_jmp_back) { CHECK(); CHAIN(); }
OP(op_resync) { GO(find(i->eip)); }
OP(op_exit) { (void)c; (void)i; (void)m; }              /* back to guest_call */
OP(op_bad)
{
    char b[64];
    for (int k = 0; k < 12; k++) snprintf(b + 3 * k, 4, "%02X ", m[i->eip + (u32)k]);
    c->eip = i->eip;
    emu_fatal(c, "instruction not done: %s", b);
}
OP(op_api)
{
    u32 sp = c->r[ESP], ret = *(t32 *)(m + sp);
    int pop = 0;
    CHECK();
    c->eip = ret;
    c->r[EAX] = api_call(c, i->imm, (u32 *)(m + sp + 4), &pop);
    c->r[ESP] = sp + 4 + 4 * (u32)pop;
    GO(find(ret));
}

/* --- two-operand arithmetic ----------------------------------------------------------------------------------- */

#define AF8(SZ) if (SZ == 8) c->af = (u32)(a ^ b ^ r) >> 4 & 1
#define DO_add(SZ, W) U(SZ) r = (U(SZ))(a + b); FL_ADD(SZ, a, b, r); AF8(SZ); W;
#define DO_or(SZ, W) U(SZ) r = a | b; FL_LOG(SZ, r); W;
#define DO_adc(SZ, W) U(SZ) r = (U(SZ))(a + b + CF); FL_ADD(SZ, a, b, r); AF8(SZ); W;
#define DO_sbb(SZ, W) U(SZ) r = (U(SZ))(a - b - CF); FL_SUB(SZ, a, b, r); AF8(SZ); W;
#define DO_and(SZ, W) U(SZ) r = a & b; FL_LOG(SZ, r); W;
#define DO_sub(SZ, W) U(SZ) r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); W;
#define DO_xor(SZ, W) U(SZ) r = a ^ b; FL_LOG(SZ, r); W;
#define DO_cmp(SZ, W) U(SZ) r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); if (0) { W; }
#define DO_test(SZ, W) U(SZ) r = a & b; FL_LOG(SZ, r); if (0) { W; }

#define ALU_FORMS(op, SZ, k) \
    OP(op##_EG_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) a = *e, b = *Gp(SZ); DO_##op(SZ, *e = r) NEXT; } \
    OP(op##_GE_##k##SZ) { t##SZ *g = Gp(SZ); U(SZ) b = *Ep_##k(SZ), a = *g; DO_##op(SZ, *g = r) NEXT; } \
    OP(op##_EI_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) a = *e, b = (U(SZ))i->imm; DO_##op(SZ, *e = r) NEXT; }
#define ALU(op) ALU_FORMS(op, 8, r) ALU_FORMS(op, 8, m) ALU_FORMS(op, 16, r) ALU_FORMS(op, 16, m) ALU_FORMS(op, 32, r) ALU_FORMS(op, 32, m)
ALU(add) ALU(or) ALU(adc) ALU(sbb) ALU(and) ALU(sub) ALU(xor) ALU(cmp) ALU(test)
#define KS(n) {{n##_r8, n##_r16, n##_r32}, {n##_m8, n##_m16, n##_m32}}      /* [in memory][size] */
#define ROW(op) {KS(op##_EG), KS(op##_GE), KS(op##_EI)}
enum { F_EG, F_GE, F_EI };
static const op_t T_ALU[9][3][2][3] = {ROW(add), ROW(or), ROW(adc), ROW(sbb), ROW(and), ROW(sub), ROW(xor), ROW(cmp), ROW(test)};

/* for both places and the three sizes */
#define EACH(M) M(8, r) M(8, m) M(16, r) M(16, m) M(32, r) M(32, m)

#define ONE_(SZ, k) \
    OP(mov_EG_##k##SZ) { *Ep_##k(SZ) = *Gp(SZ); NEXT; } \
    OP(mov_GE_##k##SZ) { *Gp(SZ) = *Ep_##k(SZ); NEXT; } \
    OP(mov_EI_##k##SZ) { *Ep_##k(SZ) = (U(SZ))i->imm; NEXT; } \
    OP(xchg_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) a = *e; *e = *Gp(SZ); *Gp(SZ) = a; NEXT; } \
    OP(inc_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) r = (U(SZ))(*e + 1); u32 cf = CF, of = r == (U(SZ))((U(SZ))1 << (SZ - 1)); RES(SZ, r); SET_CO(cf, of); if (SZ == 8) c->af = !(r & 15); *e = r; NEXT; } \
    OP(dec_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) r = (U(SZ))(*e - 1); u32 cf = CF, of = r == (U(SZ))(((U(SZ))1 << (SZ - 1)) - 1); RES(SZ, r); SET_CO(cf, of); if (SZ == 8) c->af = (r & 15) == 15; *e = r; NEXT; } \
    OP(not_##k##SZ) { t##SZ *e = Ep_##k(SZ); *e = (U(SZ))~*e; NEXT; } \
    OP(neg_##k##SZ) { t##SZ *e = Ep_##k(SZ); U(SZ) b = *e, a = 0, r = (U(SZ))(0 - b); FL_SUB(SZ, a, b, r); AF8(SZ); *e = r; NEXT; } \
    OP(xadd_##k##SZ) { t##SZ *e = Ep_##k(SZ), *g = Gp(SZ); U(SZ) a = *e, b = *g, r = (U(SZ))(a + b); FL_ADD(SZ, a, b, r); AF8(SZ); *g = a; *e = r; NEXT; } \
    OP(cmpxchg_##k##SZ) { t##SZ *e = Ep_##k(SZ), *acc = (t##SZ *)c->r; U(SZ) b = *e, a = *acc, r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); if (a == b) *e = *Gp(SZ); else *acc = b; NEXT; }
EACH(ONE_)
static const op_t T_MOV_EG[2][3] = KS(mov_EG), T_MOV_GE[2][3] = KS(mov_GE), T_MOV_EI[2][3] = KS(mov_EI), T_XCHG[2][3] = KS(xchg),
                  T_INC[2][3] = KS(inc), T_DEC[2][3] = KS(dec), T_NOT[2][3] = KS(not), T_NEG[2][3] = KS(neg),
                  T_XADD[2][3] = KS(xadd), T_CMPXCHG[2][3] = KS(cmpxchg);

#define EXT_(FROM, TO, k) \
    OP(movzx_##TO##_##k##FROM) { *Gp(TO) = *Ep_##k(FROM); NEXT; } \
    OP(movsx_##TO##_##k##FROM) { *Gp(TO) = (U(TO))(S(TO))(S(FROM))*Ep_##k(FROM); NEXT; }
EXT_(8, 16, r) EXT_(8, 16, m) EXT_(8, 32, r) EXT_(8, 32, m) EXT_(16, 32, r) EXT_(16, 32, m) EXT_(16, 16, r) EXT_(16, 16, m)

OP(lea32) { *Gp(32) = EA; NEXT; }
OP(lea16) { *Gp(16) = (u16)EA; NEXT; }

/* --- shifts ----------------------------------------------------------------------------------------------------- */

#define SHIFTS(SZ) \
static u32 shift##SZ(CPU *c, int op, U(SZ) v, u32 n) \
{ \
    u32 cf, of, hi = SZ - 1; \
    U(SZ) r; \
    n &= 31; \
    if (!n) return v; \
    switch (op) { \
    case 0: n &= hi; r = n ? (U(SZ))(v << n | v >> (SZ - n)) : v; cf = r & 1; of = cf ^ (r >> hi & 1); SET_CO(cf, of); return r; \
    case 1: n &= hi; r = n ? (U(SZ))(v >> n | v << (SZ - n)) : v; cf = r >> hi & 1; of = cf ^ (r >> (hi - 1) & 1); SET_CO(cf, of); return r; \
    case 2: cf = CF; for (n %= SZ + 1; n; n--) { u32 o = v >> hi & 1; v = (U(SZ))(v << 1 | cf); cf = o; } of = cf ^ (v >> hi & 1); SET_CO(cf, of); return v; \
    case 3: cf = CF; for (n %= SZ + 1; n; n--) { u32 o = v & 1; v = (U(SZ))(v >> 1 | cf << hi); cf = o; } of = (v >> hi & 1) ^ (v >> (hi - 1) & 1); SET_CO(cf, of); return v; \
    case 5: cf = n <= SZ ? (u32)(v >> (n - 1)) & 1 : 0; r = n < SZ ? (U(SZ))(v >> n) : 0; of = v >> hi & 1; break; \
    case 7: cf = (u32)((i64)(S(SZ))v >> (n - 1)) & 1; r = (U(SZ))((i64)(S(SZ))v >> n); of = 0; break; \
    default: cf = n <= SZ ? (u32)((u64)v << n >> SZ) & 1 : 0; r = n < SZ ? (U(SZ))(v << n) : 0; of = cf ^ (r >> hi & 1); break; \
    } \
    RES(SZ, r); SET_CO(cf, of); \
    return r; \
}
SHIFTS(8) SHIFTS(16) SHIFTS(32)
#define SH_(SZ, k) \
    OP(shi_##k##SZ) { t##SZ *e = Ep_##k(SZ); *e = (U(SZ))shift##SZ(c, i->n, *e, i->imm); NEXT; } \
    OP(shc_##k##SZ) { t##SZ *e = Ep_##k(SZ); *e = (U(SZ))shift##SZ(c, i->n, *e, c->r[ECX] & 0xFF); NEXT; }
EACH(SH_)
static const op_t T_SHI[2][3] = KS(shi), T_SHC[2][3] = KS(shc);
/* the everyday ones, by a fixed count on a whole register */
OP(shl_i32) { u32 *e = (u32 *)((u8 *)c->r + i->e), v = *e, n = i->imm, r = v << n, cf = v >> (32 - n) & 1; RES(32, r); SET_CO(cf, (cf ^ r >> 31)); *e = r; NEXT; }
OP(shr_i32) { u32 *e = (u32 *)((u8 *)c->r + i->e), v = *e, n = i->imm, r = v >> n, cf = v >> (n - 1) & 1; RES(32, r); SET_CO(cf, v >> 31); *e = r; NEXT; }
OP(sar_i32) { u32 *e = (u32 *)((u8 *)c->r + i->e), v = *e, n = i->imm, r = (u32)((i32)v >> n), cf = (u32)((i32)v >> (n - 1)) & 1; RES(32, r); SET_CO(cf, 0u); *e = r; NEXT; }

static u32 shiftd(CPU *c, int right, int SZ, u32 v, u32 in, u32 n)
{
    n &= 31;
    if (!n) return v;
    if (SZ == 16) {                                     /* (counts over 16 are undefined; this is what processors do) */
        u64 w = right ? (u64)v | (u64)in << 16 | (u64)v << 32 : (u64)v << 32 | (u64)in << 16 | v;
        u32 r = right ? (u16)(w >> n) : (u16)(w << n >> 32), cf = right ? (u32)(w >> (n - 1)) & 1 : (u32)(w << n >> 48) & 1;
        RES(16, r); SET_CO(cf, ((r ^ v) >> 15 & 1));
        return r;
    }
    u32 r = right ? v >> n | in << (32 - n) : v << n | in >> (32 - n), cf = right ? v >> (n - 1) & 1 : v >> (32 - n) & 1;
    RES(32, r); SET_CO(cf, (r ^ v) >> 31);
    return r;
}
#define SHD_(SZ, k) OP(shd_##k##SZ) { t##SZ *e = Ep_##k(SZ); *e = (U(SZ))shiftd(c, i->n & 1, SZ, *e, *Gp(SZ), i->n & 2 ? c->r[ECX] & 0xFF : i->imm); NEXT; }
EACH(SHD_)
static const op_t T_SHD[2][3] = KS(shd);

/* --- multiplying and dividing ---------------------------------------------------------------------------------- */

static void __attribute__((noreturn)) divide_error(CPU *c, const insn *i) { c->eip = i->eip; emu_fatal(c, "divide error"); }
#define AX (*(u16_u *)&c->r[EAX])
#define DX (*(u16_u *)&c->r[EDX])
#define MUL_(k) \
    OP(mul_##k##8) { u32 r = (c->r[EAX] & 0xFF) * *Ep_##k(8), o = r >> 8 != 0; AX = (u16)r; RES(8, r); SET_CO(o, o); NEXT; } \
    OP(mul_##k##16) { u32 r = (u32)AX * *Ep_##k(16), o = r >> 16 != 0; AX = (u16)r; DX = (u16)(r >> 16); RES(16, r); SET_CO(o, o); NEXT; } \
    OP(mul_##k##32) { u64 r = (u64)c->r[EAX] * *Ep_##k(32); u32 o = r >> 32 != 0; c->r[EAX] = (u32)r; c->r[EDX] = (u32)(r >> 32); RES(32, (u32)r); SET_CO(o, o); NEXT; } \
    OP(imul_##k##8) { i32 r = (i8)c->r[EAX] * (i8)*Ep_##k(8); u32 o = r != (i8)r; AX = (u16)r; RES(8, r); SET_CO(o, o); NEXT; } \
    OP(imul_##k##16) { i32 r = (i16)AX * (i16)*Ep_##k(16); u32 o = r != (i16)r; AX = (u16)r; DX = (u16)(r >> 16); RES(16, r); SET_CO(o, o); NEXT; } \
    OP(imul_##k##32) { i64 r = (i64)(i32)c->r[EAX] * (i32)*Ep_##k(32); u32 o = r != (i32)r; c->r[EAX] = (u32)r; c->r[EDX] = (u32)(r >> 32); RES(32, (u32)r); SET_CO(o, o); NEXT; } \
    OP(imulg_##k##16) { i32 r = (i16)*Gp(16) * (i16)*Ep_##k(16); u32 o = r != (i16)r; *Gp(16) = (u16)r; RES(16, r); SET_CO(o, o); NEXT; } \
    OP(imulg_##k##32) { i64 r = (i64)(i32)*Gp(32) * (i32)*Ep_##k(32); u32 o = r != (i32)r; *Gp(32) = (u32)r; RES(32, (u32)r); SET_CO(o, o); NEXT; } \
    OP(imuli_##k##16) { i32 r = (i16)*Ep_##k(16) * (i16)i->imm; u32 o = r != (i16)r; *Gp(16) = (u16)r; RES(16, r); SET_CO(o, o); NEXT; } \
    OP(imuli_##k##32) { i64 r = (i64)(i32)*Ep_##k(32) * (i32)i->imm; u32 o = r != (i32)r; *Gp(32) = (u32)r; RES(32, (u32)r); SET_CO(o, o); NEXT; } \
    OP(div_##k##8) { u32 d = *Ep_##k(8), n = AX; if (!d || n / d > 0xFF) divide_error(c, i); AX = (u16)((n % d) << 8 | n / d); NEXT; } \
    OP(div_##k##16) { u32 d = *Ep_##k(16), n = (u32)DX << 16 | AX; if (!d || n / d > 0xFFFF) divide_error(c, i); AX = (u16)(n / d); DX = (u16)(n % d); NEXT; } \
    OP(div_##k##32) \
    { \
        u32 d = *Ep_##k(32); \
        if (c->r[EDX] == 0 && d) { u32 n = c->r[EAX]; c->r[EAX] = n / d; c->r[EDX] = n % d; NEXT; } \
        u64 n = (u64)c->r[EDX] << 32 | c->r[EAX]; \
        if (!d || n / d >> 32) divide_error(c, i); \
        c->r[EAX] = (u32)(n / d); c->r[EDX] = (u32)(n % d); NEXT; \
    } \
    OP(idiv_##k##8) { i32 d = (i8)*Ep_##k(8), n = (i16)AX; if (!d || n / d != (i8)(n / d)) divide_error(c, i); AX = (u16)((u32)(n % d & 0xFF) << 8 | (u8)(n / d)); NEXT; } \
    OP(idiv_##k##16) { i64 d = (i16)*Ep_##k(16), n = (i32)((u32)DX << 16 | AX); if (!d || n / d != (i16)(n / d)) divide_error(c, i); AX = (u16)(n / d); DX = (u16)(n % d); NEXT; } \
    OP(idiv_##k##32) { i64 d = (i32)*Ep_##k(32), n = (i64)((u64)c->r[EDX] << 32 | c->r[EAX]); if (!d || (d == -1 && n == INT64_MIN) || n / d != (i32)(n / d)) divide_error(c, i); c->r[EAX] = (u32)(n / d); c->r[EDX] = (u32)(n % d); NEXT; }
MUL_(r) MUL_(m)
static const op_t T_MUL[2][3] = KS(mul), T_IMUL[2][3] = KS(imul), T_DIV[2][3] = KS(div), T_IDIV[2][3] = KS(idiv);

/* --- bits --------------------------------------------------------------------------------------------------------- */

static inline u32 bitop(int op, u32 v, u32 b) { return op == 1 ? v | b : op == 2 ? v & ~b : op == 3 ? v ^ b : v; }
/* in a register (x: the bit number is a constant), in memory by a constant, in memory by a register, which can reach far */
#define BT_(SZ) \
    OP(bt_r##SZ) { t##SZ *e = Ep_r(SZ); u32 n = (i->x ? i->imm : *Gp(SZ)) & (SZ - 1), v = *e, cf = v >> n & 1, of = OF; SET_CO(cf, of); *e = (U(SZ))bitop(i->n, v, 1u << n); NEXT; } \
    OP(bti_m##SZ) { t##SZ *e = Ep_m(SZ); u32 n = i->imm & (SZ - 1), v = *e, cf = v >> n & 1, of = OF; SET_CO(cf, of); if (i->n) *e = (U(SZ))bitop(i->n, v, 1u << n); NEXT; } \
    OP(btg_m##SZ) { i32 at = (S(SZ))*Gp(SZ); t##SZ *e = (t##SZ *)(m + (u32)(EA + (u32)(at >> (SZ == 32 ? 5 : 4)) * (SZ / 8))); u32 n = (u32)at & (SZ - 1), v = *e, cf = v >> n & 1, of = OF; SET_CO(cf, of); if (i->n) *e = (U(SZ))bitop(i->n, v, 1u << n); NEXT; }
BT_(16) BT_(32)
#define BS_(SZ, k) \
    OP(bsf_##k##SZ) { u32 v = *Ep_##k(SZ); c->fr = v != 0; if (v) *Gp(SZ) = (U(SZ))__builtin_ctz(v); NEXT; } \
    OP(bsr_##k##SZ) { u32 v = *Ep_##k(SZ); c->fr = v != 0; if (v) *Gp(SZ) = (U(SZ))(31 - __builtin_clz(v)); NEXT; }
BS_(16, r) BS_(16, m) BS_(32, r) BS_(32, m)
OP(op_bswap) { u32 *e = (u32 *)((u8 *)c->r + i->e); *e = __builtin_bswap32(*e); NEXT; }
OP(setcc_r) { *Ep_r(8) = (u8)cond(c, i->n); NEXT; }
OP(setcc_m) { *Ep_m(8) = (u8)cond(c, i->n); NEXT; }

/* --- the stack ---------------------------------------------------------------------------------------------------- */

OP(push_r) { PUSH(*Ep_r(32)); NEXT; }
OP(push_m) { u32 v = *Ep_m(32); PUSH(v); NEXT; }
OP(push_i) { PUSH(i->imm); NEXT; }
OP(pop_r) { u32 v; POP(v); *Ep_r(32) = v; NEXT; }
OP(pop_m) { u32 v; POP(v); *Ep_m(32) = v; NEXT; }       /* (the address is worked out after ESP moves, as it should be) */
OP(push16) { u32 v = i->n ? i->imm : *Ep_r(16); c->r[ESP] -= 2; *(t16 *)(m + c->r[ESP]) = (u16)v; NEXT; }
OP(pop16) { u16 v = *(t16 *)(m + c->r[ESP]); c->r[ESP] += 2; *Ep_r(16) = v; NEXT; }
OP(op_pushad) { u32 sp = c->r[ESP]; for (u32 k = 0; k < 8; k++) *(t32 *)(m + (u32)(sp - 4 * (k + 1))) = c->r[k]; c->r[ESP] = sp - 32; NEXT; }
OP(op_popad) { u32 sp = c->r[ESP]; for (u32 k = 0; k < 8; k++) if (k != 3) c->r[7 - k] = *(t32 *)(m + (u32)(sp + 4 * k)); c->r[ESP] = sp + 32; NEXT; }
OP(op_pushfd) { PUSH(cpu_flags(c)); NEXT; }
OP(op_popfd) { u32 v; POP(v); cpu_set_flags(c, v); NEXT; }
OP(op_leave) { c->r[ESP] = c->r[EBP]; POP(c->r[EBP]); NEXT; }
OP(op_enter) { PUSH(c->r[EBP]); c->r[EBP] = c->r[ESP]; c->r[ESP] -= i->imm; NEXT; }

/* --- jumps -------------------------------------------------------------------------------------------------------- */

OP(op_call) { PUSH(i->imm); CHAIN(); }
OP(callE_r) { u32 t = *Ep_r(32); PUSH(i->imm); GO(find(t)); }
OP(callE_m) { u32 t = *Ep_m(32); PUSH(i->imm); GO(find(t)); }
OP(jmpE_r) { CHECK(); GO(find(*Ep_r(32))); }
OP(jmpE_m) { CHECK(); GO(find(*Ep_m(32))); }
OP(op_ret) { u32 t; POP(t); c->r[ESP] += i->imm; CHECK(); GO(find(t)); }

/* a conditional jump: on to the next instruction, or away; a backward one looks whether another thread waits */
#define JCC(n, test) \
    OP(jcc_##n) { if (test) CHAIN(); NEXT; } \
    OP(jccb_##n) { if (test) { CHECK(); CHAIN(); } NEXT; }
JCC(0, OF) JCC(1, !OF) JCC(2, CF) JCC(3, !CF) JCC(4, ZF) JCC(5, !ZF) JCC(6, CF || ZF) JCC(7, !CF && !ZF)
JCC(8, SF) JCC(9, !SF) JCC(10, flag_p(c)) JCC(11, !flag_p(c)) JCC(12, SF != OF) JCC(13, SF == OF) JCC(14, ZF || SF != OF) JCC(15, !ZF && SF == OF)
#define J16(p) {p##0, p##1, p##2, p##3, p##4, p##5, p##6, p##7, p##8, p##9, p##10, p##11, p##12, p##13, p##14, p##15}
static const op_t T_JCC[2][16] = {J16(jcc_), J16(jccb_)};
OP(op_loop) { u32 n = --c->r[ECX]; int go = n && (i->n == 2 || ZF == i->n); if (go) { CHECK(); CHAIN(); } NEXT; }
OP(op_jecxz) { if (!c->r[ECX]) CHAIN(); NEXT; }

/* a compare or test and the jump after it, as one: by far the commonest pair.  The flags are kept as well. */
#define T_CMP(a, b) u32 r = a - b; FL_SUB(32, a, b, r);
#define T_TST(a, b) u32 r = a & b; FL_LOG(32, r);
#define CHAIN2() do { const insn *j_ = i + 1; insn *t_ = j_->t; if (UNLIKELY(!t_)) ((insn *)j_)->t = t_ = find(j_->disp); GO(t_); } while (0)
#define SKIP TAIL i[2].fn(c, i + 2, m)
#define FUSE(op, n, test) \
    OP(op##_rr_##n) { u32 a = *Ep_r(32), b = *Gp(32); T_##op(a, b) if (test) { CHECK(); CHAIN2(); } SKIP; } \
    OP(op##_ri_##n) { u32 a = *Ep_r(32), b = i->imm; T_##op(a, b) if (test) { CHECK(); CHAIN2(); } SKIP; } \
    OP(op##_rm_##n) { u32 b = *Ep_m(32), a = *Gp(32); T_##op(a, b) if (test) { CHECK(); CHAIN2(); } SKIP; } \
    OP(op##_mi_##n) { u32 a = *Ep_m(32), b = i->imm; T_##op(a, b) if (test) { CHECK(); CHAIN2(); } SKIP; }
FUSE(CMP, 2, a < b) FUSE(CMP, 3, a >= b) FUSE(CMP, 4, a == b) FUSE(CMP, 5, a != b) FUSE(CMP, 6, a <= b) FUSE(CMP, 7, a > b)
FUSE(CMP, 12, (i32)a < (i32)b) FUSE(CMP, 13, (i32)a >= (i32)b) FUSE(CMP, 14, (i32)a <= (i32)b) FUSE(CMP, 15, (i32)a > (i32)b)
FUSE(TST, 4, !r) FUSE(TST, 5, r) FUSE(TST, 8, (i32)r < 0) FUSE(TST, 9, (i32)r >= 0) FUSE(TST, 14, (i32)r <= 0) FUSE(TST, 15, (i32)r > 0)
#define FR(op, n) {op##_rr_##n, op##_ri_##n, op##_rm_##n, op##_mi_##n}
#define F0 {0, 0, 0, 0}
static const op_t T_FUSE[2][16][4] = {
    {F0, F0, FR(CMP, 2), FR(CMP, 3), FR(CMP, 4), FR(CMP, 5), FR(CMP, 6), FR(CMP, 7), F0, F0, F0, F0, FR(CMP, 12), FR(CMP, 13), FR(CMP, 14), FR(CMP, 15)},
    {F0, F0, F0, F0, FR(TST, 4), FR(TST, 5), F0, F0, FR(TST, 8), FR(TST, 9), F0, F0, F0, F0, FR(TST, 14), FR(TST, 15)}};

/* --- strings -------------------------------------------------------------------------------------------------------- */

#define STEP(SZ) (c->df ? -(u32)(SZ / 8) : (u32)(SZ / 8))
#define STR_(SZ) \
    OP(movs_##SZ) { *(t##SZ *)(m + c->r[EDI]) = *(t##SZ *)(m + c->r[ESI]); c->r[ESI] += STEP(SZ); c->r[EDI] += STEP(SZ); NEXT; } \
    OP(stos_##SZ) { *(t##SZ *)(m + c->r[EDI]) = (U(SZ))c->r[EAX]; c->r[EDI] += STEP(SZ); NEXT; } \
    OP(lods_##SZ) { *(t##SZ *)&c->r[EAX] = *(t##SZ *)(m + c->r[ESI]); c->r[ESI] += STEP(SZ); NEXT; } \
    OP(cmps_##SZ) { U(SZ) a = *(t##SZ *)(m + c->r[ESI]), b = *(t##SZ *)(m + c->r[EDI]), r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); c->r[ESI] += STEP(SZ); c->r[EDI] += STEP(SZ); NEXT; } \
    OP(scas_##SZ) { U(SZ) a = (U(SZ))c->r[EAX], b = *(t##SZ *)(m + c->r[EDI]), r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); c->r[EDI] += STEP(SZ); NEXT; } \
    OP(rep_movs_##SZ) \
    { \
        u32 n = c->r[ECX], s = c->r[ESI], d = c->r[EDI], st = STEP(SZ); \
        u64 by = (u64)n * (SZ / 8); \
        if (!c->df && (u32)(d - s) >= by && s + by <= 1ull << 32 && d + by <= 1ull << 32) memmove(m + d, m + s, (size_t)by); \
        else for (u32 k = 0; k < n; k++) *(t##SZ *)(m + (u32)(d + k * st)) = *(t##SZ *)(m + (u32)(s + k * st)); \
        c->r[ESI] += n * st; c->r[EDI] += n * st; c->r[ECX] = 0; NEXT; \
    } \
    OP(rep_stos_##SZ) { u32 n = c->r[ECX], d = c->r[EDI], st = STEP(SZ); U(SZ) v = (U(SZ))c->r[EAX]; for (u32 k = 0; k < n; k++, d += st) *(t##SZ *)(m + d) = v; c->r[EDI] = d; c->r[ECX] = 0; NEXT; } \
    OP(rep_lods_##SZ) { while (c->r[ECX]) { *(t##SZ *)&c->r[EAX] = *(t##SZ *)(m + c->r[ESI]); c->r[ESI] += STEP(SZ); c->r[ECX]--; } NEXT; } \
    OP(rep_cmps_##SZ) { while (c->r[ECX]) { U(SZ) a = *(t##SZ *)(m + c->r[ESI]), b = *(t##SZ *)(m + c->r[EDI]), r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); c->r[ESI] += STEP(SZ); c->r[EDI] += STEP(SZ); c->r[ECX]--; if ((a == b) != i->n) break; } NEXT; } \
    OP(rep_scas_##SZ) { U(SZ) a = (U(SZ))c->r[EAX]; while (c->r[ECX]) { U(SZ) b = *(t##SZ *)(m + c->r[EDI]), r = (U(SZ))(a - b); FL_SUB(SZ, a, b, r); AF8(SZ); c->r[EDI] += STEP(SZ); c->r[ECX]--; if ((a == b) != i->n) break; } NEXT; }
STR_(8) STR_(16) STR_(32)
#define S3(n) {n##_8, n##_16, n##_32}
static const op_t T_STR[2][5][3] = {{S3(movs), S3(cmps), S3(stos), S3(lods), S3(scas)}, {S3(rep_movs), S3(rep_cmps), S3(rep_stos), S3(rep_lods), S3(rep_scas)}};

/* --- odds and ends ---------------------------------------------------------------------------------------------------- */

OP(op_nop) { NEXT; }
OP(op_cdq) { c->r[EDX] = (u32)((i32)c->r[EAX] >> 31); NEXT; }
OP(op_cwd) { DX = (u16)((i16)AX >> 15); NEXT; }
OP(op_cwde) { c->r[EAX] = (u32)(i32)(i16)c->r[EAX]; NEXT; }
OP(op_cbw) { AX = (u16)(i16)(i8)c->r[EAX]; NEXT; }
OP(op_flag)                                             /* clc, stc, cmc, cld, std */
{
    u32 of = OF, cf = CF;
    switch (i->n) {
    case 0: SET_CO(0u, of); break;
    case 1: SET_CO(1u, of); break;
    case 2: SET_CO((cf ^ 1), of); break;
    case 3: c->df = 0; break;
    default: c->df = 1;
    }
    NEXT;
}
OP(op_sahf) { u32 f = c->r[EAX] >> 8, of = OF; set_szp(c, f); SET_CO((f & 1), of); c->af = f >> 4 & 1; NEXT; }
OP(op_lahf) { ((u8 *)c->r)[1] = (u8)cpu_flags(c); NEXT; }
OP(op_xlat) { *(u8 *)c->r = m[(u32)(c->r[EBX] + (c->r[EAX] & 0xFF))]; NEXT; }
OP(op_cmpxchg8b)
{
    u64_u *e = (u64_u *)(m + EA);
    u64 was = *e, a = (u64)c->r[EDX] << 32 | c->r[EAX];
    u32 f = cpu_flags(c) & ~0x40u;
    if (was == a) { *e = (u64)c->r[ECX] << 32 | c->r[EBX]; f |= 0x40; }
    else { c->r[EAX] = (u32)was; c->r[EDX] = (u32)(was >> 32); }
    cpu_set_flags(c, f);
    NEXT;
}
OP(op_cpuid)                                            /* a Pentium, as the games knew; our hosts ask Windows about SSE2 */
{
    u32 f = c->r[EAX];
    c->r[EAX] = f ? 0x0543 : 1;
    c->r[EBX] = f ? 0 : 0x756E6547; c->r[EDX] = f ? 0x111 : 0x49656E69; c->r[ECX] = f ? 0 : 0x6C65746E;
    NEXT;
}
OP(op_rdtsc) { u64 t = emu_tsc(); c->r[EAX] = (u32)t; c->r[EDX] = (u32)(t >> 32); NEXT; }
OP(op_bcd)
{
    u8 *al = (u8 *)c->r, *ah = al + 1;
    u32 cf = CF, old = *al, v;
    switch (i->n) {
    case 0x27: case 0x2F: {                             /* daa, das */
        int sub = i->n == 0x2F;
        u32 ncf = 0;
        if ((old & 15) > 9 || c->af & 1) { ncf = cf | (sub ? old < 6 : old > 0xF9); *al = (u8)(sub ? old - 6 : old + 6); c->af = 1; } else c->af = 0;
        if (old > 0x99 || cf) { *al = (u8)(sub ? *al - 0x60 : *al + 0x60); ncf = 1; }
        RES(8, *al); SET_CO(ncf, 0u);
        break;
    }
    case 0x37: case 0x3F:                               /* aaa, aas */
        v = (old & 15) > 9 || c->af & 1;
        if (v) { if (i->n == 0x37) AX = (u16)(AX + 0x106); else AX = (u16)(AX - 0x106); }
        c->af = v; *al &= 15; SET_CO(v, 0u);
        break;
    case 0xD4: if (!i->imm) divide_error(c, i); *ah = (u8)(old / i->imm); *al = (u8)(old % i->imm); RES(8, *al); SET_CO(0u, 0u); break;
    default: *al = (u8)(*al + *ah * i->imm); *ah = 0; RES(8, *al); SET_CO(0u, 0u);
    }
    NEXT;
}
OP(op_int3) { (void)m; c->eip = i->eip; emu_fatal(c, "breakpoint"); }

/* --- x87 ---------------------------------------------------------------------------------------------------------------- */

#define ST(n) c->st[(c->top + (u32)(n)) & 7]
#define SETST(n, v) do { u32 k_ = (c->top + (u32)(n)) & 7; c->st[k_] = (v); c->whole[k_] = 0; c->empty[k_] = 0; } while (0)
#define FPUSH(v) do { double v_ = (v); c->top = (c->top - 1) & 7; SETST(0, v_); } while (0)
#define FPOP() do { c->empty[c->top] = 1; c->top = (c->top + 1) & 7; } while (0)

static inline double prec(const CPU *c, double v) { return (c->cw & 0x300) ? v : (double)(float)v; }     /* the precision control */

static double to_int(const CPU *c, double v)
{
    switch (c->cw >> 10 & 3) { case 0: return nearbyint(v); case 1: return floor(v); case 2: return ceil(v); default: return trunc(v); }
}

static i64 st_int(const CPU *c, int bits)
{
    i64 none = bits == 64 ? INT64_MIN : -(1ll << (bits - 1));                   /* what a number that doesn't fit becomes */
    if (c->whole[c->top]) { i64 v = c->si[c->top]; return bits == 64 || (v >= none && v < -none) ? v : none; }
    double v = to_int(c, ST(0)), lim = -(double)none;
    return v >= -lim && v < lim ? (i64)v : none;
}

static double load80(const u8 *p)
{
    u64 f; u16 e;
    memcpy(&f, p, 8); memcpy(&e, p + 8, 2);
    int x = e & 0x7FFF;
    double v = x == 0x7FFF ? (f << 1 ? NAN : INFINITY) : f ? ldexp((double)f, x - 16383 - 63) : 0;
    return e >> 15 ? -v : v;
}

static void store80(u8 *p, double v)
{
    u64 f = 0; u16 e = signbit(v) ? 0x8000 : 0;
    v = fabs(v);
    if (isnan(v)) { f = 0xC000000000000000ull; e |= 0x7FFF; }
    else if (isinf(v)) { f = 1ull << 63; e |= 0x7FFF; }
    else if (v > 0) { int x; double q = frexp(v, &x); f = (u64)ldexp(q, 64); e |= (u16)(x - 1 + 16383); }
    memcpy(p, &f, 8); memcpy(p + 8, &e, 2);
}

static inline double farith(int op, double a, double b)
{
    switch (op) { case 0: return a + b; case 1: return a * b; case 4: return a - b; case 5: return b - a; case 6: return a / b; default: return b / a; }
}

static void fcom(CPU *c, double a, double b)
{
    c->sw &= ~0x4700u;
    c->sw |= a > b ? 0 : a < b ? 0x100 : a == b ? 0x4000 : 0x4500;
}

typedef float __attribute__((aligned(1), may_alias)) f32_u;
typedef double __attribute__((aligned(1), may_alias)) f64_u;
/* D8, DC, DA, DE with memory: an operation with a float, double, 32-bit, or 16-bit integer */
#define FMEM(name, get) \
    OP(fadd_##name) { double v = get; SETST(0, prec(c, ST(0) + v)); NEXT; } \
    OP(fmul_##name) { double v = get; SETST(0, prec(c, ST(0) * v)); NEXT; } \
    OP(far_##name) { double v = get; SETST(0, prec(c, farith(i->n, ST(0), v))); NEXT; } \
    OP(fcom_##name) { double v = get; fcom(c, ST(0), v); if (i->n == 3) FPOP(); NEXT; }
FMEM(f32, (double)*(f32_u *)(m + EA)) FMEM(f64, *(f64_u *)(m + EA)) FMEM(i32, (double)(i32)*(t32 *)(m + EA)) FMEM(i16, (double)(i16)*(t16 *)(m + EA))
#define F8(n) {fadd_##n, fmul_##n, fcom_##n, fcom_##n, far_##n, far_##n, far_##n, far_##n}
static const op_t T_FMEM[4][8] = {F8(f32), F8(i32), F8(f64), F8(i16)};      /* D8, DA, DC, DE */

/* with the stack: D8 (into ST0), DC (into STn), DE (into STn and pop) */
OP(far_0n) { SETST(0, prec(c, farith(i->n, ST(0), ST(i->e)))); NEXT; }
OP(far_n0) { double v = prec(c, farith(i->n, ST(i->e), ST(0))); SETST(i->e, v); if (i->x) FPOP(); NEXT; }
OP(fcom_n) { fcom(c, ST(0), ST(i->e)); for (int k = 0; k < i->n; k++) FPOP(); NEXT; }
OP(fcomi_n) { double a = ST(0), b = ST(i->e); u32 f = a > b ? 0 : a < b ? 1 : a == b ? 0x40 : 0x45; cpu_set_flags(c, (cpu_flags(c) & ~0x8D5u) | f); if (i->n) FPOP(); NEXT; }

OP(fld_f32) { FPUSH((double)*(f32_u *)(m + EA)); NEXT; }
OP(fld_f64) { FPUSH(*(f64_u *)(m + EA)); NEXT; }
OP(fld_f80) { FPUSH(load80(m + EA)); NEXT; }
OP(fst_f32) { *(f32_u *)(m + EA) = (float)ST(0); if (i->n) FPOP(); NEXT; }
OP(fst_f64) { *(f64_u *)(m + EA) = ST(0); if (i->n) FPOP(); NEXT; }
OP(fstp_f80) { store80(m + EA, ST(0)); FPOP(); NEXT; }
OP(fild_16) { FPUSH((double)(i16)*(t16 *)(m + EA)); NEXT; }
OP(fild_32) { FPUSH((double)(i32)*(t32 *)(m + EA)); NEXT; }
OP(fild_64) { i64 v = (i64)*(u64_u *)(m + EA); FPUSH((double)v); c->si[c->top] = v; c->whole[c->top] = 1; NEXT; }
OP(fist_16) { *(t16 *)(m + EA) = (u16)st_int(c, 16); if (i->n) FPOP(); NEXT; }
OP(fist_32) { *(t32 *)(m + EA) = (u32)st_int(c, 32); if (i->n) FPOP(); NEXT; }
OP(fistp_64) { *(u64_u *)(m + EA) = (u64)st_int(c, 64); FPOP(); NEXT; }
OP(op_fbld)
{
    const u8 *p = m + EA;
    double v = 0;
    for (int k = 8; k >= 0; k--) v = v * 100 + (p[k] >> 4) * 10 + (p[k] & 15);
    FPUSH(p[9] >> 7 ? -v : v);
    NEXT;
}
OP(op_fbstp)
{
    u8 *p = m + EA;
    double v = to_int(c, ST(0));
    u64 q = fabs(v) < 1e18 ? (u64)fabs(v) : 0;
    for (int k = 0; k < 9; k++) { p[k] = (u8)(q % 10 | q / 10 % 10 << 4); q /= 100; }
    p[9] = signbit(v) ? 0x80 : 0;
    FPOP();
    NEXT;
}
static void copy_st(CPU *c, u32 to, u32 from)
{
    c->st[to] = c->st[from]; c->si[to] = c->si[from]; c->whole[to] = c->whole[from]; c->empty[to] = 0;
}
OP(fld_n) { u32 s = (c->top + i->e) & 7; c->top = (c->top - 1) & 7; copy_st(c, c->top, s); NEXT; }
OP(fst_n) { copy_st(c, (c->top + i->e) & 7, c->top); if (i->n) FPOP(); NEXT; }
OP(op_fxch)
{
    u32 a = c->top, b = (c->top + i->e) & 7;
    double v = c->st[a]; i64 w = c->si[a]; u8 h = c->whole[a];
    c->st[a] = c->st[b]; c->si[a] = c->si[b]; c->whole[a] = c->whole[b];
    c->st[b] = v; c->si[b] = w; c->whole[b] = h;
    NEXT;
}
OP(op_ffree) { c->empty[(c->top + i->e) & 7] = 1; if (i->n) c->top = (c->top + 1) & 7; NEXT; }
static u32 fsw(const CPU *c) { return (c->sw & ~0x3800u) | c->top << 11; }
OP(fnstsw_ax) { AX = (u16)fsw(c); NEXT; }
OP(fnstsw_m) { *(t16 *)(m + EA) = (u16)fsw(c); NEXT; }
OP(op_fnstcw) { *(t16 *)(m + EA) = (u16)c->cw; NEXT; }
OP(op_fldcw) { c->cw = *(t16 *)(m + EA) | 0x40; NEXT; }
static void fninit(CPU *c) { c->cw = 0x37F; c->sw = 0; c->top = 0; memset(c->empty, 1, 8); memset(c->whole, 0, 8); }
OP(op_fninit) { fninit(c); NEXT; }
OP(op_fnclex) { c->sw &= 0x7F00; NEXT; }
static void store_env(const CPU *c, t32 *p)
{
    u32 tag = 0;
    for (int k = 0; k < 8; k++) tag |= (u32)(c->empty[k] ? 3 : c->st[k] == 0 ? 1 : isfinite(c->st[k]) ? 0 : 2) << 2 * k;
    p[0] = 0xFFFF0000u | c->cw; p[1] = 0xFFFF0000u | fsw(c); p[2] = 0xFFFF0000u | tag;
    p[3] = p[4] = p[5] = p[6] = 0;
}
static void load_env(CPU *c, const t32 *p)
{
    c->cw = p[0] & 0xFFFF; c->sw = p[1] & 0xFFFF; c->top = c->sw >> 11 & 7;
    for (int k = 0; k < 8; k++) c->empty[k] = (p[2] >> 2 * k & 3) == 3;
}
OP(op_fnstenv) { store_env(c, (t32 *)(m + EA)); c->cw |= 0x3F; NEXT; }
OP(op_fldenv) { load_env(c, (t32 *)(m + EA)); NEXT; }
OP(op_fnsave) { u8 *p = m + EA; store_env(c, (t32 *)p); for (u32 k = 0; k < 8; k++) store80(p + 28 + 10 * k, ST(k)); fninit(c); NEXT; }
OP(op_frstor)
{
    const u8 *p = m + EA;
    load_env(c, (const t32 *)p);
    for (u32 k = 0; k < 8; k++) { u32 w = (c->top + k) & 7; c->st[w] = load80(p + 28 + 10 * k); c->whole[w] = 0; }
    NEXT;
}
OP(f_misc)                                              /* D9 E0 to FF */
{
    double a = ST(0), b;
    switch (i->n) {
    case 0xE0: SETST(0, -a); break;
    case 0xE1: SETST(0, fabs(a)); break;
    case 0xE4: fcom(c, a, 0); break;
    case 0xE5: {                                        /* fxam */
        u32 f = signbit(a) ? 0x200 : 0;
        f |= c->empty[c->top] ? 0x4100 : isnan(a) ? 0x100 : isinf(a) ? 0x500 : a == 0 ? 0x4000 : 0x400;
        c->sw = (c->sw & ~0x4700u) | f;
        break;
    }
    case 0xE8: FPUSH(1.0); break;
    case 0xE9: FPUSH(3.32192809488736234787); break;
    case 0xEA: FPUSH(1.44269504088896340736); break;
    case 0xEB: FPUSH(3.14159265358979323846); break;
    case 0xEC: FPUSH(0.30102999566398119521); break;
    case 0xED: FPUSH(0.69314718055994530942); break;
    case 0xEE: FPUSH(0.0); break;
    case 0xF0: SETST(0, expm1(a * 0.69314718055994530942)); break;                          /* f2xm1 */
    case 0xF1: b = ST(1) * log2(a); FPOP(); SETST(0, b); break;                             /* fyl2x */
    case 0xF2: SETST(0, tan(a)); FPUSH(1.0); c->sw &= ~0x400u; break;
    case 0xF3: b = atan2(ST(1), a); FPOP(); SETST(0, b); break;
    case 0xF4: {                                        /* fxtract */
        int x = 0;
        double f = frexp(a, &x);
        SETST(0, a == 0 ? -INFINITY : x - 1);
        FPUSH(a == 0 ? a : f * 2);
        break;
    }
    case 0xF5: case 0xF8: {                             /* fprem1, fprem: all of it at once */
        u32 q = 0;
        b = ST(1);
        double r = i->n == 0xF8 ? fmod(a, b) : remainder(a, b);
        if (isfinite(a) && b != 0 && isfinite(b)) q = (u32)nearbyint(fmod(fabs((a - r) / b), 8.0)) & 7;
        SETST(0, r);
        c->sw = (c->sw & ~0x4700u) | (q & 1) << 9 | (q >> 1 & 1) << 14 | (q >> 2 & 1) << 8;
        break;
    }
    case 0xF6: c->top = (c->top - 1) & 7; break;
    case 0xF7: c->top = (c->top + 1) & 7; break;
    case 0xF9: b = ST(1) * (log1p(a) * 1.44269504088896340736); FPOP(); SETST(0, b); break;
    case 0xFA: SETST(0, prec(c, sqrt(a))); break;
    case 0xFB: SETST(0, sin(a)); b = cos(a); FPUSH(b); c->sw &= ~0x400u; break;
    case 0xFC: if (!c->whole[c->top]) SETST(0, to_int(c, a)); break;
    case 0xFD: b = trunc(ST(1)); SETST(0, ldexp(a, b > 40000 ? 40000 : b < -40000 ? -40000 : (int)b)); break;
    case 0xFE: SETST(0, sin(a)); c->sw &= ~0x400u; break;
    case 0xFF: SETST(0, cos(a)); c->sw &= ~0x400u; break;
    default: op_bad(c, i, m); return;
    }
    NEXT;
}

/* --- decoding ------------------------------------------------------------------------------------------------------------ */

typedef struct dec { u32 p; int w, seg; int mod, reg, rm; } dec;    /* w: 0 byte, 1 word, 2 dword */

static u32 b8(dec *d) { return g_mem[d->p++]; }
static u32 b16(dec *d) { u32 v = *(t16 *)(g_mem + d->p); d->p += 2; return v; }
static u32 b32(dec *d) { u32 v = *(t32 *)(g_mem + d->p); d->p += 4; return v; }
static u32 s8(dec *d) { return (u32)(i32)(i8)b8(d); }
static u8 ro(int reg, int w) { return (u8)(w ? reg * 4 : (reg & 3) * 4 + (reg >> 2)); }     /* register to byte offset */

/* ModR/M: the operand in registers (E) into e, or its address into b, x, sh, disp; the register operand into d */
static int modrm(dec *d, insn *k, int we, int wg)
{
    u32 v = b8(d);
    d->mod = (int)(v >> 6); d->reg = v >> 3 & 7; d->rm = v & 7;
    k->d = ro(d->reg, wg);
    if (d->mod == 3) { k->e = ro(d->rm, we); return 0; }
    k->b = (u8)d->rm;
    if (d->rm == 4) {
        u32 s = b8(d);
        k->b = s & 7;
        if ((s >> 3 & 7) != 4) { k->x = s >> 3 & 7; k->sh = (u8)(s >> 6); }
        if ((s & 7) == 5 && d->mod == 0) { k->b = R_ZERO; k->disp = b32(d); }
    } else if (d->rm == 5 && d->mod == 0) { k->b = R_ZERO; k->disp = b32(d); }
    if (d->mod == 1) k->disp += s8(d);
    if (d->mod == 2) k->disp += b32(d);
    if (d->seg) {
        if (k->b == R_ZERO) k->b = R_FS;
        else if (k->x == R_ZERO) k->x = R_FS;
        else k->fn = op_bad;
    }
    return 1;
}

#include "sse.h"

static u64 g_decoded;
u64 cpu_count(void) { return g_decoded; }

/* one instruction at D->p into K; 1 = the block ends with it, 2 = and nothing can follow */
static int decode(dec *d, insn *k)
{
    u32 start = d->p;
    int rep = -1, mem, op;
    memset(k, 0, sizeof *k);
    k->x = R_ZERO; k->b = R_ZERO;
    k->eip = start;
    d->w = 2; d->seg = 0;
    for (;;) {
        op = (int)b8(d);
        if (op == 0x66) d->w = 1;
        else if (op == 0x64) d->seg = 1;
        else if (op == 0x26 || op == 0x2E || op == 0x36 || op == 0x3E || op == 0xF0) { }
        else if (op == 0xF2) rep = 0;
        else if (op == 0xF3) rep = 1;
        else break;
    }
    int w = d->w, wb = op & 1 ? w : 0;                  /* most operations: an even opcode is the byte form */
#define IMM(W) ((W) == 0 ? b8(d) : (W) == 1 ? b16(d) : b32(d))
#define FN(f) do { op_t f_ = (f); if (!k->fn) k->fn = f_; } while (0)
    if (op < 0x40 && (op & 7) < 6) {
        int a = op >> 3;
        if ((op & 7) < 4) { mem = modrm(d, k, wb, wb); FN(T_ALU[a][op & 2 ? F_GE : F_EG][mem][wb]); }
        else { k->imm = IMM(wb); FN(T_ALU[a][F_EI][0][wb]); }
        return 0;
    }
    switch (op) {
    case 0x06: case 0x0E: case 0x16: case 0x1E: k->imm = op == 0x0E ? 0x23 : 0x2B; FN(push_i); break;   /* push a segment register */
    case 0x07: case 0x17: case 0x1F: k->b = ESP; k->d = ro(ESP, 2); k->disp = 4; FN(lea32); break;      /* pop one: ignored */
    case 0x27: case 0x2F: case 0x37: case 0x3F: k->n = (u8)op; FN(op_bcd); break;
    case 0xD4: case 0xD5: k->n = (u8)op; k->imm = b8(d); FN(op_bcd); break;
    case 0x40 ... 0x47: k->e = ro(op & 7, w); FN(T_INC[0][w]); break;
    case 0x48 ... 0x4F: k->e = ro(op & 7, w); FN(T_DEC[0][w]); break;
    case 0x50 ... 0x57: k->e = ro(op & 7, 2); FN(w == 1 ? push16 : push_r); break;
    case 0x58 ... 0x5F: k->e = ro(op & 7, 2); FN(w == 1 ? pop16 : pop_r); break;
    case 0x60: FN(op_pushad); break;
    case 0x61: FN(op_popad); break;
    case 0x68: k->imm = IMM(w); k->n = 1; FN(w == 1 ? push16 : push_i); break;
    case 0x6A: k->imm = s8(d); k->n = 1; FN(w == 1 ? push16 : push_i); break;
    case 0x69: case 0x6B:
        mem = modrm(d, k, w, w);
        k->imm = op == 0x6B ? s8(d) : IMM(w);
        FN(w == 1 ? (mem ? imuli_m16 : imuli_r16) : mem ? imuli_m32 : imuli_r32);
        break;
    case 0x70 ... 0x7F: k->disp = s8(d); goto jcc;
    case 0x80: case 0x81: case 0x83:
        mem = modrm(d, k, wb, wb);
        k->imm = op == 0x83 ? s8(d) : IMM(wb);
        FN(T_ALU[d->reg][F_EI][mem][wb]);
        break;
    case 0x84: case 0x85: mem = modrm(d, k, wb, wb); FN(T_ALU[8][F_EG][mem][wb]); break;
    case 0x86: case 0x87: mem = modrm(d, k, wb, wb); FN(T_XCHG[mem][wb]); break;
    case 0x88: case 0x89: mem = modrm(d, k, wb, wb); FN(T_MOV_EG[mem][wb]); break;
    case 0x8A: case 0x8B: mem = modrm(d, k, wb, wb); FN(T_MOV_GE[mem][wb]); break;
    case 0x8C:                                          /* a segment register */
        mem = modrm(d, k, 2, 2);
        k->imm = d->reg == 1 ? 0x23 : d->reg == 4 ? 0x53 : d->reg == 5 ? 0 : 0x2B;
        FN(T_MOV_EI[mem][mem ? 1 : w]);
        break;
    case 0x8D: if (!modrm(d, k, 2, 2) || d->seg) goto bad; FN(w == 1 ? lea16 : lea32); break;
    case 0x8E: modrm(d, k, 2, 2); FN(op_nop); break;
    case 0x8F: if (w == 1) goto bad; mem = modrm(d, k, 2, 2); FN(mem ? pop_m : pop_r); break;
    case 0x90: case 0x9B: FN(op_nop); break;
    case 0x91 ... 0x97: k->d = ro(op & 7, 2); FN(T_XCHG[0][w]); break;
    case 0x98: FN(w == 1 ? op_cbw : op_cwde); break;
    case 0x99: FN(w == 1 ? op_cwd : op_cdq); break;
    case 0x9C: FN(op_pushfd); break;
    case 0x9D: FN(op_popfd); break;
    case 0x9E: FN(op_sahf); break;
    case 0x9F: FN(op_lahf); break;
    case 0xA0 ... 0xA3: k->disp = b32(d); if (d->seg) k->b = R_FS; FN(op & 2 ? T_MOV_EG[1][wb] : T_MOV_GE[1][wb]); break;
    case 0xA4: case 0xA5: FN(T_STR[rep >= 0][0][wb]); break;
    case 0xA6: case 0xA7: k->n = (u8)rep; FN(T_STR[rep >= 0][1][wb]); break;
    case 0xA8: case 0xA9: k->imm = IMM(wb); FN(T_ALU[8][F_EI][0][wb]); break;
    case 0xAA: case 0xAB: FN(T_STR[rep >= 0][2][wb]); break;
    case 0xAC: case 0xAD: FN(T_STR[rep >= 0][3][wb]); break;
    case 0xAE: case 0xAF: k->n = (u8)rep; FN(T_STR[rep >= 0][4][wb]); break;
    case 0xB0 ... 0xB7: k->e = ro(op & 7, 0); k->imm = b8(d); FN(mov_EI_r8); break;
    case 0xB8 ... 0xBF: k->e = ro(op & 7, w); k->imm = IMM(w); FN(T_MOV_EI[0][w]); break;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        mem = modrm(d, k, wb, wb);
        k->n = (u8)d->reg;
        if (op == 0xD2 || op == 0xD3) { FN(T_SHC[mem][wb]); break; }
        k->imm = (op < 0xD0 ? b8(d) : 1) & 31;
        if (!mem && wb == 2 && k->imm && d->reg >= 4) FN(d->reg == 5 ? shr_i32 : d->reg == 7 ? sar_i32 : shl_i32);
        else FN(T_SHI[mem][wb]);
        break;
    case 0xC2: k->imm = b16(d); FN(op_ret); return 2;
    case 0xC3: FN(op_ret); return 2;
    case 0xC6: case 0xC7: mem = modrm(d, k, wb, wb); k->imm = IMM(wb); FN(T_MOV_EI[mem][wb]); break;
    case 0xC8: k->imm = b16(d); if (b8(d)) goto bad; FN(op_enter); break;
    case 0xC9: FN(op_leave); break;
    case 0xCC: FN(op_int3); return 2;
    case 0xD7: FN(op_xlat); break;
    case 0xE0: case 0xE1: case 0xE2: k->n = (u8)(op - 0xE0); k->disp = s8(d); k->disp += d->p; FN(op_loop); return 1;
    case 0xE3: k->disp = s8(d); k->disp += d->p; FN(op_jecxz); return 1;
    case 0xE8: k->disp = b32(d); k->disp += d->p; k->imm = d->p; FN(op_call); return 2;
    case 0xE9: k->disp = b32(d); k->disp += d->p; FN(k->disp <= start ? op_jmp_back : op_goto); return 2;
    case 0xEB: k->disp = s8(d); k->disp += d->p; FN(k->disp <= start ? op_jmp_back : op_goto); return 2;
    case 0xF5: k->n = 2; FN(op_flag); break;
    case 0xF8: case 0xF9: k->n = op & 1; FN(op_flag); break;
    case 0xFC: case 0xFD: k->n = (u8)(3 + (op & 1)); FN(op_flag); break;
    case 0xF6: case 0xF7:
        mem = modrm(d, k, wb, wb);
        switch (d->reg) {
        case 0: case 1: k->imm = IMM(wb); FN(T_ALU[8][F_EI][mem][wb]); break;
        case 2: FN(T_NOT[mem][wb]); break;
        case 3: FN(T_NEG[mem][wb]); break;
        case 4: FN(T_MUL[mem][wb]); break;
        case 5: FN(T_IMUL[mem][wb]); break;
        case 6: FN(T_DIV[mem][wb]); break;
        default: FN(T_IDIV[mem][wb]);
        }
        break;
    case 0xFE: mem = modrm(d, k, 0, 0); if (d->reg > 1) goto bad; FN(d->reg ? T_DEC[mem][0] : T_INC[mem][0]); break;
    case 0xFF:
        mem = modrm(d, k, w, w);
        if (d->reg > 1 && w == 1) goto bad;
        switch (d->reg) {
        case 0: FN(T_INC[mem][w]); break;
        case 1: FN(T_DEC[mem][w]); break;
        case 2: k->imm = d->p; FN(mem ? callE_m : callE_r); return 2;
        case 4: FN(mem ? jmpE_m : jmpE_r); return 2;
        case 6: FN(mem ? push_m : push_r); break;
        default: goto bad;
        }
        break;
    case 0xD8 ... 0xDF: {
        mem = modrm(d, k, 2, 2);
        int g = op & 7, r = d->reg, full = 0xC0 | r << 3 | d->rm;
        if (mem) {
            if (!(g & 1)) { k->n = (u8)r; FN(T_FMEM[g >> 1][r]); break; }
            k->n = r == 3;
            switch (g << 4 | r) {
            case 0x10: FN(fld_f32); break;
            case 0x12: case 0x13: FN(fst_f32); break;
            case 0x14: FN(op_fldenv); break;
            case 0x15: FN(op_fldcw); break;
            case 0x16: FN(op_fnstenv); break;
            case 0x17: FN(op_fnstcw); break;
            case 0x30: FN(fild_32); break;
            case 0x32: case 0x33: FN(fist_32); break;
            case 0x35: FN(fld_f80); break;
            case 0x37: FN(fstp_f80); break;
            case 0x50: FN(fld_f64); break;
            case 0x52: case 0x53: FN(fst_f64); break;
            case 0x54: FN(op_frstor); break;
            case 0x56: FN(op_fnsave); break;
            case 0x57: FN(fnstsw_m); break;
            case 0x70: FN(fild_16); break;
            case 0x72: case 0x73: FN(fist_16); break;
            case 0x74: FN(op_fbld); break;
            case 0x75: FN(fild_64); break;
            case 0x76: FN(op_fbstp); break;
            case 0x77: FN(fistp_64); break;
            default: goto bad;
            }
            break;
        }
        k->e = (u8)d->rm; k->n = (u8)r;
        switch (g) {
        case 0: if (r == 2 || r == 3) { k->n = r == 3; FN(fcom_n); } else FN(far_0n); break;
        case 1:
            if (r == 0) FN(fld_n);
            else if (r == 1) FN(op_fxch);
            else if (full == 0xD0) FN(op_nop);
            else if (r == 3) { k->n = 1; FN(fst_n); }
            else { k->n = (u8)full; FN(f_misc); }
            break;
        case 2: if (full != 0xE9) goto bad; k->e = 1; k->n = 2; FN(fcom_n); break;
        case 3:
            if (full == 0xE2) FN(op_fnclex);
            else if (full == 0xE3) FN(op_fninit);
            else if (full == 0xE0 || full == 0xE1 || full == 0xE4) FN(op_nop);
            else if (r == 5 || r == 6) { k->n = 0; FN(fcomi_n); }
            else goto bad;
            break;
        case 4: case 6:                                 /* into STn: subtract and divide are numbered the other way round here */
            k->x = g == 6;
            if (r == 2 || (r == 3 && g == 4)) { k->n = r == 3 || g == 6; FN(fcom_n); }
            else if (r == 3) { k->n = 2; FN(fcom_n); }
            else { k->n = (u8)(r >= 4 ? r ^ 1 : r); FN(far_n0); }
            break;
        case 5:
            if (r == 0) { k->n = 0; FN(op_ffree); }
            else if (r == 2 || r == 3) { k->n = r == 3; FN(fst_n); }
            else if (r == 4 || r == 5) { k->n = r == 5; FN(fcom_n); }
            else goto bad;
            break;
        default:
            if (full == 0xE0) FN(fnstsw_ax);
            else if (r == 5 || r == 6) { k->n = 1; FN(fcomi_n); }
            else if (r == 0) { k->n = 1; FN(op_ffree); }
            else goto bad;
        }
        break;
    }
    case 0x0F:
        op = (int)b8(d);
        wb = op & 1 ? w : 0;
        switch (op) {
        case 0x1F: modrm(d, k, 2, 2); FN(op_nop); break;
        case 0x31: FN(op_rdtsc); break;
        case 0x80 ... 0x8F: k->disp = b32(d); goto jcc;
        case 0x90 ... 0x9F: mem = modrm(d, k, 0, 0); k->n = op & 15; FN(mem ? setcc_m : setcc_r); break;
        case 0xA2: FN(op_cpuid); break;
        case 0xA0: k->imm = 0x53; FN(push_i); break;
        case 0xA8: k->imm = 0; FN(push_i); break;
        case 0xA1: case 0xA9: k->b = ESP; k->d = ro(ESP, 2); k->disp = 4; FN(lea32); break;
        case 0xA3: case 0xAB: case 0xB3: case 0xBB:
            mem = modrm(d, k, w, w);
            k->n = op >> 3 & 3;
            if (!mem) k->x = 0;
            FN(mem ? (w == 1 ? btg_m16 : btg_m32) : w == 1 ? bt_r16 : bt_r32);
            break;
        case 0xBA:
            mem = modrm(d, k, w, w);
            k->imm = b8(d);
            if (d->reg < 4) goto bad;
            k->n = d->reg & 3;
            if (!mem) k->x = 1;
            FN(mem ? (w == 1 ? bti_m16 : bti_m32) : w == 1 ? bt_r16 : bt_r32);
            break;
        case 0xA4: case 0xAC: mem = modrm(d, k, w, w); k->imm = b8(d); k->n = op == 0xAC; FN(T_SHD[mem][w]); break;
        case 0xA5: case 0xAD: mem = modrm(d, k, w, w); k->n = (u8)(2 | (op == 0xAD)); FN(T_SHD[mem][w]); break;
        case 0xAF: mem = modrm(d, k, w, w); FN(w == 1 ? (mem ? imulg_m16 : imulg_r16) : mem ? imulg_m32 : imulg_r32); break;
        case 0xB0: case 0xB1: mem = modrm(d, k, wb, wb); FN(T_CMPXCHG[mem][wb]); break;
        case 0xC0: case 0xC1: mem = modrm(d, k, wb, wb); FN(T_XADD[mem][wb]); break;
        case 0xB6: mem = modrm(d, k, 0, w); FN(w == 1 ? (mem ? movzx_16_m8 : movzx_16_r8) : mem ? movzx_32_m8 : movzx_32_r8); break;
        case 0xB7: mem = modrm(d, k, 1, w); FN(w == 1 ? (mem ? movzx_16_m16 : movzx_16_r16) : mem ? movzx_32_m16 : movzx_32_r16); break;
        case 0xBE: mem = modrm(d, k, 0, w); FN(w == 1 ? (mem ? movsx_16_m8 : movsx_16_r8) : mem ? movsx_32_m8 : movsx_32_r8); break;
        case 0xBF: mem = modrm(d, k, 1, w); FN(w == 1 ? (mem ? movsx_16_m16 : movsx_16_r16) : mem ? movsx_32_m16 : movsx_32_r16); break;
        case 0xBC: case 0xBD:
            if (rep == 1) goto bad;                     /* tzcnt, lzcnt */
            mem = modrm(d, k, w, w);
            if (op == 0xBC) FN(w == 1 ? (mem ? bsf_m16 : bsf_r16) : mem ? bsf_m32 : bsf_r32);
            else FN(w == 1 ? (mem ? bsr_m16 : bsr_r16) : mem ? bsr_m32 : bsr_r32);
            break;
        case 0xC7: mem = modrm(d, k, 2, 2); if (!mem || d->reg != 1) goto bad; FN(op_cmpxchg8b); break;
        case 0xC8 ... 0xCF: k->e = ro(op & 7, 2); FN(op_bswap); break;
        case 0x18: modrm(d, k, 2, 2); FN(op_nop); break;        /* prefetch */
        case 0x40 ... 0x4F: mem = modrm(d, k, w, w); k->n = op & 15; FN(w == 1 ? (mem ? cmov_m16 : cmov_r16) : mem ? cmov_m32 : cmov_r32); break;
        default: if (!sse(d, k, op, rep)) goto bad;
        }
        break;
    default: goto bad;
    }
    return 0;
jcc:
    k->disp += d->p;
    FN(T_JCC[k->disp <= start][op & 15]);
    k->n = (op & 15) | 0x80;                            /* for pair */
    return 0;
bad:
    k->fn = op_bad;
    return 2;
}

/* a compare before a jump becomes one handler; the jump stays after it, for its target */
static void pair(insn *a, const insn *j)
{
    if (!(j->n & 0x80) || (j->fn != T_JCC[0][j->n & 15] && j->fn != T_JCC[1][j->n & 15])) return;
    static const struct { op_t fn; int test, form; } F[] = {
        {cmp_EG_r32, 0, 0}, {cmp_EI_r32, 0, 1}, {cmp_GE_m32, 0, 2}, {cmp_EI_m32, 0, 3}, {test_EG_r32, 1, 0}, {test_EI_r32, 1, 1}, {test_EI_m32, 1, 3}};
    if (a->fn == cmp_GE_r32) { u8 t = a->d; a->d = a->e; a->e = t; a->fn = cmp_EG_r32; }
    for (size_t k = 0; k < sizeof F / sizeof F[0]; k++)
        if (a->fn == F[k].fn) {
            op_t f = T_FUSE[F[k].test][j->n & 15][F[k].form];
            if (f) a->fn = f;
            return;
        }
}

/* decoded code is never freed, as a thread may be inside it; a flush only makes all of it look itself up again */
#define ARENA 32768
#define MAXB 96                                         /* instructions in a block */
static insn *g_arena;
static u32 g_used;
static struct old { insn *a; u32 n; struct old *next; } *g_old;

static u8 g_changes[1 << 20];                           /* pages that have been written to since they were decoded */
#define MAXV 240                                        /* bytes of code in a block there */
static u8 *g_copy;
static u32 g_copied;
OP(op_verify);

/* does K store to memory in an ordinary way? */
static int stores(const insn *k)
{
    const op_t f = k->fn;
    for (int s = 0; s < 3; s++) if (f == T_MOV_EG[1][s] || f == T_MOV_EI[1][s]) return 1;
    return 0;
}

/* decode from EIP on into K, at most MAX instructions; V: the block's op_verify.  Returns how many were made */
static int block(u32 eip, insn *k, int max, insn *v)
{
    dec d = {.p = eip};
    int end = 0, n = 0;
    while (!end && n < max) {
        end = decode(&d, k);
        if (n) pair(k - 1, k);
        k++; n++; g_decoded++;
        if (v && !end && stores(k - 1)) break;
    }
    u32 last = d.p - 1;
    if (end != 2) {                                     /* on to what follows */
        memset(k, 0, sizeof *k);
        k->eip = k->disp = d.p;
        k->fn = op_goto;
        n++;
    }
    if (v) { v->imm = d.p - eip; memcpy(v->t, g_mem + eip, v->imm); }
    for (u32 p = eip >> 12; p <= last >> 12; p++) if (!g_changes[p]) mem_watch(p);
    return n;
}

OP(op_verify)
{
    if (UNLIKELY(memcmp(m + i->eip, i->t, i->imm))) {   /* decode it again, in its place if it still fits */
        static insn tmp[MAXV / 15 + 2];
        insn v = *i, *to = (insn *)i + 1;
        int n = block(i->eip, tmp, MAXV / 15, &v);
        if (n == i->n) { memcpy(to, tmp, (size_t)n * sizeof *to); ((insn *)i)->imm = v.imm; }
        else { if (g_page[i->eip >> 12]) g_page[i->eip >> 12][i->eip & 4095] = NULL; ((insn *)i)->fn = op_resync; GO(i); }
    }
    NEXT;
}

void cpu_written(u32 page)
{
    if (g_changes[page]) return;
    g_changes[page] = 1;
    for (u32 k = 0; k < g_used; k++) if ((g_arena[k].eip >> 12) == page || (g_arena[k].eip + 15) >> 12 == page) g_arena[k].fn = op_resync;
    for (struct old *o = g_old; o; o = o->next) for (u32 k = 0; k < o->n; k++) if (o->a[k].eip >> 12 == page || (o->a[k].eip + 15) >> 12 == page) o->a[k].fn = op_resync;
    /* blocks that run into this page from the one before are found by their own addresses there */
    if (g_page[page]) memset(g_page[page], 0, 4096 * sizeof(insn *));
}

static insn *translate(u32 eip)
{
    if (!g_arena || g_used + MAXB + 2 > ARENA) {
        if (g_arena) {
            struct old *o = malloc(sizeof *o);
            if (!o) emu_fatal(NULL, "out of memory");
            o->a = g_arena; o->n = g_used; o->next = g_old;
            g_old = o;
        }
        g_arena = calloc(ARENA, sizeof *g_arena);
        g_used = 0;
        if (!g_arena) emu_fatal(NULL, "out of memory");
    }
    insn *first = g_arena + g_used;
    insn ***page = &g_page[eip >> 12];
    if (!*page && !(*page = calloc(4096, sizeof(insn *)))) emu_fatal(NULL, "out of memory");
    (*page)[eip & 4095] = first;
    if (eip >= EXIT_AT && eip < API_BASE + 0x100000) {
        memset(first, 0, sizeof *first);
        first->eip = eip;
        first->fn = eip == EXIT_AT ? op_exit : eip >= API_BASE && !(eip & 15) ? op_api : op_bad;
        first->imm = (eip - API_BASE) >> 4;
        g_used++;
        return first;
    }
    if (g_changes[eip >> 12] || g_changes[(eip + 15) >> 12]) {
        u32 room = MAXV + 8;
        if (!g_copy || g_copied + room > 65536) { g_copy = malloc(65536); g_copied = 0; if (!g_copy) emu_fatal(NULL, "out of memory"); }
        first->eip = eip;
        first->fn = op_verify;
        first->t = (insn *)(void *)(g_copy + g_copied);
        g_copied += room;
        u32 n = (u32)block(eip, first + 1, MAXV / 15, first);
        first->n = (u8)n;
        g_used += 1 + n;
        return first;
    }
    g_used += (u32)block(eip, first, MAXB, NULL);
    return first;
}

void cpu_flush(u32 at, u32 n)
{
    int any = 0;
    for (u64 p = at >> 12; p <= ((u64)at + n) >> 12 && p < 1 << 20; p++) any |= g_page[p] != NULL;
    if (!any) return;
    for (u32 k = 0; k < g_used; k++) g_arena[k].fn = op_resync;
    for (struct old *o = g_old; o; o = o->next) { for (u32 k = 0; k < o->n; k++) o->a[k].fn = op_resync; o->n = 0; }
    for (u32 p = 0; p < 1 << 20; p++) if (g_page[p]) memset(g_page[p], 0, 4096 * sizeof(insn *));
}

u32 cpu_where(const void *p)
{
    const insn *i = p;
    if (g_arena && i >= g_arena && i < g_arena + g_used) return i->eip;
    for (struct old *o = g_old; o; o = o->next) if (i >= o->a && i < o->a + o->n) return i->eip;
    return 0;
}

/* --- in and out ------------------------------------------------------------------------------------------------------------- */

void cpu_init(CPU *c)
{
    memset(c, 0, sizeof *c);
    c->fr = 1;
    c->mxcsr = 0x1F80;
    fninit(c);
}

u32 guest_call(CPU *c, u32 fn, int nargs, const u32 *args)
{
    u32 keep[8], eip = c->eip;
    u8 *m = g_mem;
    memcpy(keep, c->r, sizeof keep);
    c->r[ESP] = (c->r[ESP] - 64) & ~15u;
    for (int k = nargs - 1; k >= 0; k--) PUSH(args[k]);
    PUSH(EXIT_AT);
    c->depth++;
    const insn *i = find(fn);
    i->fn(c, i, m);
    c->depth--;
    u32 r = c->r[EAX];
    memcpy(c->r, keep, sizeof keep);
    c->eip = eip;
    return r;
}

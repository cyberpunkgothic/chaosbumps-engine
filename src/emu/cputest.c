/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Checks cpu.c against a real processor: random instructions are run on both, and the registers, flags, and memory
 * afterwards compared.  A 32-bit Linux program, so that the same code at the same address can do both:
 *   zig cc -target x86-linux-musl -static -O2 -fno-strict-aliasing src/emu/cputest.c -lm
 *   cputest [SEED [COUNT]]
 * What the manuals leave undefined (some flags after some instructions) isn't compared or used. */
#include "cpu.c"

#include <signal.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <unistd.h>

#define DATA 0x20000000u                                /* 4 KB that instructions work on */
#define STACK 0x20100000u
#define KEEP 0x20200000u                                /* for fnsave; not compared */
#define CODE 0x21000000u
#define CODE_N 0x10000000u
#define NDATA 4096
#define NSTACK 1024

static u32 g_seed;
static u32 rnd(u32 n) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return (u32)(((u64)(g_seed * 0x9E3779B1u) * n) >> 32); }
static u32 rnd32(void)                                  /* often something near an edge */
{
    static const u32 E[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFF80, 0xFFFF8000};
    return rnd(3) ? rnd(65536) << 16 | rnd(65536) : E[rnd(16)];
}

/* --- the real processor ------------------------------------------------------------------------------------------ */

u32 n_regs[8], n_flags, n_host, n_to;
u8 n_fpu[108];
void native_run(void);
void native_back(void);
__asm__(".text\n.globl native_run\nnative_run:\n pushal\n pushfl\n movl %esp, n_host\n frstor n_fpu\n movl n_regs+16, %esp\n"
        " pushl n_flags\n popfl\n movl n_regs, %eax\n movl n_regs+4, %ecx\n movl n_regs+8, %edx\n movl n_regs+12, %ebx\n"
        " movl n_regs+20, %ebp\n movl n_regs+24, %esi\n movl n_regs+28, %edi\n jmp *n_to\n"
        ".globl native_back\nnative_back:\n movl %eax, n_regs\n movl %ecx, n_regs+4\n movl %edx, n_regs+8\n movl %ebx, n_regs+12\n"
        " movl %esp, n_regs+16\n movl %ebp, n_regs+20\n movl %esi, n_regs+24\n movl %edi, n_regs+28\n movl n_host, %esp\n"
        " pushfl\n popl n_flags\n cld\n fninit\n popfl\n popal\n ret\n");

/* --- making instructions ------------------------------------------------------------------------------------------- */

enum { C = 1, P = 4, A = 0x10, Z = 0x40, N = 0x80, D = 0x400, O = 0x800, ALL = C | P | A | Z | N | O };
static u32 g_p, g_start, g_undef, g_init[8];
static int g_fresh, g_w, g_depth;                       /* registers as at the start; operand size; x87 stack */

static void e1(u32 v) { *(u8 *)(uintptr_t)g_p = (u8)v; g_p++; }
static void e2(u32 v) { e1(v); e1(v >> 8); }
static void e4(u32 v) { e2(v); e2(v >> 16); }
static void es(const char *hex) { unsigned v; int n; while (sscanf(hex, "%x%n", &v, &n) == 1) { e1(v); hex += n; } }
static void eimm(int w, u32 v) { if (w == 0) e1(v); else if (w == 1) e2(v); else e4(v); }
static void flags(u32 def, u32 undef) { g_undef = (g_undef & ~def) | undef; }
static u32 at(void) { return DATA + 64 + rnd(NDATA - 256); }
static int reg(void) { int r; do r = (int)rnd(8); while (r == ESP); return r; }

static void mem(int r)                                  /* a memory operand somewhere in the data */
{
    u32 a = at();
    if (!g_fresh || !rnd(4)) { e1((u32)r << 3 | 5); e4(a); return; }
    int b = (int)rnd(8), x = (int)rnd(8), s = (int)rnd(4), base = b;
    if (b >= 5 && rnd(2)) {                             /* EBP, ESI, EDI point into the data */
        int m = b == 5 ? 1 : (int)rnd(2);
        e1((u32)(m << 6 | r << 3 | b));
        if (m) e1(rnd(256));
        return;
    }
    u32 d = a - g_init[b] - (x == 4 ? 0 : g_init[x] << s);
    if (b != 4 && rnd(2)) { e1((u32)(2 << 6 | r << 3 | b)); e4(a - g_init[b]); return; }
    if (b == 5 && rnd(2)) { base = 5; d += g_init[5]; e1((u32)(r << 3 | 4)); }      /* no base */
    else e1((u32)(2 << 6 | r << 3 | 4));
    e1((u32)(s << 6 | x << 3 | base)); e4(d);
}

static int rm(int r, int w, int dest)                   /* register or memory; 1 = memory */
{
    if (rnd(5) < 2) { int q = dest && w ? reg() : (int)rnd(8); e1((u32)(0xC0 | r << 3 | q)); return 0; }
    mem(r);
    return 1;
}
static u32 size(void) { g_w = (int)rnd(3); if (g_w == 1) e1(0x66); return g_w != 0; }       /* and the opcode's low bit */
static int greg(int dest) { return g_w && dest ? reg() : (int)rnd(8); }
static void movi(int r, u32 v) { e1(0xB8 + (u32)r); e4(v); g_fresh = 0; }
static int jcc_ok(int n)                                /* are the flags it looks at defined? */
{
    static const u32 F[8] = {O, C, Z, C | Z, N, P, N | O, Z | N | O};
    return !(g_undef & F[n >> 1]);
}

static void x87(void)
{
    static const u8 MEMOP[4] = {0xD8, 0xDC, 0xDA, 0xDE};
    int k = (int)rnd(20), full = g_depth > 5;
    u32 f64 = DATA + 2048 + 8 * rnd(60), f32 = DATA + 2560 + 4 * rnd(120), to = DATA + 64 + rnd(1500);
#define MEM(op, r, a) (e1(op), e1((r) << 3 | 5), e4(a))
    if (g_depth < 2 || (k < 6 && !full)) {
        switch (rnd(6)) {
        case 0: MEM(0xD9, 0, f32); break;
        case 1: MEM(0xDF, 0, to); break;
        case 2: MEM(0xDB, 0, to); break;
        case 3: if (g_depth) { e1(0xD9); e1(0xC0 + rnd((u32)g_depth)); break; }  /* fall through */
        default: MEM(0xDD, 0, f64);
        }
        g_depth++;
        return;
    }
    switch (k) {
    case 0: case 1: case 2: case 3: {
        int m = (int)rnd(4), op = (int)rnd(8);
        if (op == 2 || op == 3) op = 0;
        MEM(MEMOP[m], (u32)op, m == 0 ? f32 : m == 1 ? f64 : to);
        break;
    }
    case 4: case 5: case 6: {
        int op = (int)rnd(8), n = (int)rnd((u32)g_depth);
        if (op == 2 || op == 3) op = 1;
        e1(rnd(2) ? 0xD8 : 0xDC); e1((u32)(0xC0 | op << 3 | n));
        break;
    }
    case 7: case 8: { int op = (int)rnd(8); if (op == 2 || op == 3) op = 4; e1(0xDE); e1((u32)(0xC0 | op << 3 | (1 + (int)rnd((u32)g_depth - 1)))); g_depth--; break; }
    case 9: e1(0xD9); e1(0xC8 + rnd((u32)g_depth)); break;                              /* fxch */
    case 10: e1(0xD9); e1(0xE0 + rnd(2)); break;                                        /* fchs, fabs */
    case 11: es("D9 E1 D9 FA"); break;                                                  /* fabs, fsqrt */
    case 12: case 13: {                                                                 /* compare, and look */
        int n = (int)rnd((u32)g_depth), q = (int)rnd(6);
        if (q == 0) { e1(0xD8); e1((u32)(0xD0 + n)); }
        else if (q == 1) { e1(0xD8); e1((u32)(0xD8 + n)); g_depth--; }
        else if (q == 2) { es("DE D9"); g_depth -= 2; }
        else if (q == 3) { es("DA E9"); g_depth -= 2; }
        else if (q == 4) MEM(0xDC, 2, f64);
        else { e1(0xDB); e1((u32)(0xE8 + 8 * rnd(2) + (u32)n)); flags(C | P | Z | O | N | A, 0); break; }
        es("DF E0 25 00 45 00 00"); flags(ALL, A);                                      /* fnstsw ax; and eax, 4500h */
        break;
    }
    case 14: case 15: {                                                                 /* to a whole number, each way of rounding */
        static const u16 CW[4] = {0x27F, 0x67F, 0xA7F, 0xE7F};
        e1(0x66); e1(0xC7); e1(0x05); e4(KEEP + 256); e2(CW[rnd(4)]);
        MEM(0xD9, 5, KEEP + 256);
        switch (rnd(5)) {
        case 0: MEM(0xDB, 2, to); break;
        case 1: MEM(0xDB, 3, to); g_depth--; break;
        case 2: MEM(0xDF, 7, to); g_depth--; break;
        case 3: MEM(0xDF, 2 + rnd(2), to); if (*(u8 *)(uintptr_t)(g_p - 5) >> 3 & 1) g_depth--; break;
        default: es("D9 FC");
        }
        e1(0x66); e1(0xC7); e1(0x05); e4(KEEP + 256); e2(0x27F);
        MEM(0xD9, 5, KEEP + 256);
        break;
    }
    case 16: if (full) break; e1(0xD9); e1(0xE8 + rnd(7)); MEM(0xDD, 3, to); break;     /* a constant, as a double */
    case 17: MEM(0xD9, 2 + (u32)(k = (int)rnd(2)), to); g_depth -= k; break;
    case 18: MEM(0xDD, 2 + (u32)(k = (int)rnd(2)), to); g_depth -= k; break;
    default:
        if (rnd(2)) { MEM(0xDD, 6, KEEP); MEM(0xDD, 4, KEEP); }                         /* fnsave, frstor */
        else if (!full) { MEM(0xDF, 5, to); MEM(0xDF, 7, DATA + 64 + rnd(1500)); }      /* 64 bits there and back */
    }
}

/* SSE: three registers from memory, some work on them, and back to memory */
static void sse_group(void)
{
    int a[3], kind = (int)rnd(3), n = 0;                /* whole numbers, doubles, floats */
#define XR() a[rnd(3)]
#define XM(r, at) e1((u32)(r) << 3 | 5), e4(at)
    while (n < 3) { int r = (int)rnd(8); if ((n < 1 || a[0] != r) && (n < 2 || a[1] != r)) a[n++] = r; }
#define XAT() (kind == 0 ? DATA + 64 + rnd(1900) : kind == 1 ? DATA + 2048 + 8 * rnd(60) : DATA + 2560 + 4 * rnd(120))
    for (n = 0; n < 3; n++) { es("0F 10"); XM(a[n], XAT()); }
    for (n = 1 + (int)rnd(4); n; n--) {
        int r = XR(), q = XR(), isreg = (int)rnd(2);
        u32 o;
#define XE(r) do { if (isreg) e1((u32)(0xC0 | (r) << 3 | q)); else XM(r, XAT()); } while (0)
#define XG(g) (0xC0 | (g) << 3 | (u32)q)
        if (kind == 0) {
            static const u8 I[] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6F, 0x74, 0x75, 0x76, 0xD4, 0xD5, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF,
                0xE0, 0xE3, 0xE4, 0xE5, 0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF4, 0xF5, 0xF6, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0x54, 0x55, 0x56, 0x57, 0x14, 0x15, 0x28};
            static const u8 SI[10][2] = {{0x71, 2}, {0x71, 4}, {0x71, 6}, {0x72, 2}, {0x72, 4}, {0x72, 6}, {0x73, 2}, {0x73, 3}, {0x73, 6}, {0x73, 7}}, SV[8] = {0xD1, 0xD2, 0xD3, 0xE1, 0xE2, 0xF1, 0xF2, 0xF3};
            switch (rnd(8)) {
            case 0: case 1: case 2: o = I[rnd(sizeof I)]; isreg = 1; e1(0x66); e1(0x0F); e1(o); XE(r); break;
            case 3: o = rnd(10); e1(0x66); e1(0x0F); e1(SI[o][0]); e1((u32)(0xC0 | SI[o][1] << 3 | r)); e1(rnd(3) ? rnd(34) : rnd(256)); break;
            case 4: if (rnd(2)) { e1(0x6A); e1(rnd(70)); es("F3 0F 7E"); e1((u32)(q << 3 | 4)); e1(0x24); es("8D 64 24 04"); }  /* (a small count, from the stack) */
                    e1(0x66); e1(0x0F); e1(SV[rnd(8)]); e1((u32)(0xC0 | r << 3 | q)); break;
            case 5: o = rnd(4); e1(o == 0 ? 0x66 : o == 1 ? 0xF2 : o == 2 ? 0xF3 : 0x90); e1(0x0F); isreg = 1; e1(o == 3 ? 0xC6 : 0x70); XE(r); e1(rnd(256)); break;
            case 6:
                switch (rnd(8)) {
                case 0: es("66 0F 6E"); rm(r, 2, 0); break;
                case 1: es("66 0F 7E"); rm(r, 2, 1); break;
                case 2: es("66 0F C4"); rm(r, 2, 0); e1(rnd(8)); break;
                case 3: es("66 0F C5"); e1(XG((u32)reg())); e1(rnd(8)); break;
                case 4: es("66 0F D7"); e1(XG((u32)reg())); break;
                case 5: es("F3 0F 7E"); XE(r); break;
                case 6: es("66 0F D6"); XE(r); break;
                default: e1(rnd(2) ? 0x66 : 0x90); es("0F 50"); e1(XG((u32)reg()));
                }
                g_fresh = 0;
                break;
            default:
                o = rnd(10);
                if (o < 2) { if (rnd(2)) e1(0x66); e1(0x0F); e1(0x12 + 4 * o); XM(r, XAT()); }
                else if (o < 4) { e1(0x0F); e1(0x12 + 4 * (o - 2)); e1((u32)(0xC0 | r << 3 | q)); }
                else if (o < 6) { if (rnd(2)) e1(0x66); e1(0x0F); e1(0x13 + 4 * (o - 4)); XM(r, XAT()); }
                else if (o < 8) { e1(o == 6 ? 0xF2 : 0xF3); e1(0x0F); e1(0x10 + rnd(2)); XE(r); }
                else { isreg |= (int)(o = rnd(2)); e1(o ? 0x66 : 0xF3); e1(0x0F); e1(0x7F); XE(r); }
            }
            continue;
        }
        static const u8 FP[] = {0x58, 0x59, 0x5C, 0x5D, 0x5E, 0x5F, 0x51, 0x58, 0x59, 0x5C};
        u32 one_ = rnd(2), pre = kind == 1 ? (one_ ? 0xF2 : 0x66) : one_ ? 0xF3 : 0x90;
        isreg |= !one_;
        switch (rnd(7)) {
        case 0: case 1: case 2:
            o = FP[rnd(sizeof FP)];
            if (o == 0x51) { if (kind == 1) e1(0x66); es("0F 55"); e1((u32)(0xC0 | r << 3 | r)); }      /* 0: a root that exists */
            e1(pre); e1(0x0F); e1(o); XE(r);
            break;
        case 3:                                         /* compare, and back to a number */
            e1(pre); e1(0x0F); e1(0xC2); XE(r); e1(rnd(8));
            if (kind == 1) e1(0x66);
            es("0F 54"); e1((u32)(0xC0 | r << 3 | a[rnd(3)]));
            break;
        case 4: isreg |= 0; if (kind == 1) e1(0x66); e1(0x0F); e1(0x2E + rnd(2)); XE(r); flags(ALL, 0); break;
        case 5: {
            u32 g = (u32)reg(), z = kind == 1 ? 0xF2 : 0xF3;
            e1(z); e1(0x0F); e1(0x2C + rnd(2)); XE(g); g_fresh = 0;
            if (rnd(2)) { e1(z); e1(0x0F); e1(0x2A); e1((u32)(0xC0 | r << 3) | g); }
            break;
        }
        default:
            if (kind == 1) { o = rnd(4); if (o < 2) { es("F2 0F 5A"); e1((u32)(0xC0 | r << 3 | q)); es("F3 0F 5A"); e1((u32)(0xC0 | r << 3 | r)); } else { e1(o == 2 ? 0x66 : 0xF2); es("0F E6"); e1((u32)(0xC0 | r << 3 | q)); es("F3 0F E6"); e1((u32)(0xC0 | r << 3 | r)); } }
            else { e1(rnd(2) ? 0x66 : 0xF3); es("0F 5B"); e1((u32)(0xC0 | r << 3 | q)); es("0F 5B"); e1((u32)(0xC0 | r << 3 | r)); }
        }
    }
    for (n = 0; n < 3; n++) { es("0F 11"); XM(a[n], DATA + 64 + rnd(1900)); }
}

static void one(void)
{
    u32 b;
    int k = (int)rnd(50), r, m, n;
    switch (k) {
    case 0: case 1: case 2: case 3: case 4: case 5:     /* arithmetic, every form */
        b = size();
        n = (int)rnd(8);
        if ((n == 2 || n == 3) && g_undef & C) n = 0;
        m = (int)rnd(4);
        if (m == 0) { e1((u32)n << 3 | b); rm(greg(0), g_w, 1); }
        else if (m == 1) { e1((u32)n << 3 | 2 | b); rm(greg(1), g_w, 0); }
        else if (m == 2) { e1((u32)n << 3 | 4 | b); eimm(g_w, rnd32()); }
        else if (b && rnd(2)) { e1(0x83); rm(n, g_w, 1); e1(rnd32()); }
        else { e1(0x80 | b); rm(n, g_w, 1); eimm(g_w, rnd32()); }
        flags(ALL, g_w || n == 1 || n == 4 || n == 6 ? A : 0);
        break;
    case 6:
        b = size(); m = (int)rnd(3);
        if (m == 0) { e1(0x84 | b); rm(greg(0), g_w, 0); } else if (m == 1) { e1(0xA8 | b); eimm(g_w, rnd32()); } else { e1(0xF6 | b); rm(0, g_w, 0); eimm(g_w, rnd32()); }
        flags(ALL, A);
        break;
    case 7: case 8:
        b = size(); m = (int)rnd(5);
        if (m == 0) { e1(0x88 | b); rm(greg(0), g_w, 1); }
        else if (m == 1) { e1(0x8A | b); rm(greg(1), g_w, 0); }
        else if (m == 2) { e1(0xC6 | b); rm(0, g_w, 1); eimm(g_w, rnd32()); }
        else if (m == 3) { e1((b ? 0xB8 : 0xB0) + (u32)greg(1)); eimm(g_w, rnd32()); }
        else { e1(0xA0 + 2 * rnd(2) + b); e4(at()); }
        break;
    case 9: b = size(); if (b && rnd(2)) e1(0x90 + (u32)reg()); else { e1(0x86 | b); rm(greg(1), g_w, 1); } break;
    case 10: case 11: b = size(); if (b && rnd(2)) e1(0x40 + 8 * rnd(2) + (u32)reg()); else { e1(0xFE | b); rm((int)rnd(2), g_w, 1); } flags(P | A | Z | N | O, g_w ? A : 0); break;
    case 12: b = size(); n = (int)rnd(2); e1(0xF6 | b); rm(2 + n, g_w, 1); if (n) flags(ALL, g_w ? A : 0); break;
    case 13: case 14:                                   /* multiply */
        m = (int)rnd(4);
        if (m < 2) { b = size(); e1(0xF6 | b); rm(4 + m, g_w, 0); }
        else {
            if (rnd(2)) { e1(0x66); g_w = 1; } else g_w = 2;
            if (m == 2) { e1(0x0F); e1(0xAF); rm(reg(), g_w, 0); }
            else if (rnd(2)) { e1(0x6B); rm(reg(), g_w, 0); e1(rnd32()); }
            else { e1(0x69); rm(reg(), g_w, 0); eimm(g_w, rnd32()); }
        }
        flags(C | O, P | A | Z | N);
        break;
    case 15:                                            /* divide, without overflowing */
        switch (rnd(5)) {
        case 0: movi(EDX, b = rnd(60000)); movi(ECX, (b + 1 + rnd(0x7FFF0000)) | (rnd(2) << 31)); es("F7 F1"); break;
        case 1: do b = rnd32(); while (b + 1 < 2); movi(ECX, b); es("99 F7 F9"); break;
        case 2: es("0F B6 C0"); movi(ECX, 0x80 | rnd(256)); es("F6 F1"); break;
        case 3: do b = rnd32() & 0xFF; while (b == 0 || b == 0xFF); movi(EBX, b); es("66 98 F6 FB"); break;
        default: do b = rnd32() & 0xFFFF; while (b == 0 || b == 0xFFFF); movi(ESI, b); es("66 99 66 F7 FE"); break;
        }
        flags(0, ALL);
        break;
    case 16: case 17: case 18:                          /* shift and rotate */
        n = (int)rnd(8);
        if (n == 6) n = 5;
        if ((n == 2 || n == 3) && g_undef & C) n = 0;
        b = size(); m = (int)rnd(3);
        u32 cnt = 1;
        if (m == 0) { e1(0xC0 | b); rm(n, g_w, 1); e1(cnt = rnd(32)); } else if (m == 1) { e1(0xD0 | b); rm(n, g_w, 1); } else { e1(0xD2 | b); rm(n, g_w, 1); cnt = 99; }
        if (cnt == 0) break;
        if (n >= 4) { if (cnt == 99) flags(0, A); else flags(P | Z | N, A); }
        if (cnt < 8 || (n < 4 && cnt != 99)) flags(C, 0); else if (n >= 4 && n != 7 && g_w < 2) flags(0, C);
        if (cnt == 1) flags(O, 0); else flags(0, O);
        if (cnt == 99 || (n < 4 && cnt >= 8)) g_undef |= 0;
        break;
    case 19:
        n = (int)rnd(4);
        if (rnd(2)) { e1(0x66); g_w = 1; } else g_w = 2;
        if (g_w == 1) n &= 2;
        e1(0x0F); e1((n & 2 ? 0xAC : 0xA4) | (u32)(n & 1)); rm(reg(), g_w, 1);
        if (n & 1) flags(0, O | A); else { e1(cnt = 1 + rnd(g_w == 1 ? 15 : 31)); flags(C | P | Z | N, O | A); if (cnt == 1) flags(O, 0); }
        break;
    case 20: case 21: if (rnd(2)) e1(0x66), g_w = 1; else g_w = 2; n = (int)rnd(4); e1(0x0F); e1((n & 2 ? 0xBE : 0xB6) | (u32)(n & 1)); rm(reg(), n & 1, 0); break;
    case 22: case 23: {                                 /* lea, any address at all */
        if (!rnd(4)) e1(0x66);
        u32 md = rnd(3), q = rnd(8), s = rnd(256);
        e1(0x8D); e1(md << 6 | (u32)reg() << 3 | q);
        if (q == 4) e1(s);
        if (md == 1) e1(rnd(256)); else if (md == 2 || q == 5 || (q == 4 && (s & 7) == 5)) e4(rnd32());
        break;
    }
    case 24:                                            /* bt and family */
        n = (int)rnd(4);
        if (rnd(2)) {
            if (rnd(2)) { e1(0x66); g_w = 1; } else g_w = 2;
            e1(0x0F); e1(0xBA); rm(4 + n, g_w, 1); e1(rnd(256));
        } else {
            r = reg();
            movi(r, DATA ? (u32)(i32)(rnd(400) - 200) : 0);
            if (rnd(2)) e1(0x66);
            e1(0x0F); e1(0xA3 + 8 * (u32)n);
            if (rnd(2)) e1((u32)(0xC0 | r << 3 | reg())); else { e1((u32)r << 3 | 5); e4(at()); }
        }
        flags(C, P | A | N | O);
        break;
    case 25: if (rnd(2)) e1(0x66), g_w = 1; else g_w = 2; e1(0x0F); e1(0xBC + rnd(2)); rm(reg(), g_w, 0); flags(Z, C | P | A | N | O); break;
    case 26: e1(0x0F); e1(0xC8 + (u32)reg()); break;
    case 27: case 28: n = (int)rnd(16); if (!jcc_ok(n)) return; e1(0x0F); e1(0x90 + (u32)n); rm((int)rnd(8), 0, 1); break;
    case 29:                                            /* the stack */
        switch (rnd(9)) {
        case 0: e1(0x50 + rnd(8)); break;
        case 1: e1(0x58 + (u32)reg()); break;
        case 2: e1(0xFF); rm(6, 2, 0); break;
        case 3: e1(0x8F); rm(0, 2, 1); break;
        case 4: e1(0x6A); e1(rnd(256)); e1(0x68); e4(rnd32()); break;
        case 5: es("60 61"); break;
        case 6: e1(0x60); es("83 C4 20"); flags(ALL, A); break;
        case 7: e1(0xC8); e2(4 * rnd(8)); e1(0); if (rnd(2)) e1(0xC9); break;
        default: e1(0x66); e1(0x50 + rnd(8)); e1(0x66); e1(0x58 + (u32)reg());
        }
        break;
    case 30:                                            /* flags as a whole */
        if (rnd(2)) { es("9C 58 25"); e4((ALL | D) & ~g_undef); es("50 8D 64 24 04"); flags(ALL, A); }   /* and tidy the stack */
        else { e1(0x68); e4(0x202 | (rnd(4096) & ALL) | (rnd(8) ? 0 : 0x200000)); es("9D"); flags(ALL, 0); }
        break;
    case 31: n = (int)rnd(3); if (n == 2 && g_undef & C) n = 0; e1(n == 0 ? 0xF8 : n == 1 ? 0xF9 : 0xF5); flags(C, 0); break;
    case 32: if (rnd(2)) { e1(0x9E); flags(C | P | A | Z | N, 0); } else { es("9F 80 E4"); e1(0xD5 & ~g_undef); flags(ALL, A); } break;
    case 33: switch (rnd(5)) { case 0: es("99"); break; case 1: es("66 99"); break; case 2: es("98"); break; case 3: es("66 98"); break; default: movi(EBX, DATA + 1024); es("D7"); } break;
    case 34: b = size(); e1(0x0F); e1((rnd(2) ? 0xB0 : 0xC0) | b); rm(greg(1), g_w, 1); flags(ALL, g_w ? A : 0); break;
    case 35: e1(0x0F); e1(0xC7); mem(1); flags(Z, 0); break;
    case 36:                                            /* decimal */
        switch (rnd(6)) {
        case 0: case 1: if (g_undef & (A | C)) return; e1(rnd(2) ? 0x27 : 0x2F); flags(C | A | Z | N | P, O); break;
        case 2: case 3: if (g_undef & A) return; e1(rnd(2) ? 0x37 : 0x3F); flags(C | A, O | Z | N | P); break;
        case 4: e1(0xD4); e1(1 + rnd(255)); flags(Z | N | P, C | A | O); break;
        default: e1(0xD5); e1(rnd(256)); flags(Z | N | P, C | A | O);
        }
        break;
    case 37: case 38: {                                 /* strings */
        u32 s = DATA + 600 + rnd(700), t = rnd(3) ? DATA + 600 + rnd(700) : s + rnd(9) - 4;
        movi(ESI, s); movi(EDI, t); movi(ECX, rnd(60));
        e1(rnd(4) ? 0xFC : 0xFD);
        static const u8 S[5] = {0xA4, 0xA6, 0xAA, 0xAC, 0xAE};
        n = (int)rnd(5); m = (int)rnd(3);
        if (m) e1(n == 1 || n == 4 ? 0xF1 + (u32)m : 0xF3);
        b = size(); e1(S[n] | b); e1(0xFC);
        if (n == 1 || n == 4) flags(m ? 0 : ALL, g_w ? A : 0);      /* (a count of 0 leaves the flags) */
        if (m && n != 1 && n != 4) break;
        break;
    }
    case 39: case 40: {                                 /* jump over something, or not */
        if (rnd(2)) { e1(rnd(2) ? 0x39 : 0x85); e1(0xC0 | rnd(64)); flags(ALL, A); }
        else if (rnd(2)) { e1(0x3B); mem((int)rnd(8)); flags(ALL, A); }
        else if (rnd(2)) { e1(rnd(2) ? 0x81 : 0xF7); u32 q = *(u8 *)(uintptr_t)(g_p - 1) == 0x81 ? 7 : 0; rm((int)q, 2, 0); e4(rnd32()); flags(ALL, A); }
        n = (int)rnd(16);
        if (!jcc_ok(n)) return;
        if (rnd(2)) { e1(0x70 + (u32)n); e1(5); } else { e1(0x0F); e1(0x80 + (u32)n); e4(5); }
        g_fresh = 0;
        e1(0xB8 + (u32)reg()); e4(rnd32());
        break;
    }
    case 41:                                            /* loops, and calls */
        switch (rnd(4)) {
        case 0: movi(ECX, 1 + rnd(20)); es("8D 44 03 07 49 75 F9"); flags(P | A | Z | N | O, A); break;  /* lea; dec ecx; jnz */
        case 1: movi(ECX, 1 + rnd(20)); es("01 C3 E2 FC"); flags(ALL, A); break;                        /* add; loop */
        case 2: movi(ECX, rnd(2)); es("E3 02 01 C3"); g_undef |= ALL; break;                            /* jecxz */
        default: es("EB 06 89 D8 42 C2 04 00 68"); e4(rnd32()); es("E8 F0 FF FF FF"); flags(P | A | Z | N | O, A);
        }
        g_fresh = 0;
        return;
    case 44: case 45: case 46: case 47: case 48: sse_group(); break;
    case 49: n = (int)rnd(16); if (!jcc_ok(n)) return; if (rnd(2)) { e1(0x66); g_w = 1; } else g_w = 2; e1(0x0F); e1(0x40 + (u32)n); rm(reg(), g_w, 0); break;
    default: n = 1 + (int)rnd(8); while (n--) x87();
    }
    g_fresh = 0;
}

/* --- running them ------------------------------------------------------------------------------------------------------ */

u32 api_call(CPU *c, u32 n, u32 *args, int *pop) { (void)c; (void)n; (void)args; (void)pop; return 0; }
void gil_yield(CPU *c) { (void)c; }
void mem_watch(u32 page) { (void)page; }
u64 emu_tsc(void) { return 0; }

static u32 g_test;
static void dump(void)
{
    printf("  code at %08X:", g_start);
    for (u32 a = g_start; a < g_p; a++) printf(" %02x", *(u8 *)(uintptr_t)a);
    printf("\n  start:");
    for (int k = 0; k < 8; k++) printf(" %08X", g_init[k]);
    printf("\n");
}
void emu_fatal(CPU *c, const char *fmt, ...)
{
    va_list v;
    printf("test %08X: stopped at %08X: ", g_test, c ? c->eip : 0);
    va_start(v, fmt); vprintf(fmt, v); va_end(v);
    printf("\n");
    dump();
    fflush(stdout);
    _exit(1);
}
static void crash(int s) { printf("test %08X: signal %d (%s)\n", g_test, s, n_to ? "real" : "ours"); dump(); fflush(stdout); _exit(1); }

static u8 d0[NDATA], s0[NSTACK], d1[NDATA], s1[NSTACK];

int main(int argc, char **argv)
{
    u32 seed = argc > 1 ? (u32)strtoul(argv[1], NULL, 16) : 1, count = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 1000000;
    u32 fails = 0, n_insn = 0;
    static u8 alt[65536];
    stack_t ss = {.ss_sp = alt, .ss_size = sizeof alt};
    sigaltstack(&ss, NULL);
    struct sigaction sa = {.sa_handler = crash, .sa_flags = SA_ONSTACK};
    for (int k = 0; k < 4; k++) sigaction((int[]){SIGSEGV, SIGILL, SIGFPE, SIGBUS}[k], &sa, NULL);
    const u32 at_[4] = {DATA, STACK, KEEP, CODE}, len[4] = {NDATA, NSTACK, 4096, CODE_N};
    for (int k = 0; k < 4; k++)
        if (mmap((void *)(uintptr_t)at_[k], len[k], PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED) { perror("mmap"); return 2; }
    g_mem = NULL;
    g_p = CODE;
    u8 *data = (u8 *)(uintptr_t)DATA, *stack = (u8 *)(uintptr_t)STACK;
    for (u32 t = 0; t < count && g_p < CODE + CODE_N - 4096 && fails < 12; t++) {
        g_test = seed * 0x01000193u + t * 0x9E3779B1u;
        if (argc > 3) g_test = (u32)strtoul(argv[3], NULL, 16);
        g_seed = g_test | 1;
        rnd(2); rnd(2);
        for (int k = 0; k < NDATA; k += 4) *(u32 *)(d0 + k) = k >= 600 && k < 1400 ? rnd(3) * 0x01010101u : rnd32();
        for (int k = 0; k < 64; k++) { double v = ((double)rnd32() - 2147483648.0) / (double)(1u << rnd(31)); memcpy(d0 + 2048 + 8 * k, &v, 8); }
        for (int k = 0; k < 128; k++) { float v = (float)(((double)rnd32() - 2147483648.0) / (double)(1u << rnd(31))); memcpy(d0 + 2560 + 4 * k, &v, 4); }
        for (int k = 0; k < NSTACK; k += 4) *(u32 *)(s0 + k) = rnd32();
        for (int k = 0; k < 8; k++) g_init[k] = rnd32();
        for (int k = 5; k < 8; k++) g_init[k] = DATA + 256 + rnd(NDATA - 512);
        g_init[ESP] = STACK + NSTACK / 2;
        u32 f0 = 0x202 | (rnd(4096) & ALL);
        g_start = g_p; g_undef = 0; g_fresh = 1; g_depth = 0;
        for (int k = 1 + (int)rnd(8); k; k--) { one(); n_insn++; if (g_p - g_start > 3000) break; }
        while (g_depth) { e1(0xDD); e1(3 << 3 | 5); e4(DATA + 3700 + 8 * (u32)g_depth); g_depth--; }
        u32 end = g_p;
        e1(0xE9); e4((u32)(uintptr_t)native_back - (g_p + 4));

        memcpy(data, d0, NDATA); memcpy(stack, s0, NSTACK);
        memcpy(n_regs, g_init, 32);
        n_flags = f0; n_to = g_start;
        memset(n_fpu, 0, sizeof n_fpu);
        *(u32 *)n_fpu = 0xFFFF027F; *(u32 *)(n_fpu + 8) = 0xFFFFFFFF;
        native_run();
        memcpy(d1, data, NDATA); memcpy(s1, stack, NSTACK);
        n_to = 0;

        memcpy(data, d0, NDATA); memcpy(stack, s0, NSTACK);
        *(u32 *)(uintptr_t)(g_init[ESP] - 4) = f0;      /* as native_run leaves it */
        g_p = end;
        e1(0xE9); e4(EXIT_AT - (g_p + 4));
        g_p = end;                                      /* (for dump) */
        CPU c;
        cpu_init(&c);
        c.cw = 0x27F;
        memcpy(c.r, g_init, 32);
        cpu_set_flags(&c, f0);
        const insn *i = find(g_start);
        i->fn(&c, i, g_mem);

        u32 want = n_flags & (ALL | D) & ~g_undef, got = cpu_flags(&c) & (ALL | D) & ~g_undef;
        if (memcmp(n_regs, c.r, 32) || want != got || memcmp(d1, data, NDATA) || memcmp(s1, stack, NSTACK)) {
            fails++;
            printf("test %08X: different\n", g_test);
            dump();
            for (int k = 0; k < 8; k++) if (n_regs[k] != c.r[k]) printf("  r%d: real %08X, ours %08X\n", k, n_regs[k], c.r[k]);
            if (want != got) printf("  flags: real %03X, ours %03X (not compared: %03X)\n", want, got, g_undef);
            int shown = 0;
            for (int k = 0; k < NDATA; k += 4) if (*(u32 *)(d1 + k) != *(u32 *)(data + k) && shown++ < 4) printf("  data+%X: was %08X, real %08X, ours %08X\n", k, *(u32 *)(d0 + k), *(u32 *)(d1 + k), *(u32 *)(data + k));
            for (int k = 0; k < NSTACK; k += 4) if (*(u32 *)(s1 + k) != *(u32 *)(stack + k) && shown++ < 8) printf("  stack+%X: real %08X, ours %08X\n", k, *(u32 *)(s1 + k), *(u32 *)(stack + k));
        }
        g_p = end + 5;
        if (argc > 3) { printf("test %08X: done\n", g_test); dump(); break; }
    }
    printf("seed %X: %u instructions and groups, %u tests different\n", seed, n_insn, fails);
    return fails != 0;
}

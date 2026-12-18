/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The scene runner.  A port of tools/hlvm.py: the same model, the same order of events, the same log lines
 * (gb.exe addresses are in hlvm.py and doc/formats.md).  Values follow Python's: script numbers are kept in
 * 64 bits (constants are raw u32, arithmetic results s32) and a value may also be a string. */
#include "cb_vm.h"
#include "cb_gsf.h"
#include "cb_gvd.h"
#include "cb_tank.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define ANIM_MS 66
#define SCREEN_W 640
#define SCREEN_H 480
#define TOKENS_VAR 0xC000000Fu
#define STREAM_RING 44100
#define STREAM_CHUNK 0x2000
#define STREAM_TICK 250
#define MAX_ARGS 64
#define MAX_DEPTH 300

/* the riddle wall's videos (gb.exe 0x442888); NULL = named in gb.exe but not on the disc (wv130r2, wv130r7,
   wv130n4).  bb200 unlocks riddle 5 (wv130r7): the original then plays nothing and the wall stays busy until
   you leave (doc/horrorland-oddities.md).  Ours skips those riddles: their unlock flags ($80000002 + k) are
   never set, and an old save that has one set gets END_ridwall at once. */
static const char *const RIDWALL[] = {
    "wv130r1.gvd", NULL, "wv130n3.gvd", "wv130r5.gvd", "wv130r6.gvd", NULL, "wv130r8.gvd",
    "wv130r9.gvd", "wv130r10.gvd", "wv130r12.gvd", "wv130r13.gvd", "wv130r15.gvd", "wv130r19.gvd",
    NULL, "wv130n11.gvd", "wv130n14.gvd", "wv130n16.gvd", "wv130n17.gvd", "wv130n18.gvd"};
#define NRIDWALL ((int)(sizeof RIDWALL / sizeof *RIDWALL))
#define RIDDLE_UNLOCK 0x80000002u               /* + riddle number 0-12 */
#define NRIDDLES 13

/* statement signatures (gsf.SIG): 1/2 = expression, 3 = raw u32, NULL = u32 count then count-1 expressions */
static const char *const SIG[0x2D] = {
    "", "", "22", "22", "", "2", "2", "22", "2", "2", "2", "2", "211", "12", "2", "222",
    "22", "2", "22", "2", "2", "222", "2", "", "2", "2", "", "2", "22", "22", NULL, "",
    "2", "2222", "2", "22", "122", NULL, "3", NULL, "22", "22", "22222", "21111", "22"};

/* --- names ----------------------------------------------------------------------------------------------- */

static u32 hexval(const char *s)
{
    u32 h = 0;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c >= '0' && c <= '9') h = (h << 4) + (u32)(c - 0x30);
        else if (c >= 'A' && c <= 'F') h = (h << 4) + (u32)(c - 0x37);
        else if (c >= 'a' && c <= 'f') h = (h << 4) + (u32)(c - 0x57);
        else break;
    }
    return h;
}

u32 cb_hash(const char *s)
{
    if (s[0] == '0' && s[1] == 'x')
        return hexval(s + 2) & 0x7FFFFFFF;
    u32 h = 0;
    while (*s && *s != '_') {
        h = ((h << 8) | (h >> 24)) + (u32)(s32)(signed char)*s;
        s++;
    }
    if (*s == '_')
        h = (h & 0x7FFFFFFF) + 2 * cb_hash(s + 1);
    return h & 0x7FFFFFFF;
}

static u32 H_ONFRAME, H_BACKGROUND, H_POINTER, H_LEAVING, H_DROP, H_OVER, H_EXIT, H_TOKEN, H_INVTOKEN,
    H_FONTCOUNT, H_END, H_RIDWALL, H_START, H_KEY, H_KEY_SPACE, H_KEY_LEFT, H_KEY_UP, H_KEY_RIGHT, H_KEY_DOWN;
static u32 COMBOS[2][3];

static void init_names(void)
{
    if (H_ONFRAME)
        return;
    H_ONFRAME = cb_hash("ONFRAME"); H_BACKGROUND = cb_hash("BACKGROUND"); H_POINTER = cb_hash("POINTER");
    H_LEAVING = cb_hash("LEAVING"); H_DROP = cb_hash("DROP"); H_OVER = cb_hash("OVER"); H_EXIT = cb_hash("EXIT");
    H_TOKEN = cb_hash("TOKEN"); H_INVTOKEN = cb_hash("invTOKEN"); H_FONTCOUNT = cb_hash("fontCOUNT");
    H_END = cb_hash("END"); H_RIDWALL = cb_hash("ridwall"); H_START = cb_hash("start"); H_KEY = cb_hash("KEY");
    H_KEY_SPACE = cb_hash("KEY_SPACE"); H_KEY_LEFT = cb_hash("KEY_LEFT"); H_KEY_UP = cb_hash("KEY_UP");
    H_KEY_RIGHT = cb_hash("KEY_RIGHT"); H_KEY_DOWN = cb_hash("KEY_DOWN");
    COMBOS[0][0] = cb_hash("SCARAB"); COMBOS[0][1] = cb_hash("invHAND"); COMBOS[0][2] = cb_hash("invHANDSCARAB");
    COMBOS[1][0] = cb_hash("MAGNET"); COMBOS[1][1] = cb_hash("STRING"); COMBOS[1][2] = cb_hash("MAGNETSTRING");
}

static u32 join(s64 a, s64 b) { return (u32)((u64)(a + 2 * b) & 0x7FFFFFFF); }   /* gb.exe 0x41B210 */
static s64 S32(s64 v) { return (s32)(u32)(u64)v; }

/* --- values ----------------------------------------------------------------------------------------------- */

typedef struct val {
    s64 i;
    const char *s;              /* not NULL: a string */
} val;

static val VI(s64 i) { val v = {i, NULL}; return v; }

/* --- lists ------------------------------------------------------------------------------------------------ */

typedef struct cb_list {
    cb_obj **v;
    int n, cap;
} cb_list;

static void l_insert(cb_list *l, int i, cb_obj *o)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? 2 * l->cap : 16;
        l->v = realloc(l->v, l->cap * sizeof *l->v);
        if (!l->v) abort();
    }
    memmove(l->v + i + 1, l->v + i, (l->n - i) * sizeof *l->v);
    l->v[i] = o;
    l->n++;
}
static void l_push(cb_list *l, cb_obj *o) { l_insert(l, l->n, o); }
static int l_index(const cb_list *l, const cb_obj *o)
{
    for (int i = 0; i < l->n; i++)
        if (l->v[i] == o) return i;
    return -1;
}
static void l_remove_at(cb_list *l, int i)
{
    memmove(l->v + i, l->v + i + 1, (l->n - i - 1) * sizeof *l->v);
    l->n--;
}
static int l_remove(cb_list *l, const cb_obj *o)
{
    int i = l_index(l, o);
    if (i >= 0) l_remove_at(l, i);
    return i >= 0;
}

/* --- variables (gb.exe 0x40BD20 / 0x40BDA0) ---------------------------------------------------------------- */

typedef struct vmap {
    u32 *keys;
    val *vals;
    u8 *used;
    u32 cap, n;
} vmap;

static val *vmap_slot(vmap *m, u32 k, int make)
{
    if (make && 2 * (m->n + 1) > m->cap) {
        vmap old = *m;
        m->cap = m->cap ? 2 * m->cap : 256;
        m->keys = calloc(m->cap, sizeof *m->keys); m->vals = calloc(m->cap, sizeof *m->vals);
        m->used = calloc(m->cap, 1); m->n = 0;
        if (!m->keys || !m->vals || !m->used) abort();
        for (u32 i = 0; i < old.cap; i++)
            if (old.used[i]) *vmap_slot(m, old.keys[i], 1) = old.vals[i];
        free(old.keys); free(old.vals); free(old.used);
    }
    if (!m->cap)
        return NULL;
    u32 i = (k * 2654435761u) & (m->cap - 1);
    while (m->used[i]) {
        if (m->keys[i] == k) return &m->vals[i];
        i = (i + 1) & (m->cap - 1);
    }
    if (!make)
        return NULL;
    m->used[i] = 1; m->keys[i] = k; m->n++;
    m->vals[i] = VI(0);
    return &m->vals[i];
}

static void vmap_free(vmap *m) { free(m->keys); free(m->vals); free(m->used); memset(m, 0, sizeof *m); }

/* --- loaded files, scripts, scenes ---------------------------------------------------------------------------- */

typedef struct cb_file {
    cb_gsf g;
    struct cb_file *next;
    int mark;
} cb_file;

typedef struct blob { u8 *p; size_t n; } blob;

typedef struct cb_script {
    const u8 *d;                /* the whole file or video block */
    size_t dn;
    size_t cs, cl;              /* code start, length */
    u32 nent;
    u32 (*ents)[2];
    int start;                  /* entry 0 = the code start */
} cb_script;

typedef struct cb_scene {
    cb_file *f;
    char name[64];
    cb_script script;
    int has_script;
    char video[64];
    int has_video;
    cb_obj *pic;
    cb_list objs;
    int range, wrap, scroll;    /* picture +0x30 = width - 640, +0x58 (wraps), +0x44 */
} cb_scene;

/* --- sounds ------------------------------------------------------------------------------------------------ */

typedef struct cb_seg {         /* plays virtual[off .. off+total), virtual[k] = src[k % srclen] */
    double t0;
    const u8 *src;
    size_t srclen, off;
    s64 total;
    double rate, gain;
    int loop, has_cut, has_from;
    double cut, from;
    int heard;                  /* it has been in a mix */
    double late;                /* ms: the player mixes a frame ahead, so a sound that starts at once starts this much later */
} cb_seg;

typedef struct cb_sound {
    int dead;                   /* its object is gone: no more segments; freed once they have played */
    u32 hash;                   /* its object's name (maze_sync) */
    struct cb_file *grave;      /* ... and the let-go file its bytes may be in (kept until then) */
    const u8 *data;
    size_t len;
    s64 rate;
    double gain;
    int playing, paused, loop, has_flag8;
    double flag8_at;
    u8 ring[STREAM_RING];
    cb_seg *segs;
    int nsegs, cap, seg;        /* seg: the open one, or -1 */
    int has_rest, rest_loop;
    const u8 *rest_src;
    size_t rest_srclen, rest_off;
    s64 rest_len;
} cb_sound;

/* --- videos -------------------------------------------------------------------------------------------------- */

typedef struct cb_overlay {
    struct cb_overlay *next_all;
    int dead, mark;             /* nothing refers to it: freed once its soundtrack has played */
    u8 *file;
    size_t size;
    cb_gvd g;
    char name[64];
    double ms, t0, paused;
    int is_paused, running;
    int skipped;                /* Space skipped it (a transition then isn't held) */
    s64 cur, f0;
    cb_gsf *blk;                /* the object block the pending script / hot spots come from */
    cb_script script;
    int has_script, pending;
    cb_list hot;                /* full-screen video: hot spots */
    u8 *audio;
    size_t audio_len, *astart;
    int have_audio;
} cb_overlay;

/* --- the machine ---------------------------------------------------------------------------------------------- */

enum { MGR_NONE, MGR_OBJ, MGR_PLAYER };
enum { MENU_OPTIONS = 1, MENU_SAVE, MENU_RESTORE, MENU_PAGE };
#define MAX_MENUS 32

typedef struct cb_park {        /* what a menu parked (the lists of the level below it) */
    int kind;                   /* the menu that runs above this level */
    struct cb_scene *scene, *view;
    cb_obj *held, *pointer_obj;
    u16 saved_flags;
    int inv_enabled;
} cb_park;

struct cb_vm {
    cb_vm_open_fn open;
    void *ctx;
    void (*log_fn)(void *, const char *);
    void *log_ctx;
    void (*frame_fn)(cb_vm *, void *);
    void *frame_ctx;
    double frame_ms, t, next_anim;
    int tank_spot;              /* the tank game's respawn counter (gb.exe global 0x442C04, never reset) */
    u32 tank_keys;              /* held keys for it (CB_TANK_*; cb_vm_set_keys) */
    vmap bits, ints;
    u32 rand_s;
    cb_obj *recoil_hold;        /* our fix: the mummy recoils through the collapse's pan (collapse_recoil) */
    int recoil_from;            /* its first frame then */
    cb_file *files;
    cb_scene *scene, *purse, *view;
    int purse_tried;
    u8 purse_pal[768];          /* the purse's palette (0x405110 sets it to each installed scene's) */
    u8 keep_pal[768];           /* keep.gsf's palette, during a restore */
    const u8 *carried_pal;      /* non-NULL: the carried objects' colours differ from purse_pal (a restore) */
    cb_obj *held, *pointer_obj;
    u16 saved_flags;
    int inv_enabled;
    val f5c;
    int up_pending, upx, upy;
    cb_list carried;
    u32 hover;
    int has_pointer, px, py, pointer_out;
    int sliding, slide;         /* the purse is sliding; how far it has risen */
    int warp, warp_x, warp_y;   /* gb.exe moved the mouse (SetCursorPos): where, for the player */
    int fade_kind, fade_count, fade_off, fade_shake;    /* op 14 (list +0x38..+0x40) */     /* pointer_out: the mouse has left the player's window */
    u32 *queue;
    int nq, qcap;
    cb_overlay *player, *overlays;
    cb_obj player_obj;
    cb_sound **snds;            /* in the order they were made (the mix adds them up in this order) */
    int nsnds, sndcap;
    cb_file *grave;             /* files let go at the last load, freed at the next */
    void (*video_free_fn)(void *ctx, struct cb_gvd *g);
    void *video_free_ctx;
    int mgr_kind, mgr_prio, mgr_timer;
    void *mgr_client;
    jmp_buf *jb;
    char msg[1024];
    int depth;
    /* the handlers running now (run(), depth 1..), and what is left of them after a goto (see run_cont) */
    struct { const cb_script *s; size_t *p; int overlay; } fr[MAX_DEPTH + 2];
    struct { cb_script s; u32 pc; cb_file *f; } cont[16];
    int ncont;
    cb_arena arena;             /* strings */
    blob *blobs;
    int nblobs, blobcap;
    char line[4096];
    cb_vm_stop stop;            /* why the last run stopped */
    int follow;                 /* cb_vm_step follows gotos and transitions */
    int has_dest;               /* a transition is playing; then load dest */
    double hold_until;          /* > 0: its last frame is held until this time (our fix) */
    char dest[64];
    int dest_scroll;
    char dest_from[64];         /* the scene that started the transition, and its scroll then (0x411C50 local_24) */
    int dest_from_scroll;
    int dest_cancelled;         /* Space while the transition played: back to dest_from instead (0x411E52) */
    char maze_from[64];         /* the scene a drop into a maze left, and its scroll: where quitting returns */
    int maze_from_scroll, maze_drop;
    /* the shell */
    int mazes;                  /* game +0x10: the 3D mazes won, one bit each */
    cb_park park[MAX_MENUS];
    int nmenu;                  /* menus up */
    int menu_stop, menu_keep;   /* op 1F in a menu (+0x54); keep the menu's state across a turn (+0x40) */
    s64 req;                    /* op 1E 1: game +4, +8 */
    val req2;
    cb_list menu_paused;        /* what the options menu paused */
    cb_obj *typing, *ovw_obj;   /* the save menu: the label being typed in, the one to overwrite */
    char typed[32];
    char *typing_old;
    int type_slot, ovw_slot, save_err, ovw_shown, load_err;
    cb_vm_slot_read_fn slot_rd;
    cb_vm_slot_write_fn slot_wr;
    void *slot_ctx;
};

/* --- errors, the log --------------------------------------------------------------------------------------- */

static void vm_err(cb_vm *vm, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(vm->msg, sizeof vm->msg, fmt, ap);
    va_end(ap);
    longjmp(*vm->jb, CB_VM_ERROR);
}

static void vm_stop(cb_vm *vm, const char *text)
{
    if (vm->stop.kind == CB_STOP_NONE) vm->stop.kind = CB_STOP_STOP;
    snprintf(vm->msg, sizeof vm->msg, "%s", text);
    longjmp(*vm->jb, CB_VM_STOP);
}

const char *cb_vm_stop_text(const cb_vm *vm) { return vm->msg; }
const char *cb_vm_error(const cb_vm *vm) { return vm->msg; }

static void emit(cb_vm *vm, const char *text)
{
    char buf[4200];
    snprintf(buf, sizeof buf, "%8.0f ms  %s", vm->t, text);
    if (vm->log_fn) vm->log_fn(vm->log_ctx, buf);
    else puts(buf);
}

void cb_vm_say(cb_vm *vm, const char *fmt, ...)
{
    char text[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    emit(vm, text);
}
#define say cb_vm_say

/* gsf.name: '#%08X', as Python formats it (also for negative numbers) */
static const char *nm(s64 h)
{
    static char buf[8][24];
    static int k;
    char *b = buf[k++ & 7];
    if (h < 0) snprintf(b, 24, "#-%07llX", (unsigned long long)-h);
    else snprintf(b, 24, "#%08llX", (unsigned long long)h);
    return b;
}

static const char *nmv(cb_vm *vm, val v)
{
    if (v.s) vm_err(vm, "TypeError: %%X format: an integer is required, not str");
    return nm(v.i);
}

static const char *event_name(u32 h)
{
    if (h == H_ONFRAME) return "ONFRAME";
    if (h == H_BACKGROUND) return "BACKGROUND";
    if (h == H_POINTER) return "POINTER";
    if (h == H_LEAVING) return "LEAVING";
    if (h == H_DROP) return "DROP";
    if (h == H_OVER) return "OVER";
    if (h == H_EXIT) return "EXIT";
    return nm(h);
}

/* string builder for Python str() / repr() */
typedef struct sb { char *p; size_t n, cap; } sb;
static void sb_add(sb *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        b->p = realloc(b->p, b->cap);
        if (!b->p) abort();
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void sb_s(sb *b, const char *s) { sb_add(b, s, strlen(s)); }
static void sb_f(sb *b, const char *fmt, ...)
{
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    sb_add(b, t, n < 0 ? 0 : (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}
static void sb_char(sb *b, unsigned c)     /* a latin-1 character, written as UTF-8 */
{
    char t[2];
    if (c < 0x80) { t[0] = (char)c; sb_add(b, t, 1); }
    else { t[0] = (char)(0xC0 | c >> 6); t[1] = (char)(0x80 | (c & 0x3F)); sb_add(b, t, 2); }
}
static void sb_str(sb *b, val v)
{
    if (!v.s) { sb_f(b, "%lld", (long long)v.i); return; }
    for (const unsigned char *s = (const unsigned char *)v.s; *s; s++) sb_char(b, *s);
}
static void sb_repr(sb *b, val v)
{
    if (!v.s) { sb_f(b, "%lld", (long long)v.i); return; }
    char q = strchr(v.s, '\'') && !strchr(v.s, '"') ? '"' : '\'';
    sb_add(b, &q, 1);
    for (const unsigned char *s = (const unsigned char *)v.s; *s; s++) {
        unsigned c = *s;
        if (c == '\\' || c == (unsigned char)q) { char e[2] = {'\\', (char)c}; sb_add(b, e, 2); }
        else if (c == '\t') sb_s(b, "\\t");
        else if (c == '\n') sb_s(b, "\\n");
        else if (c == '\r') sb_s(b, "\\r");
        else if (c < 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0xAD) sb_f(b, "\\x%02x", c);
        else sb_char(b, c);
    }
    sb_add(b, &q, 1);
}

/* --- small things -------------------------------------------------------------------------------------------- */

static int msrand(cb_vm *vm)
{
    vm->rand_s = vm->rand_s * 214013 + 2531011;
    return (vm->rand_s >> 16) & 0x7FFF;
}

static const char *vm_strdup(cb_vm *vm, const char *s)
{
    size_t n = strlen(s);
    char *d = cb_alloc(&vm->arena, n + 1);
    memcpy(d, s, n);
    return d;
}

static void keep_blob(cb_vm *vm, void *p, size_t n)
{
    if (vm->nblobs == vm->blobcap) {
        vm->blobcap = vm->blobcap ? 2 * vm->blobcap : 64;
        vm->blobs = realloc(vm->blobs, vm->blobcap * sizeof *vm->blobs);
        if (!vm->blobs) abort();
    }
    vm->blobs[vm->nblobs].p = p; vm->blobs[vm->nblobs].n = n;
    vm->nblobs++;
}

static int truthy(val v) { return v.s ? v.s[0] != 0 : v.i != 0; }
static s64 as_int(cb_vm *vm, val v)
{
    if (v.s) vm_err(vm, "TypeError: a string where a number is needed");
    return v.i;
}

static val var_read(cb_vm *vm, s64 n64)
{
    u32 n = (u32)(u64)n64, top = n & 0xE0000000;
    if (top == 0x80000000) { val *v = vmap_slot(&vm->bits, n & 0x1FFFFFFF, 0); return VI(v && v->i); }
    if (top == 0xA0000000) return VI(n & 0x1FFFFFFF);
    if (top == 0xC0000000) { val *v = vmap_slot(&vm->ints, n & 0x1FFFFFFF, 0); return v ? *v : VI(0); }
    if (top == 0xE0000000) return VI(0);
    return VI(n);
}

static void var_write(cb_vm *vm, val nv, val v)
{
    u32 n = (u32)(u64)as_int(vm, nv), top = n & 0xE0000000;
    if (top == 0x80000000) {
        if (n - RIDDLE_UNLOCK < NRIDDLES && !RIDWALL[n - RIDDLE_UNLOCK]) v = VI(0);   /* ours: no video, no riddle */
        val *slot = vmap_slot(&vm->bits, n & 0x1FFFFFFF, truthy(v));
        if (slot) slot->i = truthy(v);
    } else if (top == 0xC0000000) {
        val *slot = vmap_slot(&vm->ints, n & 0x1FFFFFFF, 1);
        *slot = v.s ? (val){0, vm_strdup(vm, v.s)} : VI(S32(v.i));
    }
}
static void var_write_i(cb_vm *vm, val n, s64 v) { var_write(vm, n, VI(v)); }

static void post(cb_vm *vm, s64 h)
{
    if (vm->nq == vm->qcap) {
        vm->qcap = vm->qcap ? 2 * vm->qcap : 64;
        vm->queue = realloc(vm->queue, vm->qcap * sizeof *vm->queue);
        if (!vm->queue) abort();
    }
    vm->queue[vm->nq++] = (u32)(u64)h;
}

/* --- the tank game (type 0x0D; cb_tank.c, doc/tank.md) --------------------------------------------------------- */

static void tank_post(void *ctx, u32 name) { post(ctx, name); }

static u8 *tank_file(cb_vm *vm, size_t *n)
{
    char real[64];
    *n = 0;
    return vm->open(vm->ctx, CB_FILE_GSF, "tank.3d", n, real, sizeof real);
}

/* created on first use (gb.exe at load, 0x412790: nothing between the two can tell) */
static cb_tank *tank_of(cb_vm *vm, cb_obj *o)
{
    if (!o->tank) {
        size_t n;
        u8 *d = tank_file(vm, &n);
        o->tank = cb_tank_new(d, n);
        free(d);
    }
    return o->tank;
}

static void tank_tick(cb_vm *vm, cb_obj *o)
{
    cb_tank *t = tank_of(vm, o);
    int was = cb_tank_over(t);
    cb_tank_tick(t, o->bw, o->bh, vm->tank_keys, &vm->tank_spot, tank_post, vm);
    if (!was && cb_tank_over(t)) say(vm, "tank %s: game over", nm(o->name));
}

static void tank_key(cb_vm *vm, cb_obj *o, u32 a1)
{
    cb_tank *t = tank_of(vm, o);
    int was = cb_tank_over(t);
    size_t n = 0;
    u8 *d = was ? tank_file(vm, &n) : NULL;
    cb_tank_key(t, a1, d, n, tank_post, vm);
    free(d);
    if (was && !cb_tank_over(t)) say(vm, "tank %s: new game", nm(o->name));
}

void cb_vm_set_keys(cb_vm *vm, u32 keys) { vm->tank_keys = keys; }

static cb_obj *find(const cb_scene *sc, s64 h)
{
    if (!sc) return NULL;
    for (int i = 0; i < sc->objs.n; i++)
        if ((s64)sc->objs.v[i]->name == h) return sc->objs.v[i];
    return NULL;
}
static cb_obj *findv(const cb_scene *sc, val v) { return v.s ? NULL : find(sc, v.i); }

static void sync_pos(cb_vm *vm, cb_obj *o)
{
    /* hlvm keeps +0x0C as two s16s; a position outside them is an error there */
    if (o->x < -32768 || o->x > 32767 || o->y < -32768 || o->y > 32767)
        vm_err(vm, "struct.error: position (%d, %d) out of range", o->x, o->y);
}

static int pic_rect(const cb_obj *o, cb_rect *r, cb_blob *pic)
{
    if (cb_current_picture(o, r, pic)) return 1;
    *r = o->rect;
    pic->p = NULL; pic->n = 0;
    return 0;
}

/* --- type 2 sequences (0x41AEF0, 0x41AFF0) ---------------------------------------------------------------------- */

static void start_seq(cb_obj *o, s64 i)
{
    if (!o->na) { o->seq = (s32)i; return; }
    if (i >= (s64)o->na || i < 0) i = 0;
    o->seq = (s32)i;
    u16 *e = o->seq_a[i];
    s64 fr = (s16)e[0], last = (s64)o->nframes - 1;
    o->cur = (s32)(fr < last ? fr : last);
    o->ticks = (s16)e[1] + 1;
    o->count = 0;
}

static void init_object(cb_obj *o)
{
    if (o->type == CB_T_ANIM) {
        o->cur = (s32)o->f50; o->ticks = o->f68; o->count = o->f70; o->seq = 0;
        if (o->na) start_seq(o, 0);
    } else if (o->type == CB_T_PLACED || o->type == CB_T_FRAMES) {
        o->cur = 0;
    } else if (o->type == CB_T_BASE_E) {       /* the rope's constructor (0x40C860) */
        o->rope_len = 348; o->rope_cur = 0; o->rope_slack = 0;
        o->rope_hx = 320; o->rope_hy = 240; o->rope_ax = 320; o->rope_tx = 320; o->rope_ty = 140;
    }
}

/* fsqrt then _ftol (0x436790: fistp to 64 bits, low half): truncated; a negative gives NaN -> 0 */
static s32 rope_sqrt(s64 v)
{
    return v < 0 ? 0 : (s32)sqrt((double)v);
}

/* The rope's 66 ms tick (vfunc +0x28, 0x40C9E0).  The part from the hand to the pulley takes up its length at
 * once but gives it back only 10 a tick; the pulley follows the hand 5 a tick between x 86 and 554, and a taut
 * rope drags it (the end swings half as far); the end drifts 2 at a time to below the pulley until it hangs
 * within reach of the slack. */
static void rope_tick(cb_obj *o)
{
    s32 hx = o->rope_hx, hy = o->rope_hy, ax = o->rope_ax;
    s32 d = rope_sqrt((s64)(hx - ax) * (hx - ax) + (s64)hy * hy);
    o->rope_cur -= 10;
    if (o->rope_cur <= d) o->rope_cur = d;
    s32 slack = o->rope_len - o->rope_cur;
    o->rope_slack = slack;
    if (ax - 40 > hx && ax > 86) o->rope_ax = ax - 5;
    else if (ax + 40 < hx && ax < 554) o->rope_ax = ax + 5;
    if (slack < 0) {
        s32 old = o->rope_ax, e = rope_sqrt((s64)o->rope_len * o->rope_len - (s64)hy * hy);
        o->rope_ax = hx < old ? hx + e : hx - e;
        o->rope_tx += (o->rope_ax - old) / 2;
        o->rope_cur = o->rope_len;
        o->rope_slack = 0;
    }
    ax = o->rope_ax;
    s64 s2 = (s64)o->rope_slack * o->rope_slack;
    for (;;) {
        s32 tx = o->rope_tx;
        if (tx - 5 > ax) o->rope_tx = tx - 2;
        else if (tx + 5 < ax) o->rope_tx = tx + 2;
        s32 dx = ax - o->rope_tx;
        o->rope_ty = rope_sqrt(s2 - (s64)dx * dx);
        if (o->rope_ty + 5 >= (dx < 0 ? -dx : dx)) break;
    }
}

static void tick(cb_vm *vm, cb_obj *o)
{
    if (o->type == CB_T_BASE_E) { rope_tick(o); return; }
    if (o->type == CB_T_BASE_D) { tank_tick(vm, o); return; }
    if (o->type == CB_T_TRIGGER) {
        if ((o->f2e & 0x20) && msrand(vm) % ((s32)o->f2c * 15 + 1) == 1) {
            post(vm, o->name); o->f2e |= 0x10;
        }
        return;
    }
    if (o->type != CB_T_ANIM || !o->nframes) return;
    if (o == vm->recoil_hold) return;           /* our fix: the collapse's pan sets its frame (collapse_recoil) */
    o->count++;
    if (o->ticks <= o->count) {
        if (!o->na) {
            o->count = 0;
            o->cur = (s64)o->cur + 1 < (s64)o->nframes ? o->cur + 1 : 0;
        } else {
            start_seq(o, (s16)o->seq_a[o->seq][2]);
            o->count++;
            static int dbg = -1;                    /* CB_ANIM_DEBUG=2: every sequence step too (tests) */
            if (dbg < 0) { const char *e = getenv("CB_ANIM_DEBUG"); dbg = e && atoi(e) >= 2; }
            if (dbg) say(vm, "step #%08X sequence %d frame %d", o->name, o->seq, o->cur);
        }
    }
    if (o->na) {
        u16 *e = o->seq_a[o->seq];
        o->x += (s16)e[3]; o->y += (s16)e[4];
        sync_pos(vm, o);
        if (o->count + 1 >= o->ticks) {
            u32 ev = e[5] | (u32)e[6] << 16;
            if (ev) post(vm, ev);
        }
    }
}

/* --- files and scenes ------------------------------------------------------------------------------------------ */

static cb_file *load_file(cb_vm *vm, const char *name, char *real, size_t realsz)
{
    size_t size;
    u8 *d = vm->open(vm->ctx, CB_FILE_GSF, name, &size, real, realsz);
    if (!d) vm_err(vm, "FileNotFoundError: %s", name);
    cb_file *f = calloc(1, sizeof *f);
    if (!f) abort();
    if (cb_gsf_load(&f->g, d, size)) {
        snprintf(vm->msg, sizeof vm->msg, "Bad: %s: %s", name, f->g.err);
        cb_gsf_free(&f->g); free(f);
        longjmp(*vm->jb, CB_VM_ERROR);
    }
    f->next = vm->files; vm->files = f;
    return f;
}

static void script_from(cb_script *s, const cb_gsf *g, const cb_obj *o, int start)
{
    s->d = g->file; s->dn = g->size;
    s->cs = (size_t)(o->code - g->file); s->cl = o->code_len;
    s->nent = o->nent; s->ents = o->ents; s->start = start;
}

static int entry(const cb_script *s, u32 h, u32 *off)
{
    for (u32 i = s->nent; i-- > 0;)
        if (s->ents[i][0] == h) { *off = s->ents[i][1]; return 1; }
    if (h == 0 && s->start) { *off = 0; return 1; }
    return 0;
}

static void link_scene(cb_gsf *g, cb_scene *sc)
{
    for (u32 i = 0; i < g->nobjs; i++) {
        cb_obj *lk = g->objs[i];
        if (!lk || lk->type != CB_T_LINK) continue;
        for (u32 k = 0; k < lk->npairs; k++) {
            cb_obj *A = find(sc, lk->pairs[k][0]), *B = find(sc, lk->pairs[k][1]);
            if (!A || !B || A->type != B->type) continue;
            switch (A->type) {
            case CB_T_IMAGE: case CB_T_OVERLAY: case CB_T_TEXT:
                A->data = B->data; A->rect = B->rect; A->f34 = B->f34;
                if (A->type == CB_T_TEXT) { A->font = B->font; A->table = B->table; }
                break;
            case CB_T_ANIM: case CB_T_PLACED: case CB_T_FRAMES:
                A->frames = B->frames; A->nframes = B->nframes;
                A->cur = (B->cur >= 0 && (u32)B->cur >= A->nframes) ? 0 : B->cur;
                if (A->cur >= 0 && (u32)A->cur < A->nframes) A->rect = A->frames[A->cur].rect;
                break;
            case CB_T_SOUND:
                if (!B->data.p) continue;
                A->data = B->data;
                A->wfx_tag = B->wfx_tag; A->wfx_channels = B->wfx_channels; A->wfx_rate = B->wfx_rate;
                A->wfx_bps = B->wfx_bps; A->wfx_align = B->wfx_align; A->wfx_bits = B->wfx_bits;
                break;
            }
            A->flags |= 4;
        }
    }
}

/* The scroll range is the picture width less 640 (0x405742); a wrapping picture (+0x58: its last 640 columns
 * repeat its first) goes round by that range and keeps the scroll in (0, range], others stop at 0 and range. */
static void set_scroll(cb_scene *sc, int s)     /* 0x404F80 (a negative scroll leaves it as it is) */
{
    int R = sc->range;
    if (s < 0) return;
    if (sc->wrap) s = s == 0 ? R : (s - 1) % R + 1;     /* the original's s - R / s + R, kept in range */
    else if (s > R) s = R;
    sc->scroll = s;
}

static int scroll_by(cb_scene *sc, int dx)      /* 0x405070: returns the distance moved */
{
    int R = sc->range, s = sc->scroll;
    if (!dx) return 0;
    if (s + dx >= R) { if (sc->wrap) s -= R; else dx = R - s; }
    if (s + dx <= 0) { if (sc->wrap) s += R; else dx = -s; }
    sc->scroll = s + dx;
    return dx;
}

static cb_scene *scene_new(cb_vm *vm, const char *name, int scroll)
{
    char real[64] = "";
    cb_file *f = load_file(vm, name, real, sizeof real);
    cb_scene *sc = calloc(1, sizeof *sc);
    if (!sc) abort();
    sc->f = f;
    snprintf(sc->name, sizeof sc->name, "%s", real[0] ? real : name);
    cb_obj *pic = NULL;
    for (u32 i = 0; i < f->g.nobjs; i++) {
        cb_obj *o = f->g.objs[i];
        if (!o) continue;
        if (o->type == CB_T_SCRIPT && !sc->has_script) { script_from(&sc->script, &f->g, o, 1); sc->has_script = 1; }
        if (o->type == CB_T_VIDEO && !sc->has_video) { snprintf(sc->video, sizeof sc->video, "%s", o->file); sc->has_video = 1; }
        if (o->type == CB_T_SCENE && !pic) pic = o;
    }
    sc->has_video = sc->has_video && sc->video[0];     /* hlvm tests the name: an empty one is no video */
    if (!pic) { free(sc); vm_err(vm, "IndexError: %s has no scene picture", name); }
    sc->pic = pic;
    for (u32 i = 0; i < pic->nchildren; i++) {
        cb_obj *o = pic->children[i];
        o->owner = f;
        init_object(o);
        l_push(&sc->objs, o);
    }
    link_scene(&f->g, sc);
    sc->range = pic->w > SCREEN_W ? (int)pic->w - SCREEN_W : 0;
    sc->wrap = pic->f58 && sc->range;
    set_scroll(sc, scroll);
    return sc;
}

static int same_name(const char *a, const char *b);

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && same_name(name + n - e, ext);
}

/* a bare video (a transition .gvd): an empty scene with a full-screen player (0x411C50) */
static cb_scene *scene_video(const char *name)
{
    cb_scene *sc = calloc(1, sizeof *sc);
    cb_obj *pic = calloc(1, sizeof *pic);
    if (!sc || !pic) abort();
    pic->type = CB_T_SCENE;
    sc->pic = pic;
    snprintf(sc->name, sizeof sc->name, "%s", name);
    snprintf(sc->video, sizeof sc->video, "%s", name);
    sc->has_video = name[0] != 0;
    return sc;
}

static void scene_free(cb_scene *sc)
{
    if (!sc) return;
    if (!sc->f) free(sc->pic);
    free(sc->objs.v);
    free(sc);
}

static void mark(cb_obj *o) { if (o && o->owner) ((cb_file *)o->owner)->mark = 1; }

static void snd_cut(struct cb_sound *s, double t);
static void blk_free(cb_gsf *g);

/* does a sound still use bytes in [p, p+n)? */
static int in_use(cb_vm *vm, const u8 *p, size_t n)
{
    for (int i = 0; i < vm->nsnds; i++) {
        cb_sound *s = vm->snds[i];
        if (!s->dead && s->data >= p && s->data < p + n) return 1;
        if (s->has_rest && s->rest_src >= p && s->rest_src < p + n) return 1;
        for (int k = 0; k < s->nsegs; k++)
            if (s->segs[k].src >= p && s->segs[k].src < p + n) return 1;
    }
    return 0;
}

/* Free the loaded files nothing refers to any more. */
static cb_seg *snd_cur(cb_sound *s);

static void collect(cb_vm *vm)
{
    for (cb_file *f = vm->files; f; f = f->next) f->mark = 0;
    cb_scene *ls[2] = {vm->scene, vm->purse};
    for (int k = 0; k < 2; k++) {
        if (!ls[k]) continue;
        if (ls[k]->f) ls[k]->f->mark = 1;
        for (int i = 0; i < ls[k]->objs.n; i++) mark(ls[k]->objs.v[i]);
    }
    for (int i = 0; i < vm->carried.n; i++) mark(vm->carried.v[i]);
    mark(vm->held); mark(vm->pointer_obj);
    for (int i = 0; i < vm->ncont; i++) vm->cont[i].f->mark = 1;   /* the handlers a goto left (run_cont) */
    for (int k = 0; k < vm->nmenu; k++) {       /* what the menus parked */
        cb_park *pk = &vm->park[k];
        if (pk->scene) {
            if (pk->scene->f) pk->scene->f->mark = 1;
            for (int i = 0; i < pk->scene->objs.n; i++) mark(pk->scene->objs.v[i]);
        }
        mark(pk->held); mark(pk->pointer_obj);
    }
    if (vm->mgr_kind == MGR_OBJ) mark(vm->mgr_client);
    /* let-go files whose cut sounds have all played (a player prunes them as it mixes; cbtool never does) */
    for (cb_file **pp = &vm->grave; *pp;) {
        cb_file *f = *pp;
        int used = 0;
        for (int i = 0; i < vm->nsnds && !used; i++) used = vm->snds[i]->grave == f;
        if (used) { pp = &f->next; continue; }
        *pp = f->next;
        cb_gsf_free(&f->g);
        free(f);
    }
    for (cb_file **pp = &vm->files; *pp;) {
        cb_file *f = *pp;
        if (f->mark) { pp = &f->next; continue; }
        *pp = f->next;
        /* its objects are gone.  The unload (0x40F2E0) called each one's vfunc +0x38 with 1: for an in-memory
         * sound that is Stop(1) (0x405D40), so a one-shot plays to its end and a loop finishes its pass (the
         * trash-can sound before the sewer videos, 10 December 2026; we had cut them).  Streamed music and
         * video soundtracks still stop here. */
        for (u32 i = 0; i < f->g.nobjs; i++) {
            cb_obj *top = f->g.objs[i];
            if (!top) continue;
            for (u32 k = 0; k < (top->type == CB_T_SCENE ? top->nchildren : 1); k++) {
                cb_obj *o = top->type == CB_T_SCENE ? top->children[k] : top;
                cb_sound *ss[2] = {o->snd, o->ovsnd};
                for (int j = 0; j < 2; j++)
                    if (ss[j] && !ss[j]->dead) {
                        cb_seg *g = snd_cur(ss[j]);
                        if (j == 0 && o->type == CB_T_SOUND && g && !g->has_cut) {
                            if (g->loop) {
                                double per = (double)(g->total * 1000) / g->rate;
                                s64 done = per > 0 ? (s64)floor((vm->t - g->t0) / per) + 1 : 1;
                                g->loop = 0; g->total *= done;
                            }
                            ss[j]->seg = -1;            /* closed, not cut: it plays out */
                        } else {
                            snd_cut(ss[j], vm->t);
                        }
                        ss[j]->playing = 0; ss[j]->dead = 1; ss[j]->grave = f;
                    }
            }
        }
        f->next = vm->grave; vm->grave = f;
    }
    /* videos nothing refers to; freed once no sound plays from them */
    for (cb_overlay *ov = vm->overlays; ov; ov = ov->next_all) ov->mark = 0;
    if (vm->player) vm->player->mark = 1;
    for (int k = 0; k < 2; k++)
        if (ls[k])
            for (int i = 0; i < ls[k]->objs.n; i++)
                if (ls[k]->objs.v[i]->ov) ls[k]->objs.v[i]->ov->mark = 1;
    for (int k = 0; k < vm->nmenu; k++)
        for (int i = 0; vm->park[k].scene && i < vm->park[k].scene->objs.n; i++)
            if (vm->park[k].scene->objs.v[i]->ov) vm->park[k].scene->objs.v[i]->ov->mark = 1;
    for (int i = 0; i < vm->carried.n; i++) if (vm->carried.v[i]->ov) vm->carried.v[i]->ov->mark = 1;
    if (vm->held && vm->held->ov) vm->held->ov->mark = 1;
    if (vm->mgr_kind == MGR_PLAYER) ((cb_overlay *)vm->mgr_client)->mark = 1;
    else if (vm->mgr_kind == MGR_OBJ && ((cb_obj *)vm->mgr_client)->ov) ((cb_obj *)vm->mgr_client)->ov->mark = 1;
    for (cb_overlay **pp = &vm->overlays; *pp;) {
        cb_overlay *ov = *pp;
        if (!ov->mark) ov->dead = 1;
        if (!ov->dead || (ov->audio && in_use(vm, ov->audio, ov->audio_len))) { pp = &ov->next_all; continue; }
        *pp = ov->next_all;
        if (vm->video_free_fn) vm->video_free_fn(vm->video_free_ctx, &ov->g);
        cb_gvd_close(&ov->g); free(ov->file); blk_free(ov->blk); free(ov->hot.v); free(ov->audio); free(ov->astart);
        free(ov);
    }
    /* sound buffers (streams' files and what their rings played) */
    for (int i = 0; i < vm->nblobs;) {
        if (in_use(vm, vm->blobs[i].p, vm->blobs[i].n)) { i++; continue; }
        free(vm->blobs[i].p);
        vm->blobs[i] = vm->blobs[--vm->nblobs];
    }
}

/* --- videos ------------------------------------------------------------------------------------------------------ */

/* 0x41D740: name.gvd, else namesm.gvd */
static cb_overlay *open_gvd(cb_vm *vm, const char *name)
{
    char real[64] = "", alt[96];
    size_t size;
    u8 *d = vm->open(vm->ctx, CB_FILE_GVD, name, &size, real, sizeof real);
    if (!d) {
        const char *dot = strrchr(name, '.');
        size_t b = dot && dot != name ? (size_t)(dot - name) : strlen(name);
        snprintf(alt, sizeof alt, "%.*ssm%s", (int)b, name, name + b);
        d = vm->open(vm->ctx, CB_FILE_GVD, alt, &size, real, sizeof real);
    }
    if (!d) return NULL;
    cb_overlay *ov = calloc(1, sizeof *ov);
    if (!ov) abort();
    ov->file = d; ov->size = size;
    if (cb_gvd_open(&ov->g, d, size)) { free(d); free(ov); vm_err(vm, "Bad: %s: not a gvd file", name); }
    snprintf(ov->name, sizeof ov->name, "%s", real);
    ov->ms = (ov->g.ms == 0 || ov->g.ms == 66) ? 1000.0 / 15 : (double)ov->g.ms;
    ov->cur = -1;
    ov->next_all = vm->overlays; vm->overlays = ov;
    return ov;
}

static void ov_start(cb_overlay *ov, double t, s64 frame)
{
    s64 f = frame < 0 ? 0 : frame;
    if (f > (s64)ov->g.n - 1) f = (s64)ov->g.n - 1;
    ov->f0 = f; ov->t0 = t; ov->cur = f - 1;
    ov->is_paused = 0; ov->running = 1;
}

static s64 ov_position(const cb_overlay *ov, double t)
{
    if (ov->is_paused) t = ov->paused;
    return ov->f0 + (s64)((t - ov->t0) / ov->ms);
}

static void ov_audio(cb_vm *vm, cb_overlay *ov, s64 frame, const u8 **p, size_t *n)
{
    if (!ov->have_audio) {
        /* No preload means no WAVEFORMAT, and then gb.exe never makes the video's sound buffer (0x41D9F2 skips
         * 0x412550) and drops every frame's audio (0x41C7DE, 0x41D3A9 test it): the 17 maze-entrance videos
         * (wv220r1 ...) carry a stray 1.3-2.6 s track that the original never plays. */
        int has = ov->g.preload_len != 0;
        size_t total = ov->g.preload_len;
        for (u32 i = 0; i < ov->g.n; i++) total += has ? ov->g.chunks[i].audio : 0;
        ov->audio = malloc(total ? total : 1);
        ov->astart = malloc((ov->g.n + 1) * sizeof *ov->astart);
        if (!ov->audio || !ov->astart) abort();
        memcpy(ov->audio, ov->g.preload, ov->g.preload_len);
        size_t at = ov->g.preload_len;
        ov->astart[0] = 0;
        for (u32 i = 0; i < ov->g.n; i++) {
            u32 a = has ? ov->g.chunks[i].audio : 0;
            if (a) {
                const u8 *c = cb_gvd_chunk_data(&ov->g, i);
                if (!c) vm_err(vm, "Bad: %s: chunk %u", ov->name, i);
                memcpy(ov->audio + at, c, a);
            }
            at += a;
            ov->astart[i + 1] = ov->astart[i] + a;
        }
        ov->audio_len = total; ov->have_audio = 1;
    }
    s64 k = frame < (s64)ov->g.n ? frame : (s64)ov->g.n;
    *p = ov->audio + ov->astart[k];
    *n = ov->audio_len - ov->astart[k];
}

/* Chunk i's object block (0x41C8D0) parsed, or NULL if it has none.  err: a parse error. */
static cb_gsf *ov_block(cb_overlay *ov, u32 i, char *err, size_t errsz)
{
    cb_gvd_chunk *c = &ov->g.chunks[i];
    err[0] = 0;
    if (!c->objects) return NULL;
    const u8 *d = cb_gvd_chunk_data(&ov->g, i);
    if (!d) { snprintf(err, errsz, "chunk does not unpack"); return NULL; }
    u8 *copy = malloc(c->objects);
    if (!copy) abort();
    memcpy(copy, d + c->audio + c->video, c->objects);
    cb_gsf *g = calloc(1, sizeof *g);
    if (!g) abort();
    if (cb_gsf_load(g, copy, c->objects)) {
        snprintf(err, errsz, "%s", g->err);
        cb_gsf_free(g); free(g);
        return NULL;
    }
    return g;
}

static void blk_free(cb_gsf *g) { if (g) { cb_gsf_free(g); free(g); } }

/* --- sounds -------------------------------------------------------------------------------------------------------- */

static void snd_cut(cb_sound *s, double t)
{
    if (s->seg >= 0 && !s->segs[s->seg].has_cut) { s->segs[s->seg].has_cut = 1; s->segs[s->seg].cut = t; }
    s->seg = -1;
}

static cb_seg *snd_open(cb_sound *s, double t, const u8 *src, size_t srclen, size_t off, s64 total, int loop)
{
    snd_cut(s, t);
    if (s->nsegs == s->cap) {
        s->cap = s->cap ? 2 * s->cap : 8;
        s->segs = realloc(s->segs, s->cap * sizeof *s->segs);
        if (!s->segs) abort();
    }
    cb_seg *g = &s->segs[s->nsegs];
    memset(g, 0, sizeof *g);
    g->t0 = t; g->src = src; g->srclen = srclen; g->off = off; g->total = total;
    g->rate = (double)s->rate; g->gain = s->gain; g->loop = loop;
    s->seg = s->nsegs++;
    return g;
}

static cb_seg *snd_cur(cb_sound *s) { return s->seg >= 0 ? &s->segs[s->seg] : NULL; }

/* When the open segment stops by itself; *never = 1 for a loop */
static double snd_end(cb_sound *s, int *never)
{
    cb_seg *g = snd_cur(s);
    *never = 0;
    if (!g) return 0;
    if (g->loop) { *never = 1; return 0; }
    return g->t0 + (double)(g->total * 1000) / g->rate;
}

static int snd_hw(cb_sound *s, double t)
{
    int never;
    double e = snd_end(s, &never);
    return s->seg >= 0 && (never || t < e);
}

static cb_sound *sound_new(cb_vm *vm, const u8 *data, size_t len, s64 rate, s32 f38)
{
    cb_sound *s = calloc(1, sizeof *s);
    if (!s) abort();
    s->data = data ? data : (const u8 *)""; s->len = data ? len : 0; s->rate = rate;
    s->gain = pow(10.0, f38 / 2000.0);
    memset(s->ring, 0x80, sizeof s->ring);
    s->seg = -1;
    if (vm->nsnds == vm->sndcap) {
        vm->sndcap = vm->sndcap ? 2 * vm->sndcap : 64;
        vm->snds = realloc(vm->snds, vm->sndcap * sizeof *vm->snds);
        if (!vm->snds) abort();
    }
    vm->snds[vm->nsnds++] = s;
    return s;
}

static void sound_data(cb_vm *vm, cb_obj *o, const u8 **data, size_t *len)
{
    *data = NULL; *len = 0;
    if (o->type == CB_T_STREAM) {
        char name[260];
        size_t k = 0;
        while (k < o->ref.n && o->ref.p[k] && k + 1 < sizeof name) { name[k] = (char)o->ref.p[k]; k++; }
        name[k] = 0;
        char real[64];
        size_t size;
        u8 *d = vm->open(vm->ctx, CB_FILE_PCM, name, &size, real, sizeof real);
        if (d) { keep_blob(vm, d, size); *data = d; *len = size; }
        else say(vm, "sound %s %s not found", nm(o->name), name);
    } else if (!o->data.p) {
        say(vm, "sound %s has no data (flags 4, not linked)", nm(o->name));
    } else {
        *data = o->data.p; *len = o->data.n;
    }
}

static cb_sound *sound(cb_vm *vm, cb_obj *o)
{
    if (!o->snd) {
        const u8 *d; size_t n;
        sound_data(vm, o, &d, &n);
        o->snd = sound_new(vm, d, n, o->wfx_rate ? o->wfx_rate : 22050, (s32)o->f38);
        o->snd->hash = o->name;
    }
    return o->snd;
}

/* What a non-looping streamed sound really plays (hlvm.stream_output). */
static u8 *stream_output(cb_vm *vm, const u8 *data, size_t len, u8 *ring, s64 rate, size_t *outlen, s64 *once_at)
{
    sb out = {0};
    size_t rp = 0;
    s64 w = 0, stop_at = -1;
    int once = 0;
    *once_at = -1;
#define FILL(P) do { \
        s64 p_ = (P); \
        if (!((p_ > w && p_ < w + STREAM_CHUNK) || (p_ <= w && STREAM_RING + p_ < w + STREAM_CHUNK))) { \
            s64 offs[2], ns[2]; int np = 1; \
            offs[0] = w; ns[0] = STREAM_CHUNK < STREAM_RING - w ? STREAM_CHUNK : STREAM_RING - w; \
            if (ns[0] < STREAM_CHUNK) { offs[1] = 0; ns[1] = STREAM_CHUNK - ns[0]; np = 2; } \
            for (int q_ = 0; q_ < np; q_++) { \
                s64 left = (s64)len - (s64)rp, r_ = ns[q_] < left ? ns[q_] : left; \
                if (r_ < 0) r_ = 0; \
                memcpy(ring + offs[q_], data + rp, (size_t)r_); rp += (size_t)r_; \
                if (r_ < ns[q_]) { \
                    if (!once && w + r_ > p_) once = 1; \
                    memset(ring + offs[q_] + r_, 0x80, (size_t)(ns[q_] - r_)); \
                } \
                w += ns[q_]; \
            } \
            if (w >= STREAM_RING) w -= STREAM_RING; \
        } } while (0)
    FILL(0); FILL(0);
    s64 played = 0, t = 0;
    while (played < (s64)len + 4 * STREAM_RING) {
        t += STREAM_TICK;
        s64 upto = (s64)((double)(t * rate) / 1000);
        if (once && stop_at < 0) { stop_at = (played / STREAM_RING + 1) * STREAM_RING; *once_at = played; }
        if (stop_at >= 0 && upto > stop_at) upto = stop_at;
        while (played < upto) {
            s64 p = played % STREAM_RING, n = upto - played < STREAM_RING - p ? upto - played : STREAM_RING - p;
            sb_add(&out, (const char *)ring + p, (size_t)n);
            played += n;
        }
        if (stop_at >= 0 && played >= stop_at) break;
        FILL(played % STREAM_RING);
    }
#undef FILL
    if (*once_at < 0) { free(out.p); vm_err(vm, "TypeError: a stream that never ends"); }
    if (!out.p) sb_add(&out, "", 0);
    keep_blob(vm, out.p, out.n);
    *outlen = out.n;
    return (u8 *)out.p;
}

/* --- the sound manager's single timer (0x445278) ---------------------------------------------------------------------- */

static void stream_ring_out(cb_vm *vm, cb_obj *o);

static void mgr_preempted(cb_vm *vm)
{
    if (vm->mgr_kind == MGR_PLAYER)
        vm_err(vm, "TypeError: 'FullVideo' object is not subscriptable");
    cb_obj *old = vm->mgr_client;
    if (old->type == CB_T_OVERLAY && old->ov && old->ov->running) {
        old->ov->running = 0;
        say(vm, "overlay video %s loses the sound timer and stops", nm(old->name));
    } else if (old->type == CB_T_STREAM && old->snd && snd_hw(old->snd, vm->t)) {
        stream_ring_out(vm, old);
        say(vm, "sound %s loses the sound timer; plays out its ring", nm(old->name));
    }
}

static int mgr_start(cb_vm *vm, int kind, void *client, int prio)
{
    if (vm->mgr_kind != MGR_NONE && vm->mgr_timer) {
        if (vm->mgr_prio > prio) return 0;
        if (vm->mgr_client != client) mgr_preempted(vm);
    }
    vm->mgr_kind = kind; vm->mgr_client = client; vm->mgr_prio = prio; vm->mgr_timer = 1;
    return 1;
}

static void mgr_stop(cb_vm *vm, void *client, int release)
{
    if (vm->mgr_kind != MGR_NONE && vm->mgr_client == client) {
        vm->mgr_timer = 0;
        if (release) { vm->mgr_kind = MGR_NONE; vm->mgr_client = NULL; }
    }
}

static void stream_ring_out(cb_vm *vm, cb_obj *o)
{
    cb_sound *snd = o->snd;
    cb_seg *s = snd_cur(snd);
    if (snd->has_flag8 && vm->t >= snd->flag8_at) return;
    s64 played = (s64)((vm->t - s->t0) * s->rate / 1000);
    s64 stop_at = (played / STREAM_RING + 1) * STREAM_RING;
    s64 avail = s->loop ? (s->srclen ? (s64)s->srclen * (stop_at / (s64)s->srclen + 1) : 0) : s->total;
    s->total = stop_at < avail ? stop_at : avail;
    s->loop = 0; snd->has_flag8 = 0;
}

/* --- sounds: 0x18 in memory, 0x19 streamed --------------------------------------------------------------------------- */

static void sound_play(cb_vm *vm, cb_obj *o, s64 a1)
{
    cb_sound *snd = sound(vm, o);
    a1 = S32(a1);
    if (a1 < 0) {
        if (snd->playing) return;
        a1 = 0;
    }
    if (o->type == CB_T_STREAM && !mgr_start(vm, MGR_OBJ, o, 1)) {
        say(vm, "sound %s refused: a video holds the sound timer", nm(o->name));
        return;
    }
    snd->loop = o->f30 & 1; snd->paused = 0;
    size_t from = (size_t)a1 < snd->len ? (size_t)a1 : snd->len;
    if (o->type == CB_T_STREAM) {
        snd->has_flag8 = 0;
        if (!snd->loop) {
            size_t n; s64 once_at;
            u8 *out = stream_output(vm, snd->data + from, snd->len - from, snd->ring, snd->rate, &n, &once_at);
            snd->has_flag8 = 1; snd->flag8_at = vm->t + (double)(once_at * 1000) / (double)snd->rate;
            snd_open(snd, vm->t, out, n, 0, (s64)n, 0);
        } else {
            snd_open(snd, vm->t, snd->data + from, snd->len - from, 0, (s64)(snd->len - from), 1);
        }
    } else if (!snd->loop) {
        snd_open(snd, vm->t, snd->data + from, snd->len - from, 0, (s64)(snd->len - from), 0);
    } else {
        cb_seg *g = snd_open(snd, vm->t, snd->data, snd->len, 0, (s64)snd->len, 1);
        if (a1) {
            g->t0 -= (double)(a1 * 1000) / (double)snd->rate;
            g->has_from = 1; g->from = vm->t;
        }
    }
    snd->playing = 1;
    if (snd->loop) {
        say(vm, "sound %s play from %lld loop ", nm(o->name), (long long)a1);
    } else {
        int never;
        double e = snd_end(snd, &never);
        say(vm, "sound %s play from %lld  (%.2f s)", nm(o->name), (long long)a1, (e - vm->t) / 1000);
    }
}

static double py_floordiv(double a, double b)
{
    double mod = fmod(a, b), div = (a - mod) / b, fd;
    if (mod != 0 && ((b < 0) != (mod < 0))) { mod += b; div -= 1.0; }
    if (div != 0) { fd = floor(div); if (div - fd > 0.5) fd += 1.0; }
    else fd = copysign(0.0, a / b);
    return fd;
}

static void sound_stop(cb_vm *vm, cb_obj *o, val a1)
{
    cb_sound *snd = sound(vm, o);
    if (o->type == CB_T_STREAM) mgr_stop(vm, o, 0);
    if (!truthy(a1)) {
        snd_cut(snd, vm->t); snd->playing = 0;
        say(vm, "sound %s stop", nm(o->name));
    } else if (o->type == CB_T_STREAM) {
        if (snd_hw(snd, vm->t)) {
            stream_ring_out(vm, o);
            say(vm, "sound %s stop at the end of the ring", nm(o->name));
        }
    } else if (snd_hw(snd, vm->t) && snd_cur(snd)->loop) {
        cb_seg *s = snd_cur(snd);
        double per = (double)((s64)s->total * 1000) / s->rate;
        if (per == 0) vm_err(vm, "ZeroDivisionError: float floor division by zero");
        s64 done = (s64)py_floordiv(vm->t - s->t0, per) + 1;
        s->loop = 0; s->total = s->total * done;
        say(vm, "sound %s finish this pass (%.2f s)", nm(o->name), (s->t0 + done * per - vm->t) / 1000);
    }
}

static void sound_pass(cb_vm *vm, cb_obj *o)
{
    cb_sound *snd = o->snd;
    if (!snd || !snd->playing || snd_hw(snd, vm->t)) return;
    if (o->type == CB_T_STREAM) {
        if (snd->paused || !snd->has_flag8 || vm->t < snd->flag8_at) return;
        mgr_stop(vm, o, 0);
    }
    snd->playing = 0; snd_cut(snd, vm->t);
    if (o->name) {
        say(vm, "sound %s ended", nm(o->name));
        post(vm, o->type == CB_T_SOUND ? join(H_END, o->name) : o->name);
    }
}

static void sound_pause(cb_vm *vm, cb_obj *o, int pause)
{
    cb_sound *snd = sound(vm, o);
    if (pause && snd->playing && !snd->paused) {
        cb_seg *s = snd_cur(snd);
        if (s) {
            double done = (vm->t - s->t0) * s->rate / 1000;
            s64 k = (s64)done;
            snd->has_rest = 1; snd->rest_loop = s->loop; snd->rest_src = s->src; snd->rest_srclen = s->srclen;
            if (s->loop && s->srclen) {
                s64 st = k % (s64)s->srclen;
                snd->rest_off = (size_t)st; snd->rest_len = (s64)s->srclen - st;
            } else {
                s64 len = s->total - k;
                snd->rest_off = s->off + (size_t)(k < s->total ? k : s->total);
                snd->rest_len = len > 0 ? len : 0;
            }
            snd_cut(snd, vm->t);
        }
        snd->paused = 1;
        if (o->type == CB_T_STREAM) mgr_stop(vm, o, 0);
        say(vm, "sound %s pause", nm(o->name));
    } else if (!pause && snd->playing && snd->paused) {
        snd->paused = 0;
        if (o->type == CB_T_STREAM && !mgr_start(vm, MGR_OBJ, o, 1))
            say(vm, "sound %s resumed without the sound timer (ring repeats)", nm(o->name));
        if (!snd->has_rest) {
            snd_open(snd, vm->t, (const u8 *)"", 0, 0, 0, 0);
        } else if (!snd->rest_loop) {
            snd_open(snd, vm->t, snd->rest_src, snd->rest_srclen, snd->rest_off, snd->rest_len, 0);
        } else {
            cb_seg *g = snd_open(snd, vm->t, snd->data, snd->len, 0, (s64)snd->len, 1);
            g->t0 -= (double)(((s64)snd->len - snd->rest_len) * 1000) / (double)snd->rate;
            g->has_from = 1; g->from = vm->t;
        }
        say(vm, "sound %s resume", nm(o->name));
    }
}

/* --- overlays (0x409600 play, 0x409580 stop, 0x4095C0 seek, 0x409080 draw) ------------------------------------------- */

static void overlay_sound(cb_vm *vm, cb_obj *o, cb_overlay *ov, s64 frame, int stop)
{
    if (!o->ovsnd) o->ovsnd = sound_new(vm, NULL, 0, 22050, 0);
    if (stop) snd_cut(o->ovsnd, vm->t);
    else {
        const u8 *p; size_t n;
        ov_audio(vm, ov, frame, &p, &n);
        snd_open(o->ovsnd, vm->t, p, n, 0, (s64)n, 0)->heard = 1;      /* never late: it stays with its picture */
    }
}

static void overlay_play(cb_vm *vm, cb_obj *o, s64 a1)
{
    a1 = S32(a1);
    if (!o->ov) {
        const char *name = o->video_file ? o->video_file : o->video ? o->video->file : NULL;
        cb_overlay *ov = name ? open_gvd(vm, name) : NULL;
        if (!ov) { say(vm, "overlay video %s not found", name ? name : "None"); return; }
        o->ov = ov;
        say(vm, "overlay video %s open", ov->name);
    }
    if (a1 < 0) return;
    ov_start(o->ov, vm->t, a1);
    mgr_start(vm, MGR_OBJ, o, 2);
    overlay_sound(vm, o, o->ov, o->ov->f0, 0);
    if (!o->playing) {
        o->playing = 1;
        say(vm, "overlay video %s play from frame %lld", nm(o->name), (long long)a1);
    } else {
        say(vm, "overlay video %s seek to frame %lld", nm(o->name), (long long)a1);
    }
}

/* 0x409580 (vfunc +0x38): stop the video, its sound and its hold on the sound timer */
static void overlay_stop(cb_vm *vm, cb_obj *o)
{
    if (o->ov) {
        o->ov->running = 0; o->ov->has_script = 0;
        overlay_sound(vm, o, NULL, 0, 1);
        mgr_stop(vm, o, 1);
    }
    if (o->playing) say(vm, "overlay video %s stop", nm(o->name));
    o->playing = 0;
}

static void run(cb_vm *vm, const cb_script *s, u32 pc, cb_obj *overlay);

static void overlay_pass(cb_vm *vm, cb_obj *o)
{
    cb_overlay *ov = o->ov;
    if (!ov || !o->playing) return;
    if (ov->running) {
        s64 n = ov->g.n, target = ov_position(ov, vm->t);
        while (ov->cur < (target < n - 1 ? target : n - 1)) {
            ov->cur++;
            char err[200];
            cb_gsf *b = ov_block(ov, (u32)ov->cur, err, sizeof err);
            if (err[0]) {
                say(vm, "overlay video %s frame %lld bad object block: %s", nm(o->name), (long long)ov->cur, err);
                continue;
            }
            if (!b) continue;
            int kept = 0;
            for (u32 i = 0; i < b->nobjs; i++) {
                cb_obj *ob = b->objs[i];
                if (!ob) continue;
                if (ob->type == CB_T_TRIGGER) post(vm, ob->name);
                else if (ob->type == CB_T_SCRIPT) {
                    if (ov->blk && ov->blk != b) blk_free(ov->blk);
                    ov->blk = b; kept = 1;
                    script_from(&ov->script, b, ob, 1); ov->has_script = 1;
                }
            }
            if (!kept) blk_free(b);
        }
        if (target >= n) {
            ov->running = 0;
            mgr_stop(vm, o, 0);
        }
    }
    if (ov->running || ov->has_script) {
        if (ov->has_script) {
            cb_script s = ov->script;
            ov->has_script = 0;
            run(vm, &s, 0, o);
        }
        if (ov->running) return;
    }
    o->playing = 0;
    say(vm, "overlay video %s ended at frame %lld", nm(o->name), (long long)ov->cur);
    post(vm, join(H_END, o->name));
}

static void place(cb_vm *vm, cb_obj *o, s64 x, s64 y, int how);
static void anim_named(cb_obj *o, u32 name);

/* op 0E (0x4021D0): obj's current picture painted into the scene picture (its screen rectangle at scroll 0,
 * y less the picture's top), whatever obj's own flags, and again one wrap width on if it starts left of 640
 * (the repeated end of a wrapping picture); opaque pixels only, as our views draw */
static void stamp(cb_vm *vm, cb_obj *o)
{
    cb_obj *sc = vm->scene->pic;
    cb_rect rc;
    cb_blob data;
    if (!sc || !sc->pixels || !sc->w || !sc->h || !cb_current_picture(o, &rc, &data)) return;
    int sw = rc.r - rc.l, sh = rc.b - rc.t, w = (int)sc->w, h = (int)sc->h;
    if (sw <= 0 || sh <= 0) return;
    u8 *pix = malloc((size_t)sw * sh), *mask = malloc((size_t)sw * sh);
    if (!pix || !mask) abort();
    if (!cb_sprite(data.p, data.n, sw, sh, o->flags & 0x10, pix, mask)) {
        u8 *dst = (u8 *)sc->pixels;
        int ww = vm->scene->wrap ? vm->scene->range : 0;
        int x0 = o->x + rc.l, y0 = o->y + rc.t - (SCREEN_H - h) / 2;
        if (ww && o->x + rc.r < 0 && x0 + ww < SCREEN_W) x0 += ww;
        int passes = ww && x0 < SCREEN_W ? 2 : 1;   /* fixed before x0 moves (it was re-tested after: no copy) */
        for (int pass = 0; pass < passes; pass++, x0 += ww)
            for (int yy = 0; yy < sh; yy++) {
                int y = y0 + yy;
                if (y < 0 || y >= h) continue;
                for (int xx = 0; xx < sw; xx++) {
                    int x = x0 + xx;
                    if (mask[yy * sw + xx] == 1 && x >= 0 && x < w) dst[(size_t)y * w + x] = pix[yy * sw + xx];
                }
            }
    }
    free(pix); free(mask);
}

/* the overlay's own mini-interpreter (0x409260); returns 0, 1 = end, 2 = gosub *to */
static int overlay_op(cb_vm *vm, cb_obj *o, u32 op, val *a, int n, u32 *to)
{
    int me = !n || (!a[0].s && (a[0].i == 0 || a[0].i == (s64)o->name));
    if (op == 0x05 && me) o->flags |= 2;
    else if (op == 0x06 && me) o->flags &= ~2;
    else if (op == 0x0B || op == 0x1B) post(vm, as_int(vm, a[0]));
    else if (op == 0x0F && me) {
        /* 0x4093C5: moved by (a1, a2) from where it is now (0x41A340 with 5: left / top) */
        place(vm, o, o->x + S32(as_int(vm, a[1])), o->y + S32(as_int(vm, a[2])), 5);
    } else if (op == 0x16) { *to = (u32)(u64)as_int(vm, a[0]); return 2; }
    else if (op == 0x17) return 1;
    return 0;
}

/* --- events ----------------------------------------------------------------------------------------------------------- */

/* Our fix, not the original's (asked for by the developer, 12 December 2026).  vk700: the ceiling's collapse
 * (#059BA3C2, posted by the pillar two ticks after the third hit) pans away from the mummy.  In gb.exe the mummy
 * then recoils from the torch (frames 0-15) only if a torch click lands in those ~130 ms; otherwise the push that
 * scored the hit has gone on to the attack (a11).  The recoil is what fits, so it always plays: the mummy
 * #554D4DA6 goes into its in-place push #56E1E70F (a37-a52, frames 0-15, no move), from the frame it is on if
 * already being pushed (a21-a52), else from frame 0.  While the collapse runs, its ticks stop and the pan sets its
 * frame by how far the pan has got, so the recoil plays once and ends with the pan (the developer's choice: in the
 * original the collapse's slowness stretched it so).  Then the handler hides it. */
#define COLLAPSE_EVENT 0x059BA3C2u
#define MUMMY_OBJ 0x554D4DA6u
#define MUMMY_RECOIL 0x56E1E70Fu
static void collapse_recoil(cb_vm *vm, u32 h)
{
    if (h != COLLAPSE_EVENT) return;
    cb_obj *m = find(vm->scene, MUMMY_OBJ);
    if (!m || m->type != CB_T_ANIM) return;
    vm->recoil_hold = m;
    int f = m->seq >= 21 && m->seq <= 36 ? m->seq - 21 : m->seq >= 37 && m->seq <= 52 ? m->seq - 37 : 0;
    anim_named(m, MUMMY_RECOIL);
    start_seq(m, 37 + f);
    vm->recoil_from = f;
    say(vm, "anim %s -> %s frame %d at the collapse, slowed to the pan (our fix)", nm(MUMMY_OBJ), nm(MUMMY_RECOIL), f);
}

/* the pan's part of collapse_recoil: frame from + (15 - from) x the share of the way done */
static void recoil_step(cb_vm *vm, int left, int total)
{
    cb_obj *m = vm->recoil_hold;
    if (!m || total <= 0) return;
    if (left > total) left = 0;                 /* past the target round the wrap */
    int f = vm->recoil_from + (int)((15 - vm->recoil_from) * (double)(total - left) / total + 0.5);
    if (f > 15) f = 15;
    if (m->seq == 37 + f) return;
    start_seq(m, 37 + f);
    const char *e = getenv("CB_ANIM_DEBUG");        /* 2: as tick's sequence steps (tests) */
    if (e && atoi(e) >= 2) say(vm, "step #%08X sequence %d frame %d (pan)", m->name, m->seq, m->cur);
}

/* Our fix, not the original's (asked for by the developer, 12 December 2026; Microsoft KB Q158339).  hp340's sunglasses
   drops (#56D1EE5E/5F = a pair on the left statue, #56D1EE60/61 = on the right) remove the pair first and only then
   (gosub #14878A79 / #14878A7A) end if that statue already has a pair ($80000087 / $80000088).  So a second pair on
   a covered statue was destroyed, the other statue could never be covered and the scarab (#41529485) refused for
   good.  Ours skips those drops on a covered statue: nothing happens and the pair stays in the hand. */
static int sunglasses_covered(cb_vm *vm, u32 h)
{
    if (h == 0x56D1EE5Eu || h == 0x56D1EE5Fu) return truthy(var_read(vm, 0x80000087));
    if (h == 0x56D1EE60u || h == 0x56D1EE61u) return truthy(var_read(vm, 0x80000088));
    return 0;
}

static int raise_event(cb_vm *vm, u32 h)
{
    int done = 0;
    u32 off;
    cb_overlay *p = vm->player;
    if (p && p->has_script && h && entry(&p->script, h, &off)) {
        cb_script s = p->script;
        run(vm, &s, off, NULL);
        done = 1;
    }
    cb_scene *sc = vm->scene;
    if (!sc->has_script || !entry(&sc->script, h, &off)) return done;
    if (sunglasses_covered(vm, h)) { say(vm, "sunglasses on a covered statue: kept (ours)"); return done; }
    collapse_recoil(vm, h);
    cb_script s = sc->script;
    run(vm, &s, off, NULL);
    vm->recoil_hold = NULL;
    return 1;
}

static int screen_x(cb_vm *vm, const cb_obj *o)
{
    /* 0x41A410: less the scroll unless flag 1; off the left edge, on by the wrap width (+0x2A, 0x405300) */
    cb_scene *sc = vm->scene;
    if (o->flags & 1) return o->x;
    int x = o->x - sc->scroll, ww = sc->wrap ? sc->range : 0;
    if (ww && x + o->rect.r < 0 && x + o->rect.l + ww < SCREEN_W) x += ww;
    return x;
}

/* 0x4014F0 (vfunc 0x24 of types 1, 2, 5, 0C; types 3 and 4 call it first), every pass: in a wrapping scene the
 * object's x stays on the circle: x + box width < 0 -> + the wrap width, >= it -> - it (no flag test).  So a
 * sprite walking round vk700's room comes back into getrect's 0 .. 3000 (the mummy's pillar test, x 1600 -
 * 1700).  Parallax and curve offsets (+0x40 / +0x44) are ours at draw time, not in x. */
static void wrap_x(cb_vm *vm, cb_obj *o)
{
    cb_scene *sc = vm->scene;
    int ww = sc->wrap ? sc->range : 0;
    if (!ww) return;
    int x = o->x;
    if (x + o->bw < 0) x += ww;
    if (x + o->bw >= ww) x -= ww;
    if (x != o->x) { o->x = x; sync_pos(vm, o); }
}

static int point_in_poly(const u32 *pts, u32 n, s64 px, s64 py)
{
    int inside = 0;
    for (u32 i = 0; i < n; i++) {
        s64 x1 = pts[i] & 0xFFFF, y1 = pts[i] >> 16, x2 = pts[(i + 1) % n] & 0xFFFF, y2 = pts[(i + 1) % n] >> 16;
        if ((py < y1) == (py < y2) || y1 == y2) continue;
        s64 num = (x2 - x1) * (py - y1), den = y2 - y1;
        s64 q = llabs(num) / llabs(den) * (((num >= 0) == (den > 0)) ? 1 : -1);
        if (q + x1 > px) inside = !inside;
    }
    return inside;
}

static int hit(cb_vm *vm, const cb_obj *o, int x, int y, int scrolled)
{
    u32 t = o->type;
    if (t == 6 || t == 0x18 || t == 0x19 || t == 9 || t == 0x0B || t == 0x15 || t == 0x16) return 0;
    cb_rect r = o->rect;
    cb_blob pic = {0};
    int has = 0;
    if (t == 1 || t == 2 || t == 3 || t == 5 || t == 0x0C) has = cb_current_picture(o, &r, &pic);
    if (t == 0x11) { r.l = 0; r.t = 0; r.r = o->bw; r.b = o->bh; }
    int sx = scrolled ? screen_x(vm, o) : o->x;
    int L = sx + r.l, T = o->y + r.t, R = sx + r.r, B = o->y + r.b;
    if (!(L <= x && x < R && T <= y && y < B)) return 0;
    if (t == 0x11) return point_in_poly(o->list, o->nlist, x - L, y - T);
    if (has && pic.p && pic.n) {
        int w = r.r - r.l, h = r.b - r.t;
        u8 *pix = malloc((size_t)w * h), *msk = malloc((size_t)w * h);
        if (!pix || !msk) abort();
        int res = 1;
        if (!cb_sprite(pic.p, pic.n, w, h, o->flags & 0x10, pix, msk)) res = msk[(y - T) * w + (x - L)] != 0;
        free(pix); free(msk);
        return res;
    }
    return 1;
}

static cb_obj *hit_scene(cb_vm *vm, int x, int y, cb_scene *lst)
{
    if (!lst) lst = vm->view ? vm->view : vm->scene;
    int pic_h = (int)lst->pic->h, half = (SCREEN_H - pic_h) >> 1;
    int edge = y < half || y > pic_h + half;
    cb_obj *found = NULL;
    for (int i = 0; i < lst->objs.n; i++) {
        cb_obj *o = lst->objs.v[i];
        if (o == vm->held || (o->flags & 0x4002) || (edge && !(o->flags & 0x1000))) continue;
        if (hit(vm, o, x, y, lst == vm->scene)) {
            found = o;
            if (o->type == CB_T_BASE_E) {       /* the rope's hit test (0x40C970) keeps the point as its hand */
                o->rope_hx = x - (lst == vm->scene ? screen_x(vm, o) : o->x);
                o->rope_hy = y - o->y;
            } else if (o->type == CB_T_BASE_D) {    /* the tank's hit test (0x4159D0) steers by the point */
                cb_tank_mouse(tank_of(vm, o), x - (lst == vm->scene ? screen_x(vm, o) : o->x), y - o->y);
            }
        }
    }
    return found;
}

static cb_obj *hit_all(cb_vm *vm, int x, int y)
{
    cb_obj *o = hit_scene(vm, x, y, NULL);
    if (!o && vm->player)
        for (int i = 0; i < vm->player->hot.n; i++)
            if (hit(vm, vm->player->hot.v[i], x, y, 0)) o = vm->player->hot.v[i];
    return o;
}

static void click(cb_vm *vm, u32 target)
{
    u32 held = vm->held ? vm->held->name : 0;
    if (target) {
        if (held && raise_event(vm, join(held, target))) return;
        raise_event(vm, target);
    } else {
        if (held && raise_event(vm, join(held, H_BACKGROUND))) return;
        raise_event(vm, H_BACKGROUND);
    }
}

static void purse_click(cb_vm *vm, int x, int y);

static void click_at(cb_vm *vm, int x, int y)
{
    vm->has_pointer = 1; vm->px = x; vm->py = y;
    if (vm->purse && vm->view == vm->purse) { purse_click(vm, x, y); return; }
    cb_obj *o = hit_all(vm, x, y);
    say(vm, "click at (%d, %d) -> %s", x, y, o && o->name ? nm(o->name) : "background");
    click(vm, o && o->name ? o->name : 0);
}

static u32 held_name(cb_vm *vm) { return vm->held ? vm->held->name : 0; }

static void drop_at(cb_vm *vm, int x, int y)
{
    vm->has_pointer = 1; vm->px = x; vm->py = y;
    if (vm->purse && vm->view == vm->purse) return;
    cb_obj *o = hit_all(vm, x, y);
    if (!o || !o->name) return;
    u32 held = held_name(vm), e = join(H_DROP, o->name);
    say(vm, "drop at (%d, %d) on %s holding %s", x, y, nm(o->name), held ? nm(held) : "nothing");
    raise_event(vm, e);
    if (held_name(vm) != held) return;
    raise_event(vm, join(held, e));
    if (held_name(vm) != held) return;
    raise_event(vm, join(held, H_DROP));
}

/* --- the held object and the purse ---------------------------------------------------------------------------------- */

static void to_top(cb_scene *lst, cb_obj *o) { l_remove(&lst->objs, o); l_push(&lst->objs, o); }
static void unlist(cb_scene *lst, cb_obj *o) { if (lst) l_remove(&lst->objs, o); }

static void leave_scene(cb_vm *vm)
{
    cb_scene *sc = vm->scene;
    if (!sc) return;
    vm->recoil_hold = NULL;
    for (int i = 0; i < sc->objs.n;) {
        cb_obj *o = sc->objs.v[i];
        if ((o->flags & 0x2000) && o != vm->held && o != vm->pointer_obj) { l_remove_at(&sc->objs, i); l_push(&vm->carried, o); }
        else i++;
    }
    cb_obj *p = vm->pointer_obj;
    if (p) { unlist(sc, p); unlist(vm->purse, p); l_push(&vm->carried, p); }
}

/* --- colours of objects that move between scenes (0x4057F0, 0x405780, 0x401B30, 0x420BD0) ------------------- */

/* table[i] = the colour of `to` nearest to from[i] (squared RGB distance, the first of equals) */
static void remap_table(const u8 *from, const u8 *to, u8 table[256])
{
    for (int i = 0; i < 256; i++) {
        int best = -1, bd = 0;
        for (int k = 0; k < 256; k++) {
            int dr = to[3 * k] - from[3 * i], dg = to[3 * k + 1] - from[3 * i + 1], db = to[3 * k + 2] - from[3 * i + 2];
            int d = dr * dr + dg * dg + db * db;
            if (best < 0 || d < bd) { bd = d; best = k; }
        }
        table[i] = (u8)best;
    }
}

/* one picture's pixel bytes through the table, in place (sprite: skip, count, pixels ...; shadow sprite:
 * codes below 5 take one byte, others code, count, pixels) */
static void remap_picture(const cb_blob *b, int shadow, const u8 table[256])
{
    u8 *p = (u8 *)b->p;
    if (!p) return;
    s64 left = b->n;
    if (shadow) {
        while (left > 0) {
            if (*p < 5) { p += 2; left -= 2; continue; }
            u32 n = p[1];
            p += 2; left -= n + 2;
            for (u32 i = 0; i < n; i++, p++) *p = table[*p];
        }
    } else {
        while (left > 1) {
            u32 n = p[1];
            p += 2; left -= n + 2;
            for (u32 i = 0; i < n; i++, p++) *p = table[*p];
        }
    }
}

/* vfunc +0xC of the sprite classes: every frame (types 2 / 3 / 5) or the one picture (type 1) */
static void remap_object(cb_obj *o, const u8 table[256])
{
    if (o->flags & 4) return;
    int shadow = (o->flags & 0x10) != 0;
    if (o->type == CB_T_IMAGE) remap_picture(&o->data, shadow, table);
    else if (o->type == CB_T_ANIM || o->type == CB_T_PLACED || o->type == CB_T_FRAMES)
        for (u32 i = 0; i < o->nframes; i++) remap_picture(&o->frames[i].pic, shadow, table);
}

/* install (0x40F59D, not for video scenes): what came along from the last scene, and the purse, are moved to
 * the new scene's colours */
static void remap_install(cb_vm *vm, cb_obj *held, const u8 *pal, int purse_only)
{
    u8 table[256], ctable[256];
    remap_table(vm->purse_pal, pal, table);
    /* a restore's carried objects are still in keep.gsf's colours: one step straight to the scene's (our
     * choice; through the purse's palette the hand lost its skin tones and came out yellow) */
    if (vm->carried_pal) remap_table(vm->carried_pal, pal, ctable);
    cb_obj *done[512];
    int nd = 0;
    cb_list *lists[2] = {&vm->carried, &vm->purse->objs};
    cb_obj *one[1] = {held};
    for (int l = purse_only ? 1 : -1; l < 2; l++) {
        int n = l < 0 ? 1 : lists[l]->n;
        for (int i = 0; i < n; i++) {
            cb_obj *o = l < 0 ? one[0] : lists[l]->v[i];
            int seen = !o;
            for (int k = 0; k < nd && !seen; k++) seen = done[k] == o;
            if (seen) continue;
            remap_object(o, vm->carried_pal && l < 1 ? ctable : table);
            if (nd < 512) done[nd++] = o;
        }
    }
    cb_obj *pp = vm->purse->pic;
    if (pp && pp->pixels) {
        u8 *px = (u8 *)pp->pixels;
        for (size_t i = 0, n = (size_t)pp->w * pp->h; i < n; i++) px[i] = table[px[i]];
    }
    memcpy(vm->purse_pal, pal, 768);
}

static void carry_hand(cb_vm *vm)
{
    size_t size;
    char real[64];
    u8 *d = vm->open(vm->ctx, CB_FILE_GSF, "entry.gsf", &size, real, sizeof real);
    if (!d) return;
    free(d);
    cb_scene *e = scene_new(vm, "entry.gsf", 0);
    cb_obj *h = find(e, H_POINTER);
    if (h) {
        h->flags |= 0x2000;
        l_push(&vm->carried, h);
        if (vm->purse) remap_install(vm, NULL, e->pic->palette, 1);    /* as if entry had been installed */
    }
    scene_free(e);
}

static void purse_load(cb_vm *vm)
{
    if (vm->purse_tried) return;
    vm->purse_tried = 1;
    size_t size;
    char real[64];
    u8 *d = vm->open(vm->ctx, CB_FILE_GSF, "purse.gsf", &size, real, sizeof real);
    if (!d) return;
    free(d);
    vm->purse = scene_new(vm, "purse.gsf", 0);
    memcpy(vm->purse_pal, vm->purse->pic->palette, 768);
    for (int i = 0; i < vm->purse->objs.n; i++) vm->purse->objs.v[i]->flags |= 2;
    cb_obj *fc = find(vm->purse, H_FONTCOUNT);
    if (fc) fc->flags |= 0x4000;
}

static void take(cb_vm *vm, cb_obj *o)
{
    if (vm->held) vm->held->flags |= 2;
    vm->saved_flags = o->flags;
    o->flags |= 0x1001;
    vm->held = o;
}

static int stow(cb_vm *vm)
{
    cb_obj *h = vm->held, *p = vm->pointer_obj;
    if (h == p || !h) return 0;
    h->flags = vm->saved_flags;
    unlist(vm->scene, h);
    if (vm->purse) to_top(vm->purse, h);
    h->flags &= ~2;
    vm->held = p;
    if (p) { p->flags &= ~2; to_top(vm->view ? vm->view : vm->scene, p); }
    say(vm, "purse: put %s", nm(h->name));
    return 1;
}

static void place(cb_vm *vm, cb_obj *o, s64 x, s64 y, int how)
{
    int w = o->bw, h = o->bh;
    o->x = (int)((how & 4) ? x : (how & 8) ? x - w : x - (w >> 1));
    o->y = (int)((how & 1) ? y : (how & 2) ? y - h : y - (h >> 1));
    sync_pos(vm, o);
}

static void frame_hook(cb_vm *vm) { if (vm->frame_fn) vm->frame_fn(vm, vm->frame_ctx); }

/* 0x40FB40 / 0x40FCF0: the purse and the scene, stacked, slide up (or back down) 30 px a drawn frame, the held
 * object kept at the pointer, the edge scroll run each frame; no ticks in the loop.  Opening counts by the
 * purse's height, closing by the scene's (11 frames for 348 rows).  An opening turns back while the pointer is
 * above y 420 in its first 180 px; back at the start it gives up.  Otherwise the held object and the pointer
 * move into the new view list.  vm->slide = how far the purse has risen (for the player). */
static void edge_scroll(cb_vm *vm);

static void purse_slide(cb_vm *vm, int opening)
{
    int hp = (int)vm->purse->pic->h, h = opening ? hp : (int)vm->scene->pic->h, steps = 0, done = 30, step = 30;
    vm->sliding = 1;
    vm->slide = opening ? 0 : hp;
    while (h > done && done > 0) {
        vm->slide += opening ? step : -30;
        if (vm->held && vm->has_pointer) place(vm, vm->held, vm->px, vm->py, 0);
        if (opening && vm->has_pointer) step = vm->py < 420 && done <= 180 ? -30 : 30;
        done += opening ? step : 30;
        steps++;
        vm->t += vm->frame_ms;
        frame_hook(vm);
        edge_scroll(vm);
    }
    vm->sliding = 0;
    if (done <= 0) {
        say(vm, "purse turns back (%d frames)", steps);
        return;
    }
    cb_scene *nw = opening ? vm->purse : vm->scene;
    cb_obj *two[2] = {vm->held, vm->pointer_obj};
    for (int k = 0; k < 2; k++) {
        cb_obj *o = two[k];
        if (!o) continue;
        unlist(vm->view, o);
        if (l_index(&nw->objs, o) < 0) l_push(&nw->objs, o);
    }
    vm->view = nw;
    say(vm, "purse %s (%d frames)", opening ? "opens" : "closes", steps);
}

static void purse_pass(cb_vm *vm)
{
    if (!vm->purse || !vm->has_pointer || !vm->inv_enabled) return;
    int y = vm->py;
    if (y > 475 && vm->view != vm->purse) {
        s64 n = S32(as_int(vm, var_read(vm, TOKENS_VAR)));
        cb_obj *fc = find(vm->purse, H_FONTCOUNT);
        if (fc) {
            if (n == 0) fc->flags |= 2;
            else {
                char t[24];
                snprintf(t, sizeof t, "%lld", (long long)n);
                fc->text = (char *)vm_strdup(vm, t); fc->flags &= ~2;
            }
        }
        if (vm->held && vm->held->name == H_TOKEN) n--;
        else {
            cb_obj *tk = find(vm->purse, H_TOKEN);
            if (tk) tk->flags = ((u32)n <= 1) ? tk->flags | 2 : tk->flags & ~2;
        }
        cb_obj *pile = find(vm->purse, H_INVTOKEN);
        if (pile) pile->flags = n == 0 ? pile->flags | 2 : pile->flags & ~2;
        purse_slide(vm, 1);
    } else if (y < 20 && vm->view == vm->purse) {
        purse_slide(vm, 0);
    }
}

static void purse_click(cb_vm *vm, int x, int y)
{
    cb_scene *P = vm->purse;
    cb_obj *o = hit_scene(vm, x, y, P);
    if (vm->held == vm->pointer_obj) {
        if (!o) {
            for (int i = 0; i < P->objs.n; i++) {
                cb_obj *it = P->objs.v[i];
                if (it == vm->held || (it->flags & 0x4002)) continue;
                cb_rect r; cb_blob pic;
                pic_rect(it, &r, &pic);
                if (it->x + r.l <= x && x < it->x + r.r && it->y + r.t <= y && y < it->y + r.b) o = it;
            }
        }
        if (!o) return;
        if (o->name == H_TOKEN) o = find(P, H_INVTOKEN);
        if (o && o->name == H_INVTOKEN) {
            if (S32(as_int(vm, var_read(vm, TOKENS_VAR))) == 1) o->flags |= 2;
            o = find(P, H_TOKEN);
            if (!o) return;
            o->flags &= ~2;
        }
        take(vm, o);
        to_top(P, o);
        say(vm, "purse: take %s", nm(o->name));
        return;
    }
    cb_obj *h = vm->held;
    if (!h) return;
    cb_obj *pile = NULL;
    if (h->name == H_TOKEN) {
        pile = find(P, H_INVTOKEN);
        if (pile) place(vm, h, (s64)pile->x + 10, (s64)pile->y + 10, 5);
    }
    int bh = h->bh, l = h->x, t = h->y, b = h->y + bh;
    if (bh > 300) {
        cb_rect r; cb_blob pic;
        pic_rect(h, &r, &pic);
        if (t + r.t < 150) place(vm, h, l, t - (t + r.t) + 150, 5);
        else if (t + r.b > 350) place(vm, h, l, b - (t + r.b) + 350, 6);
    } else if (t < 150) place(vm, h, l, 150, 5);
    else if (b > 350) place(vm, h, l, 350, 6);
    stow(vm);
    if (pile && l_index(&P->objs, h) >= 0 && l_index(&P->objs, pile) >= 0) {
        l_remove(&P->objs, h);
        l_insert(&P->objs, l_index(&P->objs, pile) + 1, h);
    }
    for (int k = 0; k < 2; k++) {
        u32 a = COMBOS[k][0], b2 = COMBOS[k][1], joined = COMBOS[k][2];
        u32 other = h->name == a ? b2 : h->name == b2 ? a : 0;
        int has_other = h->name == a || h->name == b2;
        cb_obj *o2 = has_other ? find(P, other) : NULL;
        if (o2) {
            o2->flags |= 2; h->flags |= 2;
            cb_obj *j = find(P, joined);
            if (j) {
                j->flags &= ~2;
                place(vm, j, h->x, h->y, 5);
                say(vm, "purse: combine %s + %s -> %s", nm(h->name), nm(other), nm(joined));
            }
            break;
        }
    }
}

/* --- frames (0x411340) --------------------------------------------------------------------------------------------- */

static void view_trigger(cb_vm *vm, cb_obj *o)
{
    u8 f = o->f2e;
    if ((f & 0x14) == 0x14 || !(f & 3)) return;
    int x = screen_x(vm, o);
    int seen = x + o->rect.l < SCREEN_W && x + o->rect.r > 0 && o->y + o->rect.t < SCREEN_H && o->y + o->rect.b > 0;
    if (seen && !(f & 8)) {
        if (f & 1) { post(vm, o->name); f |= 0x10; }
        f |= 8;
    } else if (!seen && (f & 8)) {
        if (f & 2) { post(vm, o->name); f |= 0x10; }
        f &= ~8;
    }
    o->f2e = f;
}

static void hover_pass(cb_vm *vm)
{
    if (!vm->has_pointer || !vm->scene) return;
    cb_obj *o = hit_all(vm, vm->px, vm->py);
    u32 nw = o && (o->flags & 0x100) ? o->name : 0;
    if (nw == vm->hover) return;
    u32 old = vm->hover;
    vm->hover = nw;
    u32 kinds[2] = {H_EXIT, H_OVER}, hs[2] = {old, nw};
    for (int k = 0; k < 2; k++) {
        if (!hs[k]) continue;
        u32 e = join(kinds[k], hs[k]);
        say(vm, "pointer %s %s", k == 0 ? "leaves" : "over", nm(hs[k]));
        raise_event(vm, e);
        raise_event(vm, join(held_name(vm), e));
    }
}

/* 0x4111F0, after each pass of the scene loop: the pointer near a side edge scrolls the panorama, 16 / 8 / 4
 * px scaled by 60 / (measured frame rate + 1) (at most 64).  The game measured frames / elapsed ms; on our
 * fixed clock that is ceil(1000 / frame ms) - 1 (30 fps: 29, so 32 / 16 / 8 px a frame). */
/* 0x4111F0: the pointer near a side edge scrolls; then the 66 ms clock catches up (0x41124F), so animations,
 * the shake and animation-posted events go on through a scripted pan and the purse slide, which call this
 * every step (seen by the developer: vk700's mummy flails during the collapse pan, 12 December 2026).  After a
 * pass the clock has already caught up, so there it does nothing more. */
static void anim_catchup(cb_vm *vm);

static void edge_scroll(cb_vm *vm)
{
    cb_scene *sc = vm->scene;
    if (!sc) return;
    if (vm->has_pointer && !vm->pointer_out && !(vm->view && vm->view != sc)) {
        int x = vm->px, speed = x > 635 ? 16 : x < 5 ? -16 : x > 590 ? 8 : x < 50 ? -8 : x < 100 ? -4 : x > 540 ? 4 : 0;
        if (speed) {
            int fps = (int)ceil(1000.0 / vm->frame_ms) - 1;
            if (fps > 180) fps = 180;
            int dx = speed * 60 / (fps + 1);
            if (dx > 64) dx = 64;
            if (dx < -64) dx = -64;
            scroll_by(sc, dx);
        }
    }
    anim_catchup(vm);
}

/* Op 14 (0x404CC0): a palette effect for some ticks.  Mode 1 red (grey level in red, 8 ticks), 2 dark red (green
 * and blue 0x21, 10 ticks, shaking), 3 red (12, shaking), 4 brighter (x (r+g+b)/2+100 %, 10), 5 the colours as
 * they are (14, shaking); 0 ends it at once.  Other modes: as 3. */
static void fade(cb_vm *vm, int mode)
{
    if (mode == 0) {
        if (vm->fade_count) vm->fade_kind = vm->fade_count = vm->fade_off = vm->fade_shake = 0;
        return;
    }
    int kind = 1, count = 12, shake = 1;
    if (mode == 1) { count = 8; shake = 0; }
    else if (mode == 2) { kind = 2; count = 10; }
    else if (mode == 4) { kind = 4; count = 10; shake = 0; }
    else if (mode == 5) { kind = -1; count = 14; }
    if (kind >= 0) vm->fade_kind = kind;
    vm->fade_count = count; vm->fade_shake = shake;
}

/* 0x404920, each animation tick: count down; at 0 the colours come back and the picture goes back to its place;
 * while shaking the background moves by the count, up and down in turn */
static void fade_tick(cb_vm *vm)
{
    if (!vm->fade_count) return;
    if (!--vm->fade_count) vm->fade_kind = vm->fade_off = 0;
    else if (vm->fade_shake) vm->fade_off += vm->fade_off < 0 ? vm->fade_count : -vm->fade_count;
}

/* the 66 ms clock, catching up (the pass 0x411308 and the edge scroll 0x4111F0 both run it, on one clock):
 * the fade / shake count and each object's tick */
static void anim_catchup(cb_vm *vm)
{
    while (vm->t >= vm->next_anim) {
        vm->next_anim += ANIM_MS;
        fade_tick(vm);
        for (int i = 0; i < vm->scene->objs.n; i++) tick(vm, vm->scene->objs.v[i]);
    }
}

static void frame(cb_vm *vm, int has_dt, double dt)
{
    if (vm->held && vm->has_pointer) place(vm, vm->held, vm->px, vm->py, 0);
    raise_event(vm, H_ONFRAME);
    u32 *q = vm->queue;
    int nq = vm->nq;
    vm->queue = NULL; vm->nq = 0; vm->qcap = 0;
    for (int i = 0; i < nq; i++) raise_event(vm, q[i]);
    free(q);
    anim_catchup(vm);
    int n = vm->scene->objs.n;
    cb_obj **snap = malloc((n ? n : 1) * sizeof *snap);
    if (!snap) abort();
    memcpy(snap, vm->scene->objs.v, n * sizeof *snap);
    for (int i = 0; i < n; i++) {
        cb_obj *o = snap[i];
        if (o->type == CB_T_IMAGE || o->type == CB_T_ANIM || o->type == CB_T_PLACED || o->type == CB_T_OVERLAY ||
            o->type == CB_T_FRAMES || o->type == CB_T_TEXT)
            wrap_x(vm, o);
        if (o->type == CB_T_TRIGGER) view_trigger(vm, o);
        else if (o->type == CB_T_OVERLAY) overlay_pass(vm, o);
        else if (o->type == CB_T_SOUND || o->type == CB_T_STREAM) sound_pass(vm, o);
    }
    free(snap);
    hover_pass(vm);
    purse_pass(vm);
    edge_scroll(vm);
    vm->t += has_dt ? dt : vm->frame_ms;
    frame_hook(vm);
}

static void pan(cb_vm *vm, val tv)
{
    /* 0x411B50: 8 px a frame the shorter way round the range; a target below 8 on a wrapping picture is its
     * end.  Each frame also runs the edge scroll.  (The original does one still frame when already there
     * unless game +0x34; we do none, as before.)  Each step parks the mouse at (320, 0). */
    cb_scene *sc = vm->scene;
    int R = sc->range, cur = sc->scroll, target = (int)S32(as_int(vm, tv));
    if (target < 8 && sc->wrap) target = R;
    int half = R / 2, step = cur > target && cur - target < half ? -8 : target - cur > half ? -8 : cur != target ? 8 : 0;
    int steps = 0;
    /* the way still to go, in the pan's direction (for collapse_recoil) */
    #define PAN_LEFT() (!sc->wrap ? abs(target - sc->scroll) \
                        : step < 0 ? ((sc->scroll - target) % R + R) % R : ((target - sc->scroll) % R + R) % R)
    int total = step ? PAN_LEFT() : 0;
    while (step && abs(sc->scroll - target) >= 8 && steps < R / 8) {
        steps++;
        /* each step parks the mouse at (320, 0) first (SetCursorPos), so the edge scroll can't fight the pan */
        if (vm->has_pointer) { vm->px = SCREEN_W / 2; vm->py = 0; }
        vm->warp = 1; vm->warp_x = SCREEN_W / 2; vm->warp_y = 0;
        edge_scroll(vm);
        scroll_by(sc, step);
        recoil_step(vm, PAN_LEFT(), total);
        vm->t += vm->frame_ms;
        frame_hook(vm);
    }
    #undef PAN_LEFT
    say(vm, "pan to %d (%d steps)", target, steps);
}

/* --- the full-screen video of a video scene ------------------------------------------------------------------------ */

static void deliver(cb_vm *vm, cb_overlay *p, s64 upto)
{
    s64 last = (s64)p->g.n - 1;
    while (p->cur < (upto < last ? upto : last)) {
        p->cur++;
        if (!p->g.chunks[p->cur].objects) continue;
        char err[200];
        cb_gsf *b = ov_block(p, (u32)p->cur, err, sizeof err);
        if (err[0]) vm_err(vm, "Bad: %s frame %lld: %s", p->name, (long long)p->cur, err);
        p->hot.n = 0; p->has_script = 0;
        blk_free(p->blk);
        p->blk = b;
        for (u32 i = 0; i < b->nobjs; i++) {
            cb_obj *ob = b->objs[i];
            if (!ob) continue;
            if (ob->type == CB_T_TRIGGER) post(vm, ob->name);
            else if (ob->type == CB_T_SCRIPT) { script_from(&p->script, b, ob, 0); p->has_script = 1; p->pending = 1; }
            else if (ob->type != CB_T_VIDEO) { ob->hot_frame = (int)p->cur; l_push(&p->hot, ob); }
        }
    }
}

/* Our fix, not the original's code (asked for by the developer, 11 December 2026).  gb.exe loads the next scene with
 * a transition video's last frame still on screen; under DOSBox-X that takes 3-4 s (vk700 after vk710r1, where
 * the frame shows the ring gone from the mummy's finger; wv200 after Lizzy's fire video), and those frames are
 * meant to be seen.  We load at once, so the last frame of a transition (a video with a scene to follow) is
 * held this long; a skipped video isn't held. */
#define TRANSITION_HOLD_MS 2000.0

static void video_scene_end(cb_vm *vm)
{
    sb b = {0};
    sb_s(&b, "('video scene ended', ");
    sb_repr(&b, (val){0, vm->scene->name});
    sb_s(&b, ")");
    snprintf(vm->line, sizeof vm->line, "%s", b.p);
    free(b.p);
    vm->stop.kind = CB_STOP_VIDEO_END;
    vm_stop(vm, vm->line);
}

static void video_scene_step(cb_vm *vm)
{
    cb_overlay *p = vm->player;
    if (vm->hold_until > 0) {                       /* the transition's last frame, held (our fix) */
        vm->t += vm->frame_ms;
        frame_hook(vm);
        if (vm->t < vm->hold_until && !p->skipped) return;
        vm->hold_until = 0;
        video_scene_end(vm);
    }
    double dt;
    if (!p->is_paused) {
        double nxt = p->t0 + (double)(ov_position(p, vm->t) - p->f0 + 1) * p->ms;
        dt = nxt - vm->t;
        if (dt < 0.001) dt = 0.001;
    } else {
        dt = vm->frame_ms;
    }
    deliver(vm, p, ov_position(p, vm->t));
    if (!p->is_paused && ov_position(p, vm->t) >= (s64)p->g.n) {
        mgr_stop(vm, p, 1);
        say(vm, "video scene: video ended at frame %lld", (long long)p->cur);
        /* 0x411B03: the scene loop's end raises LEAVING in the video scene (dc850r1 and wolfrun drop what the
         * hand holds) */
        {
            u32 loff;
            if (vm->scene->has_script && entry(&vm->scene->script, H_LEAVING, &loff)) say(vm, "LEAVING");
        }
        raise_event(vm, H_LEAVING);
        if (vm->has_dest && !p->skipped && p->g.n > 0) {
            vm->hold_until = vm->t + TRANSITION_HOLD_MS;
            say(vm, "video scene: last frame held %.0f ms (our fix)", TRANSITION_HOLD_MS);
            return;
        }
        video_scene_end(vm);
    }
    int had = p->pending && p->has_script;
    cb_script s = p->script;
    p->pending = 0;
    if (had) run(vm, &s, 0, NULL);
    frame(vm, 1, dt);
    if (had) p->has_script = 0;
}

/* --- the executor (0x40FE80) ------------------------------------------------------------------------------------------- */

static u8 code8(cb_vm *vm, const cb_script *s, size_t p)
{
    if (p >= s->dn) vm_err(vm, "IndexError: script reads past the end at 0x%zX", p);
    return s->d[p];
}
static u32 code32(cb_vm *vm, const cb_script *s, size_t p)
{
    if (p + 4 > s->dn) vm_err(vm, "struct.error: script reads past the end at 0x%zX", p);
    return cb_u32(s->d + p);
}

static int vcmp(cb_vm *vm, val l, val r)
{
    if (!l.s != !r.s) vm_err(vm, "TypeError: comparing a string and a number");
    if (l.s) return strcmp(l.s, r.s);   /* code points = bytes: strcmp compares as unsigned char */
    s64 a = S32(l.i), c = S32(r.i);
    return a < c ? -1 : a > c;
}

static val eval(cb_vm *vm, const cb_script *s, size_t *pp)
{
    val st[256];
    int n = 0;
    size_t p = *pp;
    for (;;) {
        u8 b = code8(vm, s, p++);
        if (b == 0x08) break;
        if (n >= 255) vm_err(vm, "expression stack overflow");
        if (b == 0x00) { st[n++] = var_read(vm, code32(vm, s, p)); p += 4; }
        else if (b == 0x01) { st[n++] = VI(code32(vm, s, p)); p += 4; }
        else if (b == 0x22) {
            size_t e = p;
            while (code8(vm, s, e)) e++;
            st[n++] = (val){0, (const char *)s->d + p};
            p = e + 1;
        } else if (b == 0x21) {
            if (!n) vm_err(vm, "IndexError: ! on an empty stack");
            st[n - 1] = VI(!truthy(st[n - 1]));
        } else if (b == 0x55) {
            if (!n) vm_err(vm, "IndexError: neg on an empty stack");
            st[n - 1] = VI(S32(-as_int(vm, st[n - 1])));
        } else {
            if (n < 2) vm_err(vm, "IndexError: pop from empty list");
            val r = st[--n], l = st[--n], v = VI(0);
            int ints = !l.s && !r.s;
            s64 a = ints ? S32(l.i) : 0, c = ints ? S32(r.i) : 0;
            switch (b) {
            case 0x2B:
                if (l.s && r.s) {
                    size_t ln = strlen(l.s), rn = strlen(r.s);
                    char *d = cb_alloc(&vm->arena, ln + rn + 1);
                    memcpy(d, l.s, ln); memcpy(d + ln, r.s, rn);
                    v.s = d;
                } else if (ints) v.i = a + c;
                else vm_err(vm, "TypeError: + of a string and a number");
                break;
            case 0x2D: if (!ints) vm_err(vm, "TypeError: - of a string"); v.i = a - c; break;
            case 0x2A:
                if (ints) v.i = a * c;
                else if (l.s && r.s) vm_err(vm, "TypeError: string * string");
                else {
                    const char *str = l.s ? l.s : r.s;
                    s64 k = l.s ? S32(r.i) : S32(l.i);
                    size_t ln = strlen(str);
                    if (k < 0) k = 0;
                    if ((u64)k * ln > 1 << 20) vm_err(vm, "MemoryError: string repeat");
                    char *d = cb_alloc(&vm->arena, (size_t)k * ln + 1);
                    for (s64 i = 0; i < k; i++) memcpy(d + i * ln, str, ln);
                    v.s = d;
                }
                break;
            case 0x64: {
                u32 rr = (u32)(u64)as_int(vm, r);
                if (rr) v.i = (s64)((u32)(u64)as_int(vm, l) / rr);
                else v = l;
                break;
            }
            case 0x3D: v.i = (!l.s != !r.s) ? 0 : l.s ? strcmp(l.s, r.s) == 0 : a == c; break;
            case 0x2F: v.i = (!l.s != !r.s) ? 1 : l.s ? strcmp(l.s, r.s) != 0 : a != c; break;
            case 0x3C: v.i = vcmp(vm, l, r) < 0; break;
            case 0x3E: v.i = vcmp(vm, l, r) > 0; break;
            case 0x47: v.i = vcmp(vm, l, r) >= 0; break;
            case 0x4C: v.i = vcmp(vm, l, r) <= 0; break;
            case 0x26: v.i = truthy(l) && truthy(r); break;
            case 0x7C: v.i = truthy(l) || truthy(r); break;
            case 0x5B: if (!ints) vm_err(vm, "TypeError: [] of a string"); v = var_read(vm, (a + c) | 0x80000000); break;
            case 0x5F: if (!ints) vm_err(vm, "TypeError: _ of a string"); v.i = join(a, c); break;
            default: vm_err(vm, "KeyError: expression byte 0x%02X", b);
            }
            if (!v.s) v.i = S32(v.i);
            st[n++] = v;
        }
    }
    *pp = p;
    return n ? st[0] : VI(0);
}

/* wvsprintfA subset (hlvm.c_format) */
static const char *c_format(cb_vm *vm, val fmtv, const val *args, int nargs)
{
    sb b = {0};
    sb_add(&b, "", 0);
    sb fs = {0};
    sb_str(&fs, fmtv);
    const char *f = fs.p ? fs.p : "";
    int k = 0;
    while (*f) {
        if (*f != '%') {
            const char *e = strchr(f, '%');
            size_t n = e ? (size_t)(e - f) : strlen(f);
            sb_add(&b, f, n); f += n;
            continue;
        }
        const char *q = f + 1;
        char spec[24];
        size_t sn = 0;
        if (*q == '-') spec[sn++] = *q++;
        if (*q == '0') spec[sn++] = *q++;
        while (*q >= '0' && *q <= '9' && sn < 16) spec[sn++] = *q++;
        spec[sn] = 0;
        char cv = *q;
        if (!cv || !strchr("disxXcu%", cv)) { sb_add(&b, "%", 1); f++; continue; }
        f = q + 1;
        if (cv == '%') { sb_add(&b, "%", 1); continue; }
        val v = k < nargs ? args[k] : VI(0);
        k++;
        char fm[40];
        if (cv == 'd' || cv == 'i' || cv == 'u') {
            if (v.s) sb_str(&b, v);
            else { snprintf(fm, sizeof fm, "%%%slld", spec); sb_f(&b, fm, (long long)S32(v.i)); }
        } else if (cv == 'x' || cv == 'X') {
            snprintf(fm, sizeof fm, "%%%sll%c", spec, cv);
            sb_f(&b, fm, (unsigned long long)((u64)as_int(vm, v) & 0xFFFFFFFF));
        } else if (cv == 'c') {
            sb_char(&b, (unsigned)((u64)as_int(vm, v) & 0xFF));
        } else {
            sb_str(&b, v);
        }
    }
    free(fs.p);
    const char *r = vm_strdup(vm, b.p);
    free(b.p);
    return r;
}

static int op(cb_vm *vm, u32 op, val *a, int n, u32 *to);

static void run(cb_vm *vm, const cb_script *s, u32 pc, cb_obj *overlay)
{
    if (++vm->depth > MAX_DEPTH) vm_err(vm, "RecursionError: events nested too deep");
    size_t end = s->cs + s->cl, p = s->cs + pc;
    vm->fr[vm->depth].s = s; vm->fr[vm->depth].p = &p; vm->fr[vm->depth].overlay = overlay != NULL;
    long steps = 0;
    while (p < end) {
        if (++steps > 100000) vm_err(vm, "Bad: script runs away at 0x%zX", p - s->cs);
        u32 o = code32(vm, s, p);
        p += 4;
        int cond = 1, has_cond = 0;
        if (o & 0x80000000) {
            o &= 0x7FFFFFFF;
            cond = truthy(eval(vm, s, &p)); has_cond = 1;
        }
        val a[MAX_ARGS];
        int n = 0;
        const char *sig = o < 0x2D ? SIG[o] : "?";
        if (!sig) {
            u32 cnt = code32(vm, s, p);
            p += 4;
            if (cnt > MAX_ARGS) vm_err(vm, "Bad: %u arguments", cnt);
            for (u32 i = 1; i < cnt; i++) a[n++] = eval(vm, s, &p);
        } else {
            for (; *sig; sig++) {
                if (*sig == '3') { a[n++] = VI(code32(vm, s, p)); p += 4; }
                else a[n++] = eval(vm, s, &p);
            }
        }
        if (o == 0x26) {
            if (!overlay && !(has_cond && cond)) p = s->cs + (size_t)a[0].i;
            continue;
        }
        if (!cond) continue;
        u32 target = 0;
        int r = overlay ? overlay_op(vm, overlay, o, a, n, &target) : op(vm, o, a, n, &target);
        if (r == 1) break;
        if (r == 2) {
            u32 off;
            if (!entry(s, target, &off)) break;
            p = s->cs + off;
        }
    }
    vm->depth--;
}

/* A goto in gb.exe (op 21 -> 0x411C50) is an ordinary call: it plays the transition, loads the destination and
 * runs its start-up, then returns, and the handler that called it goes on with its next statement, now finding
 * objects in the new scene (0x40FF33 loop; checked 12 December 2026).  vk710 relies on it: it takes the ring,
 * goes to vk700, then plays #320C0FFA, vk700's key-item jingle; hp140, vk600, vv200, dc400 and wv800 hide,
 * set or test things after coming back.  Ours stops at a goto, so keep_rest notes the handlers' remaining code
 * (innermost first, scene scripts only) and, in follow mode, run_cont runs it once the destination is in. */
static cb_file *file_of(cb_vm *vm, const u8 *d)
{
    for (cb_file *f = vm->files; f; f = f->next) if (f->g.file == d) return f;
    return NULL;
}

static void keep_rest(cb_vm *vm)
{
    /* leftovers still waiting belong to a goto this one is nested in (the destination's start-up or its
       transition did this goto): in gb.exe they run after ours, so they stay behind the new ones */
    int old = vm->ncont;
    struct { cb_script s; u32 pc; cb_file *f; } was[16];
    memcpy(was, vm->cont, sizeof vm->cont);
    vm->ncont = 0;
    for (int d = vm->depth; d >= 1 && vm->ncont < 16; d--) {
        const cb_script *s = vm->fr[d].s;
        cb_file *f = file_of(vm, s->d);
        if (vm->fr[d].overlay || !f) break;         /* an overlay's or a video block's code: not kept */
        vm->cont[vm->ncont].s = *s;
        vm->cont[vm->ncont].pc = (u32)(*vm->fr[d].p - s->cs);
        vm->cont[vm->ncont].f = f;
        vm->ncont++;
    }
    for (int i = 0; i < old && vm->ncont < 16; i++) {
        vm->cont[vm->ncont].s = was[i].s; vm->cont[vm->ncont].pc = was[i].pc; vm->cont[vm->ncont].f = was[i].f;
        vm->ncont++;
    }
}

static void stop_tuple(cb_vm *vm, const char *kind, const val *a, int n, int list)
{
    sb b = {0};
    sb_f(&b, "('%s', ", kind);
    if (list) sb_s(&b, "[");
    for (int i = 0; i < n; i++) {
        if (i) sb_s(&b, ", ");
        sb_repr(&b, a[i]);
    }
    sb_s(&b, list ? "])" : ")");
    snprintf(vm->line, sizeof vm->line, "%s", b.p);
    free(b.p);
    vm->stop.kind = CB_STOP_SHELL;
    vm_stop(vm, vm->line);
}

static int op(cb_vm *vm, u32 code, val *a, int n, u32 *to)
{
    cb_scene *sc = vm->scene;
    cb_obj *obj = n ? findv(sc, a[0]) : NULL;
    switch (code) {
    case 0x01: case 0x02:
        if (!obj) break;
        if (obj->type == CB_T_ANIM) {
            u32 nm = (u32)(as_int(vm, a[1]) & 0xFFFFFFFF);
            anim_named(obj, nm);
            static int dbg = -1;                    /* CB_ANIM_DEBUG=1: log animation changes (tests) */
            if (dbg < 0) dbg = getenv("CB_ANIM_DEBUG") != NULL;
            if (dbg) say(vm, "anim #%08X -> #%08X = sequence %d frame %d at %d,%d", obj->name, nm, obj->seq, obj->cur, obj->x, obj->y);
        }
        else if (obj->type == CB_T_OVERLAY) overlay_play(vm, obj, as_int(vm, a[1]));
        else if (obj->type == CB_T_SOUND || obj->type == CB_T_STREAM) sound_play(vm, obj, as_int(vm, a[1]));
        else if (obj->type == CB_T_BASE_D) tank_key(vm, obj, (u32)(as_int(vm, a[1]) & 0xFFFFFFFF));
        break;
    case 0x03: if (obj) obj->name = (u32)(u64)as_int(vm, a[1]); break;
    case 0x05: if (obj) obj->flags |= 2; break;
    case 0x06: if (obj) obj->flags &= ~2; break;
    case 0x07:
        if (obj && obj->type == CB_T_OVERLAY) {
            overlay_stop(vm, obj);
        } else if (obj && (obj->type == CB_T_SOUND || obj->type == CB_T_STREAM)) {
            sound_stop(vm, obj, a[1]);
        }
        break;
    case 0x08:
        if (obj && (obj->type == CB_T_SOUND || obj->type == CB_T_STREAM)) {
            if (snd_hw(sound(vm, obj), vm->t)) sound_stop(vm, obj, VI(0));
            else sound_play(vm, obj, 0);
        }
        break;
    case 0x09: case 0x0A:
        if (obj) {
            int i = l_index(&sc->objs, obj), j = code == 0x09 ? i + 1 : i - 1;
            if (j >= 0 && j < sc->objs.n) { cb_obj *t = sc->objs.v[i]; sc->objs.v[i] = sc->objs.v[j]; sc->objs.v[j] = t; }
        }
        break;
    case 0x0B: raise_event(vm, (u32)(u64)as_int(vm, a[0])); break;
    case 0x0C: {
        cb_obj *o = ((u64)as_int(vm, a[0]) & 0xFFFFFFFF) == H_POINTER ? vm->held : obj;
        if (o) {
            var_write_i(vm, a[1], screen_x(vm, o)); var_write_i(vm, a[2], o->y);
        }
        break;
    }
    case 0x0D: var_write(vm, a[0], a[1]); break;
    case 0x0E:      /* 0x4049B0 -> vfunc +0x1C (0x4021D0): paint obj into the background */
        if (obj) stamp(vm, obj);
        break;
    case 0x0F:
        if (obj) { obj->x = (int)S32(as_int(vm, a[1])); obj->y = (int)S32(as_int(vm, a[2])); sync_pos(vm, obj); }
        break;
    case 0x10: {
        cb_overlay *p = vm->player;
        if (p) {
            s64 f = S32(as_int(vm, a[0])) + (truthy(a[1]) ? (p->cur > 0 ? p->cur : 0) : 0);
            if (f < 0) f = 0;
            if (f > (s64)p->g.n - 1) f = (s64)p->g.n - 1;
            int paused = p->is_paused;
            ov_start(p, vm->t, f); p->cur = f - 1;
            if (paused) { p->is_paused = 1; p->paused = vm->t; }
            else overlay_sound(vm, &vm->player_obj, p, f, 0);
            say(vm, "video seek to frame %lld", (long long)f);
        } else {
            sb b = {0};
            sb_s(&b, "video seek (no full-screen video) [");
            for (int i = 0; i < n; i++) { if (i) sb_s(&b, ", "); sb_repr(&b, a[i]); }
            sb_s(&b, "]");
            say(vm, "%s", b.p);
            free(b.p);
        }
        break;
    }
    case 0x11: vm->t += (double)as_int(vm, a[0]); break;
    case 0x12: if (obj) obj->scale = as_int(vm, a[1]); break;
    case 0x13: pan(vm, a[0]); break;
    case 0x14: { sb b = {0}; sb_s(&b, "fade "); sb_str(&b, a[0]); say(vm, "%s", b.p); free(b.p);
        fade(vm, (int)S32(as_int(vm, a[0]))); break; }
    case 0x15: {
        cb_overlay *ov = obj && obj->type == CB_T_OVERLAY ? obj->ov : NULL;
        if (ov) {
            s64 f = S32(as_int(vm, a[1])) + (truthy(a[2]) ? ov_position(ov, vm->t) : 0);
            if (f != ov_position(ov, vm->t) || !ov->running) ov_start(ov, vm->t, f);
            obj->playing = (u8)ov->running;
            say(vm, "overlay video %s seek to frame %lld", nm(obj->name), (long long)ov->f0);
        }
        break;
    }
    case 0x16: *to = (u32)((u64)as_int(vm, a[0]) & 0xFFFFFFFF); return 2;
    case 0x17: return 1;
    case 0x18:
        if (obj) { stow(vm); take(vm, obj); to_top(sc, obj); say(vm, "grab %s", nm(obj->name)); }
        break;
    case 0x19:
        if (truthy(a[0])) stow(vm);
        else if (vm->held && vm->held != vm->pointer_obj) {
            cb_obj *h = vm->held, *p;
            h->flags = vm->saved_flags;
            unlist(sc, h); unlist(vm->purse, h); l_push(&sc->objs, h);
            p = vm->held = vm->pointer_obj;
            if (p) { unlist(sc, p); unlist(vm->purse, p); l_push(&sc->objs, p); p->flags &= ~2; }
            say(vm, "release %s", nm(h->name));
        }
        break;
    case 0x1B: post(vm, as_int(vm, a[0])); break;
    case 0x1C: {
        cb_obj *o2 = findv(sc, a[1]);
        if (obj && o2) {
            int x = obj->x, y = obj->y;
            obj->x = o2->x; obj->y = o2->y; o2->x = x; o2->y = y;
            sync_pos(vm, obj); sync_pos(vm, o2);
        }
        break;
    }
    case 0x1D:
        if (!vm->purse) vm_err(vm, "Bad: op 0x1D not modelled");
        if (truthy(a[1])) {
            stow(vm);
            cb_obj *o = findv(vm->purse, a[0]);
            if (o) {
                o->flags &= ~2;
                unlist(vm->purse, o); l_push(&sc->objs, o);
                take(vm, o);
                say(vm, "inventory: take %s", nm(o->name));
            }
        } else if (obj) {
            if (obj == vm->held) stow(vm);
            else { unlist(sc, obj); l_push(&vm->purse->objs, obj); }
            obj->flags |= 2;
            say(vm, "inventory: put away %s", nm(obj->name));
        }
        break;
    case 0x1E: {
        int has_sub = n > 0;
        val sub = has_sub ? a[0] : VI(0);
        int is0 = has_sub && !sub.s && sub.i == 0, is2 = has_sub && !sub.s && sub.i == 2, is3 = has_sub && !sub.s && sub.i == 3;
        if (is0 && n > 1) {
            cb_obj *o = find(vm->view ? vm->view : sc, H_RIDWALL);
            s64 k = S32(as_int(vm, a[1]));
            if (o && o->type == CB_T_OVERLAY && k >= 0 && k < NRIDWALL && !RIDWALL[k]) {
                var_write_i(vm, VI(RIDDLE_UNLOCK + (u32)k), 0);    /* ours: skip it, as if it had played */
                post(vm, join(H_END, o->name));
                say(vm, "ridwall video %d is not on the disc: skipped", (int)k);
            } else if (o && o->type == CB_T_OVERLAY && k >= 0 && k < NRIDWALL) {
                if (o->playing) mgr_stop(vm, o, 1);
                o->ov = NULL; o->playing = 0;
                o->video_file = RIDWALL[k];
                say(vm, "ridwall video %s", RIDWALL[k]);
            }
        } else if (is2 && n > 2) {
            if (vm->held) {
                vm->has_pointer = 1; vm->px = (int)S32(as_int(vm, a[1])); vm->py = (int)S32(as_int(vm, a[2]));
                place(vm, vm->held, vm->px, vm->py, 5);
                say(vm, "pointer moved to (%d, %d)", vm->px, vm->py);
            }
        } else if (is3 && n > 1) {
            vm->f5c = a[1];
        } else if (has_sub && !sub.s && sub.i == 4 && n > 2) {
            /* 0x40CD00 (ms210, every pass): a2 hangs from rope a1's end: 0x41A310 = x plus the scroll unless
             * screen-fixed, centred on x, top at y (+ the list's y offset, 0 here as for moveto) */
            cb_obj *r = find(sc, (u32)(u64)as_int(vm, a[1]));
            cb_obj *m = r && r->type == CB_T_BASE_E ? find(sc, (u32)(u64)as_int(vm, a[2])) : NULL;
            if (m) place(vm, m, r->rope_tx + ((m->flags & 1) ? 0 : sc->scroll), r->rope_ty, 1);
        } else if (vm->nmenu && has_sub && !sub.s && sub.i == 1 && n > 1) {
            /* 0x40C760: a shell request; +4 = a1 (#1A82A38A counts as 2), +8 = a2 */
            vm->req = S32(as_int(vm, a[1]));
            if ((u32)vm->req == 0x1A82A38A) vm->req = 2;
            vm->req2 = n > 2 ? a[2] : VI(0);
        } else {
            sb b = {0};
            sb_s(&b, "scene op [");
            for (int i = 0; i < n; i++) { if (i) sb_s(&b, ", "); sb_repr(&b, a[i]); }
            sb_s(&b, "]");
            say(vm, "%s", b.p);
            free(b.p);
            stop_tuple(vm, "scene", a, n, 1);
        }
        break;
    }
    case 0x1F:
        if (vm->nmenu) { vm->menu_stop = 1; break; }    /* a menu's loop ends after this pass */
        say(vm, "stop"); vm_stop(vm, "('stop',)"); break;
    case 0x20: if (obj) l_remove(&sc->objs, obj); break;
    case 0x21: {
        if (S32(as_int(vm, a[2])) >= 0) pan(vm, a[2]);
        /* 0x411C8B: the goto (0x411C50) raises LEAVING in the old scene before anything else; 14 scenes use it
         * (wv60b puts the chalk back, ms210 puts the fishing line away, sounds stop, ...) */
        {
            u32 loff;
            if (sc->has_script && entry(&sc->script, H_LEAVING, &loff)) say(vm, "LEAVING");
        }
        raise_event(vm, H_LEAVING);
        sb b = {0};
        sb_s(&b, "goto ");
        if (truthy(a[0])) { sb_s(&b, "video "); sb_repr(&b, a[0]); }
        else sb_s(&b, "(no video)");
        sb_s(&b, " -> ");
        sb_str(&b, a[1]);
        sb_f(&b, " scroll %lld", (long long)S32(as_int(vm, a[3])));
        say(vm, "%s", b.p);
        free(b.p);
        {
            sb c = {0};
            sb_s(&c, "('goto', ");
            sb_repr(&c, a[0]); sb_s(&c, ", "); sb_repr(&c, a[1]);
            sb_f(&c, ", %lld)", (long long)S32(a[3].i));
            snprintf(vm->line, sizeof vm->line, "%s", c.p);
            free(c.p);
        }
        vm->stop.kind = CB_STOP_GOTO;
        vm->stop.video[0] = vm->stop.scene[0] = 0;
        if (a[0].s) snprintf(vm->stop.video, sizeof vm->stop.video, "%s", a[0].s);
        if (a[1].s) snprintf(vm->stop.scene, sizeof vm->stop.scene, "%s", a[1].s);
        vm->stop.scroll = (int)S32(a[3].i);
        keep_rest(vm);
        vm_stop(vm, vm->line);
        break;
    }
    case 0x22: vm->inv_enabled = truthy(a[0]); break;
    case 0x23: if (obj) obj->flags = truthy(a[1]) ? (obj->flags | 0x2000) : (obj->flags & ~0x2000); break;
    case 0x24: {
        s64 lo = S32(as_int(vm, a[1])), hi = S32(as_int(vm, a[2]));
        var_write_i(vm, a[0], hi >= lo ? lo + msrand(vm) % (hi - lo + 1) : lo);
        break;
    }
    case 0x27: {
        cb_obj *o = n ? findv(sc, a[0]) : NULL;
        if (n > 1 && !a[1].s) vm_err(vm, "TypeError: the format is not a string");
        const char *text = n > 1 ? c_format(vm, a[1], a + 2, n - 2) : "";
        if (o && o->type == CB_T_STREAM) {
            size_t len = strlen(text);
            u8 *ref = cb_alloc(&vm->arena, len + 1);
            memcpy(ref, text, len);
            o->ref.p = ref; o->ref.n = (u32)len + 1;
            if (o->snd) {
                cb_sound *s = o->snd;
                for (int i = 0; i < vm->nsnds; i++)     /* hlvm makes a new Sound: last in the list */
                    if (vm->snds[i] == s) {
                        memmove(vm->snds + i, vm->snds + i + 1, (vm->nsnds - i - 1) * sizeof *vm->snds);
                        vm->snds[vm->nsnds - 1] = s;
                        break;
                    }
                snd_cut(s, vm->t);
                const u8 *d; size_t dn;
                sound_data(vm, o, &d, &dn);
                s->data = d ? d : (const u8 *)""; s->len = d ? dn : 0;
                s->paused = 0; s->loop = 0; s->has_flag8 = 0; s->has_rest = 0;
                memset(s->ring, 0x80, sizeof s->ring);
            }
        } else if (o) {
            o->text = (char *)text;
        }
        sb b = {0};
        if (!n) vm_err(vm, "IndexError: text with no object");
        sb_f(&b, "text %s ", nmv(vm, a[0]));
        sb_repr(&b, (val){0, text});
        say(vm, "%s", b.p);
        free(b.p);
        break;
    }
    case 0x28: if (obj) obj->flags |= (u16)(as_int(vm, a[1]) & 0xFFFF); break;
    case 0x29: if (obj) obj->flags &= (u16)(~as_int(vm, a[1]) & 0xFFFF); break;
    case 0x2A: if (obj) for (int i = 0; i < 4; i++) obj->clip[i] = (s32)S32(as_int(vm, a[1 + i])); break;
    case 0x2B: {
        cb_obj *o = ((u64)as_int(vm, a[0]) & 0xFFFFFFFF) == H_POINTER ? vm->held : obj;
        if (o) {
            cb_rect r; cb_blob pic;
            pic_rect(o, &r, &pic);
            var_write_i(vm, a[1], o->x + r.l); var_write_i(vm, a[2], o->y + r.t);
            var_write_i(vm, a[3], o->x + r.r); var_write_i(vm, a[4], o->y + r.b);
        }
        break;
    }
    case 0x2C: {
        cb_overlay *ov = obj && obj->type == CB_T_OVERLAY ? obj->ov : NULL;
        int pause = truthy(a[1]);
        if (!truthy(a[0]) && vm->player) { ov = vm->player; obj = &vm->player_obj; }
        if (ov) {
            if (pause && !ov->is_paused) {
                ov->is_paused = 1; ov->paused = vm->t;
                if (obj) overlay_sound(vm, obj, ov, 0, 1);
            } else if (!pause && ov->is_paused) {
                ov->t0 += vm->t - ov->paused; ov->is_paused = 0;
                if (obj && (obj->playing || obj == &vm->player_obj)) {
                    s64 f = ov_position(ov, vm->t);
                    overlay_sound(vm, obj, ov, f > 0 ? f : 0, 0);
                }
            }
        } else if (obj && (obj->type == CB_T_SOUND || obj->type == CB_T_STREAM)) {
            sound_pause(vm, obj, pause);
        }
        say(vm, "%s %s", pause ? "pause" : "resume", truthy(a[0]) ? nmv(vm, a[0]) : "video");
        break;
    }
    case 0x04: case 0x1A: case 0x25: case 0x00: break;
    default: vm_err(vm, "Bad: op 0x%X not modelled", code);
    }
    return 0;
}

/* --- loading a scene (0x40F2E0 .. 0x411A21) ------------------------------------------------------------------------- */

static int same_name(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

/* type 2 vfunc +0x34 (0x41B1B0): start the animation named `name` (table b); none named 0 = sequence 0 */
static void anim_named(cb_obj *o, u32 name)
{
    for (u32 i = 0; i < o->nb; i++) {
        u16 *e = o->seq_b[i];
        if ((e[0] | (u32)e[1] << 16) == name) { start_seq(o, e[2]); return; }
    }
    if (!name) start_seq(o, 0);
}

/* Between scenes (0x411B08, the scene loop's end, which runs after a goto has put the next scene in; then
 * 0x41186B, as the unload set game +0x34; then 0x411976, the next loop's start): the default pointer is shown,
 * the mouse goes to the middle of the screen (SetCursorPos) with the held object there, the default pointer
 * restarts its animation 0 (its normal look) and nothing is hovered; then the held object is shown.  (We show
 * the default pointer only when it is what's held; with an item held the original would show both, not
 * checked.) */
static void scene_change(cb_vm *vm)
{
    cb_obj *p = vm->pointer_obj, *h = vm->held;
    if (p && (!h || h == p)) p->flags &= ~2;
    if (vm->has_pointer) { vm->px = SCREEN_W / 2; vm->py = SCREEN_H / 2; }
    vm->warp = 1; vm->warp_x = SCREEN_W / 2; vm->warp_y = SCREEN_H / 2;
    if (h) place(vm, h, SCREEN_W / 2, SCREEN_H / 2, 0);
    if (p && p->type == CB_T_ANIM) anim_named(p, 0);
    vm->hover = 0;
    if (h) h->flags &= ~2;
}

static void load(cb_vm *vm, const char *name, int scroll)
{
    int first = vm->scene == NULL;
    cb_obj *held = first || vm->held == vm->pointer_obj ? NULL : vm->held;
    leave_scene(vm);
    vm->hold_until = 0;
    cb_scene *old = vm->scene;
    /* the unload (0x40F2E0) gives every object vfunc +0x38(1): an overlay video stops (0x409580), sound
     * and timer too.  We only cut its sound when its file was freed, and the timer kept the file: Lizzy
     * talked on over the next scene (wv100 -> wv102's trash can, 11 December 2026) */
    if (old)
        for (int i = 0; i < old->objs.n; i++)
            if (old->objs.v[i]->type == CB_T_OVERLAY) overlay_stop(vm, old->objs.v[i]);
    vm->scene = has_ext(name, ".gvd") ? scene_video(name) : scene_new(vm, name, scroll);
    if (old == vm->view) vm->view = NULL;
    scene_free(old);
    if (vm->player && vm->player_obj.ovsnd && !vm->player_obj.ovsnd->dead) {
        snd_cut(vm->player_obj.ovsnd, vm->t); vm->player_obj.ovsnd->dead = 1;
    }
    vm->player = NULL;
    say(vm, "scene %s scroll %d", vm->scene->name, vm->scene->scroll);
    purse_load(vm);
    if (first && !same_name(name, "entry.gsf")) carry_hand(vm);
    cb_scene *sc = vm->view = vm->scene;
    cb_obj *p = find(sc, H_POINTER);
    if (p) { p->flags |= 0x1000; to_top(sc, p); }
    vm->pointer_obj = p;
    if (held) {
        to_top(sc, held);
        if (p && p != held) p->flags |= 2;
        vm->held = held;
    } else {
        vm->held = p;
    }
    for (int i = 0; i < vm->carried.n; i++) {
        cb_obj *c = vm->carried.v[i], *ex = NULL;
        for (int k = 0; k < sc->objs.n; k++)
            if (sc->objs.v[k]->name == c->name && sc->objs.v[k] != c) { ex = sc->objs.v[k]; break; }
        if (ex) {
            if (vm->held == ex) { vm->held = c; c->flags &= ~2; }
            if (vm->pointer_obj == ex) vm->pointer_obj = c;
            l_remove(&sc->objs, ex);
        }
        to_top(sc, c);
        if (sc->has_video) c->flags |= 2;
    }
    if (vm->purse && !sc->has_video) remap_install(vm, held, sc->pic->palette, 0);
    vm->carried.n = 0;
    if (!vm->pointer_obj && !sc->has_video) {
        vm->pointer_obj = find(sc, H_POINTER);
        if (!vm->held) vm->held = vm->pointer_obj;
    }
    if (vm->pointer_obj) to_top(sc, vm->pointer_obj);
    vm->inv_enabled = sc->has_video || !vm->purse ? 0 : 1;
    collect(vm);
    if (sc->has_video) {
        cb_overlay *pl = open_gvd(vm, sc->video);
        if (pl) {
            vm->player = pl;
            say(vm, "video scene: full-screen video %s", pl->name);
        } else {
            say(vm, "video scene: video %s not found", sc->video);
        }
    }
    vm->fade_kind = vm->fade_count = vm->fade_off = vm->fade_shake = 0;     /* a new list, its own palette */
    scene_change(vm);
    raise_event(vm, 0);
    /* 0x4119E6: a video scene (game +0x80) without a default pointer (+0x18) hides the held object (+0x14), so
     * an item just taken isn't drawn over the video (vk710's ring under the mummy's lunge, vk710r1) */
    if (vm->player && !vm->pointer_obj && vm->held) vm->held->flags |= 2;
    if (vm->player) {
        ov_start(vm->player, vm->t, 0);
        mgr_start(vm, MGR_PLAYER, vm->player, 2);
        memset(&vm->player_obj, 0, sizeof vm->player_obj);
        vm->player_obj.ov = vm->player;
        overlay_sound(vm, &vm->player_obj, vm->player, 0, 0);
    }
}

/* --- public ------------------------------------------------------------------------------------------------------------- */

cb_vm *cb_vm_new(cb_vm_open_fn open, void *ctx, double fps)
{
    init_names();
    cb_vm *vm = calloc(1, sizeof *vm);
    if (!vm) abort();
    vm->open = open; vm->ctx = ctx;
    vm->frame_ms = 1000 / fps;
    vm->rand_s = 1;
    vm->f5c = VI(1);            /* game +0x5C: set, so Space skips a transition (the intro) and goes on */
    vm->next_anim = ANIM_MS;
    return vm;
}

void cb_vm_free(cb_vm *vm)
{
    if (!vm) return;
    if (vm->purse == vm->view || vm->scene == vm->view) vm->view = NULL;
    scene_free(vm->scene); scene_free(vm->purse);
    for (cb_file *f = vm->files, *nx; f; f = nx) { nx = f->next; cb_gsf_free(&f->g); free(f); }
    for (cb_overlay *o = vm->overlays, *nx; o; o = nx) {
        nx = o->next_all;
        if (vm->video_free_fn) vm->video_free_fn(vm->video_free_ctx, &o->g);
        cb_gvd_close(&o->g); free(o->file); blk_free(o->blk); free(o->hot.v); free(o->audio); free(o->astart); free(o);
    }
    for (cb_file *f = vm->grave, *nx; f; f = nx) { nx = f->next; cb_gsf_free(&f->g); free(f); }
    for (int i = 0; i < vm->nsnds; i++) { free(vm->snds[i]->segs); free(vm->snds[i]); }
    free(vm->snds);
    for (int i = 0; i < vm->nblobs; i++) free(vm->blobs[i].p);
    free(vm->blobs); free(vm->queue); free(vm->carried.v);
    vmap_free(&vm->bits); vmap_free(&vm->ints);
    cb_arena_free(&vm->arena);
    free(vm);
}

/* --- the mix (hlvm.mix): 8-bit samples centred on 0x80, scaled by volume, summed ---------------------------- */

static void mix_segs(cb_vm *vm, s64 i0, int n, int rate, double until, float *acc, int once_only)
{
    s64 iend = i0 + n;
    for (int si = 0; si < vm->nsnds; si++) {
        cb_sound *snd = vm->snds[si];
        for (int g = 0; g < snd->nsegs; g++) {
            cb_seg *s = &snd->segs[g];
            if (once_only && s->loop) continue;
            if (!s->heard) {
                double miss = (double)i0 * 1000 / rate - s->t0;
                s->heard = 1;
                if (miss > 1 && miss < 50 && !s->has_from) s->late = miss;     /* else its first moment would be lost */
            }
            double t0 = s->t0 + s->late;
            s64 L = s->loop ? (s64)s->srclen : s->total;
            if (L <= 0 || !s->srclen) continue;
            double frm = s->has_from ? s->from : t0;
            double end = s->has_cut ? s->cut + s->late : until;
            if (end > until) end = until;
            if (!s->loop) {
                double e2 = t0 + (double)(L * 1000) / s->rate;
                if (e2 < end) end = e2;
            }
            s64 a = (s64)(frm * rate / 1000), b = (s64)(end * rate / 1000);
            if (a < 0) a = 0;
            if (a < i0) a = i0;
            if (b > iend) b = iend;
            double step = s->rate / rate;
            for (s64 i = a; i < b; i++) {
                s64 k = (s64)(((double)i - t0 * rate / 1000) * step);
                if (s->loop) { k %= L; if (k < 0) k += L; }
                else if (k >= L) break;
                if (k < 0) continue;
                u8 v = s->src[(s->off + (size_t)k) % s->srclen];
                float *q = &acc[i - i0];
                *q = (float)((double)*q + (v - 128) * s->gain);
            }
        }
    }
}

void cb_vm_mix(cb_vm *vm, s64 i0, int n, int rate, double until, float *acc)
{
    mix_segs(vm, i0, n, rate, until, acc, 0);
}

/* During a maze the scenes' clock stands still, but DirectSound kept playing what was started: the one-shot
 * sounds (the drop's grate clank) go on with the maze's clock, the loops wait.  Afterwards they are cut at the
 * stopped clock, so nothing plays twice. */
void cb_vm_mix_once(cb_vm *vm, s64 i0, int n, int rate, double until, float *acc)
{
    mix_segs(vm, i0, n, rate, until, acc, 1);
}

double cb_vm_once_left(const cb_vm *vm, double t)
{
    double end = t;
    for (int si = 0; si < vm->nsnds; si++) {
        const cb_sound *snd = vm->snds[si];
        for (int g = 0; g < snd->nsegs; g++) {
            const cb_seg *s = &snd->segs[g];
            if (s->loop || !s->rate) continue;
            double e = s->t0 + (double)(s->total * 1000) / s->rate;
            if (s->has_cut && s->cut < e) e = s->cut;
            if (e > end) end = e;
        }
    }
    return end - t;
}

void cb_vm_cut_once(cb_vm *vm, double t)
{
    for (int si = 0; si < vm->nsnds; si++) {
        cb_sound *snd = vm->snds[si];
        for (int g = 0; g < snd->nsegs; g++) {
            cb_seg *s = &snd->segs[g];
            if (s->loop || (s->has_cut && s->cut <= t)) continue;
            s->has_cut = 1;
            s->cut = t;
        }
    }
}

int cb_mix_out(const float *acc, int n, double headroom, s16 *out)
{
    double g = 256 * pow(10.0, -headroom / 20), full = 32767.0, knee = 0.8 * full;
    int over = 0;
    for (int i = 0; i < n; i++) {
        double v = acc[i] * g;
        if (fabs(v) > 32767) over++;
        if (headroom) {
            double a = fabs(v);
            if (a > knee) {
                double y = knee + (full - knee) * tanh((a - knee) / (full - knee));
                v = v > 0 ? y : -y;
            }
            out[i] = (s16)(s64)v;
        } else {
            s64 k = (s64)v;
            out[i] = (s16)(k < -32768 ? -32768 : k > 32767 ? 32767 : k);
        }
    }
    return over;
}

void cb_vm_mixed(cb_vm *vm, double t)
{
    for (int si = 0; si < vm->nsnds;) {
        cb_sound *snd = vm->snds[si];
        for (int g = 0; g < snd->nsegs;) {
            cb_seg *s = &snd->segs[g];
            int open = g == snd->seg;
            double end = s->has_cut ? s->cut + s->late : 1e300;
            if (!s->loop) {
                s64 L = s->total;
                double e2 = s->t0 + s->late + (double)(L * 1000) / s->rate;
                if (e2 < end) end = e2;
            }
            if (end <= t && !open) {
                memmove(s, s + 1, (snd->nsegs - g - 1) * sizeof *s);
                snd->nsegs--;
                if (snd->seg > g) snd->seg--;
            } else {
                g++;
            }
        }
        if (snd->dead && !snd->nsegs) {
            free(snd->segs); free(snd);
            memmove(vm->snds + si, vm->snds + si + 1, (vm->nsnds - si - 1) * sizeof *vm->snds);
            vm->nsnds--;
        } else {
            si++;
        }
    }
}

void cb_vm_set_video_free(cb_vm *vm, void (*fn)(void *ctx, struct cb_gvd *g), void *ctx)
{
    vm->video_free_fn = fn; vm->video_free_ctx = ctx;
}

void cb_vm_set_log(cb_vm *vm, void (*fn)(void *, const char *), void *ctx) { vm->log_fn = fn; vm->log_ctx = ctx; }
void cb_vm_set_on_frame(cb_vm *vm, void (*fn)(cb_vm *, void *), void *ctx) { vm->frame_fn = fn; vm->frame_ctx = ctx; }

#define GUARDED(body) do { \
        jmp_buf jb; jmp_buf *prev = vm->jb; \
        vm->jb = &jb; \
        int r_ = setjmp(jb); \
        if (r_) { vm->jb = prev; vm->depth = 0; return r_; } \
        body; \
        vm->jb = prev; \
        return CB_VM_OK; \
    } while (0)

int cb_vm_load(cb_vm *vm, const char *name, int scroll)
{
    vm->stop.kind = CB_STOP_NONE;
    GUARDED(load(vm, name, scroll));
}

static void step(cb_vm *vm);

static int type_key(cb_vm *vm, int vk);
int cb_vm_skip_video(cb_vm *vm);

/* --- the shell: menus, saving, restoring (gb.exe 0x420510 options, 0x41FD50 save, 0x420230 restore, 0x420860
 *     pages; doc/formats.md "The shell") ------------------------------------------------------------------------- */

/* Each menu is a scene of its own run by a loop of its own: the game's lists are parked (+0x14 held, +0x18
 * default, +0x20 view, +0x28 scene, +0x58 ...), the menu's .gsf installed and its event 0 raised, then passes
 * run until op 1F (stop); the request op 1E 1 left in game +4 says what to do.  Only the options menu has a
 * POINTER of its own; the save, restore and page menus borrow the default pointer.  Ours runs as a state
 * machine between steps (shell_pass), the same sequence. */

static void menu_loop_start(cb_vm *vm)          /* 0x411930: each turn of a menu's loop */
{
    if (vm->held) vm->held->flags &= ~2;
    vm->menu_stop = 0;
    if (!vm->menu_keep) raise_event(vm, 0);     /* +0x40 keeps a prompt or typing up across turns */
    vm->menu_keep = 0;
    vm->hover = 0;
}

static void menu_pause(cb_vm *vm, cb_scene *sc, int pause)     /* 0x412000(2) / 0x412090(2): vfunc +0x3C / +0x40 */
{
    if (pause) {
        vm->menu_paused.n = 0;
        for (int i = 0; sc && i < sc->objs.n; i++) {
            cb_obj *o = sc->objs.v[i];
            if ((o->type == CB_T_SOUND || o->type == CB_T_STREAM) && o->snd && o->snd->playing && !o->snd->paused) {
                sound_pause(vm, o, 1); l_push(&vm->menu_paused, o);
            } else if (o->type == CB_T_OVERLAY && o->ov && o->playing && !o->ov->is_paused) {
                o->ov->is_paused = 1; o->ov->paused = vm->t;
                overlay_sound(vm, o, o->ov, 0, 1);
                l_push(&vm->menu_paused, o);
            }
        }
    } else {
        for (int i = 0; i < vm->menu_paused.n; i++) {
            cb_obj *o = vm->menu_paused.v[i];
            if (o->type == CB_T_OVERLAY && o->ov && o->ov->is_paused) {
                o->ov->t0 += vm->t - o->ov->paused; o->ov->is_paused = 0;
                s64 f = ov_position(o->ov, vm->t);
                overlay_sound(vm, o, o->ov, f > 0 ? f : 0, 0);
            } else if (o->type == CB_T_SOUND || o->type == CB_T_STREAM) {
                sound_pause(vm, o, 0);
            }
        }
        vm->menu_paused.n = 0;
    }
}

static void typing_stop(cb_vm *vm)              /* 0x41F1F0(0) */
{
    if (vm->typing) { vm->typing->text = vm->typing_old; vm->typing = NULL; }
}

static void typing_start(cb_vm *vm, cb_obj *o)  /* 0x41F1F0(o): the label shows an empty edit buffer */
{
    typing_stop(vm);
    if (!o) return;
    vm->typed[0] = 0;
    vm->typing_old = o->text;
    o->text = vm->typed;
    vm->typing = o;
}

static void show_named(cb_vm *vm, const char *name, int show)  /* 0x41FD20 */
{
    cb_obj *o = find(vm->view ? vm->view : vm->scene, cb_hash(name));
    if (o) o->flags = show ? o->flags & ~2 : o->flags | 2;
}

static void fill_labels(cb_vm *vm)              /* 0x41FC30: SAVEGAME0-9 into fontGAME0-9 ("" if none) */
{
    for (int i = 0; i < 10; i++) {
        char label[64] = "", nm8[16];
        if (vm->slot_rd) vm->slot_rd(vm->slot_ctx, i, label, sizeof label, NULL, NULL);
        snprintf(nm8, sizeof nm8, "fontGAME%d", i);
        cb_obj *o = find(vm->scene, cb_hash(nm8));
        if (o) o->text = (char *)vm_strdup(vm, label);
    }
}

/* the menu's own list in: the default pointer (borrowed) goes on top, else the menu's POINTER; the purse (and
 * a borrowed pointer) take the menu's colours (0x40F520, 0x4057F0 / 0x405110) */
static void menu_install(cb_vm *vm, cb_scene *m, cb_obj *dflt)
{
    vm->scene = vm->view = m;
    cb_obj *p = dflt;
    if (!p) { p = find(m, H_POINTER); if (p) p->flags |= 0x1000; }
    if (p) { to_top(m, p); p->flags &= ~2; }
    vm->pointer_obj = vm->held = p;
    if (vm->purse && m->pic) remap_install(vm, dflt, m->pic->palette, dflt ? 0 : 1);
    vm->inv_enabled = 0;
    vm->hover = 0;
    vm->fade_kind = vm->fade_count = vm->fade_off = vm->fade_shake = 0;
    collect(vm);
}

static void menu_enter(cb_vm *vm, int kind, const char *name)
{
    if (vm->nmenu >= MAX_MENUS) { say(vm, "menu %s: too deep", name); return; }
    if (kind == MENU_OPTIONS) {
        if (vm->purse && vm->view == vm->purse) {       /* the purse closes at once (0x420531) */
            cb_obj *two[2] = {vm->held, vm->pointer_obj};
            for (int k = 0; k < 2; k++) if (two[k]) { unlist(vm->purse, two[k]); to_top(vm->scene, two[k]); }
            vm->view = vm->scene;
        }
        menu_pause(vm, vm->scene, 1);
    }
    cb_obj *dflt = kind == MENU_OPTIONS ? NULL : vm->pointer_obj;
    cb_scene *m = scene_new(vm, name, 0);
    cb_park *pk = &vm->park[vm->nmenu++];
    pk->kind = kind; pk->scene = vm->scene; pk->view = vm->view; pk->held = vm->held;
    pk->pointer_obj = vm->pointer_obj; pk->saved_flags = vm->saved_flags; pk->inv_enabled = vm->inv_enabled;
    if (dflt) { unlist(pk->scene, dflt); if (pk->view != pk->scene) unlist(pk->view, dflt); }
    say(vm, "menu %s", m->name);
    menu_install(vm, m, dflt);
    raise_event(vm, 0);                         /* 0x4108A0(0), then the loop raises it again */
    if (kind == MENU_SAVE || kind == MENU_RESTORE) fill_labels(vm);
    vm->save_err = vm->ovw_shown = vm->load_err = 0;
    menu_loop_start(vm);
}

/* back out of the top menu; resume = an ordinary leave (else the caller drops the game too) */
static void menu_leave(cb_vm *vm, int resume)
{
    if (!vm->nmenu) return;
    typing_stop(vm);
    cb_park *pk = &vm->park[--vm->nmenu];
    cb_scene *m = vm->scene;
    cb_obj *dflt = pk->kind != MENU_OPTIONS ? vm->pointer_obj : NULL;
    if (dflt) unlist(m, dflt);
    vm->scene = pk->scene; vm->view = pk->view; vm->held = pk->held; vm->pointer_obj = pk->pointer_obj;
    vm->saved_flags = pk->saved_flags; vm->inv_enabled = pk->inv_enabled;
    if (dflt) to_top(vm->view ? vm->view : vm->scene, dflt);
    say(vm, "menu %s closed", m->name);
    scene_free(m);
    if (!resume) return;
    if (vm->pointer_obj && vm->pointer_obj->type == CB_T_ANIM) anim_named(vm->pointer_obj, H_START);
    if (vm->purse && vm->scene->pic)
        remap_install(vm, dflt, vm->scene->pic->palette, dflt ? 0 : 1);
    if (pk->kind == MENU_OPTIONS) menu_pause(vm, vm->scene, 0);
    vm->hover = 0;
    collect(vm);
    if (vm->nmenu) menu_loop_start(vm);         /* the menu below goes round its loop again */
}

/* every menu gone and the game's scene dropped, its sounds cut (vfunc +0x38(0)): for new game and restore */
static void shell_drop_game(cb_vm *vm)
{
    while (vm->nmenu) menu_leave(vm, 0);
    vm->menu_paused.n = 0;
    cb_scene *sc = vm->scene;
    for (int i = 0; sc && i < sc->objs.n; i++) {
        cb_obj *o = sc->objs.v[i];
        cb_sound *ss[2] = {o->snd, o->ovsnd};
        for (int j = 0; j < 2; j++) if (ss[j] && !ss[j]->dead) { snd_cut(ss[j], vm->t); ss[j]->playing = 0; }
        if (o->flags & 0x2000) { l_remove_at(&sc->objs, i); i--; }     /* nothing comes along */
    }
    if (sc && vm->pointer_obj) unlist(sc, vm->pointer_obj);
    if (vm->purse && vm->pointer_obj) unlist(vm->purse, vm->pointer_obj);
    vm->held = vm->pointer_obj = NULL;
    vm->carried.n = 0;
    vm->view = vm->scene;
}

static void purse_reload(cb_vm *vm)             /* purse.gsf again, all hidden, fontCOUNT unclickable */
{
    scene_free(vm->purse);
    vm->purse = NULL; vm->purse_tried = 0;
    purse_load(vm);
}

/* --- the save (0x41F370 write, 0x41F6F0 read; tools/gbsave.py) */

typedef struct obuf { u8 *p; size_t n, cap; } obuf;
static void ob_put(obuf *b, const void *p, size_t n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->p = realloc(b->p, b->cap); if (!b->p) abort(); }
    memcpy(b->p + b->n, p, n); b->n += n;
}
static void ob_u32(obuf *b, u32 v) { u8 x[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)}; ob_put(b, x, 4); }
static void ob_u16(obuf *b, u32 v) { u8 x[2] = {(u8)v, (u8)(v >> 8)}; ob_put(b, x, 2); }
static void ob_obj(obuf *b, const cb_obj *o)
{
    ob_u32(b, o->name); ob_u16(b, (u16)(s16)o->x); ob_u16(b, (u16)(s16)o->y); ob_u16(b, (u16)o->flags);
}

#define SAVE_FLAGS 500                          /* the flag table's size in the game's own saves */
#define SAVE_NUMBERS 400                        /* the number table's size (0x40F454) */

/* the game's scene, held object and default: the parked ones while a menu is up */
static u8 *save_blob(cb_vm *vm, size_t *n)
{
    cb_scene *sc = vm->nmenu ? vm->park[0].scene : vm->scene;
    cb_obj *held = vm->nmenu ? vm->park[0].held : vm->held;
    obuf b = {0};
    ob_u32(&b, (u32)vm->mazes);
    char name[0x41];
    snprintf(name, sizeof name, "%s", sc->name);
    ob_u32(&b, (u32)strlen(name) + 1); ob_put(&b, name, strlen(name) + 1);
    ob_u32(&b, (u32)sc->scroll);
    u32 nb = SAVE_FLAGS, ni = SAVE_NUMBERS;
    for (u32 i = 0; i < vm->bits.cap; i++)
        if (vm->bits.used[i] && truthy(vm->bits.vals[i]) && vm->bits.keys[i] + 1 > nb) nb = vm->bits.keys[i] + 1;
    for (u32 i = 0; i < vm->ints.cap; i++)
        if (vm->ints.used[i] && !vm->ints.vals[i].s && vm->ints.vals[i].i && vm->ints.keys[i] + 1 > ni) ni = vm->ints.keys[i] + 1;
    ob_u16(&b, nb);
    u8 *raw = calloc(nb / 8 + 1, 1);
    if (!raw) abort();
    for (u32 i = 0; i < vm->bits.cap; i++)
        if (vm->bits.used[i] && truthy(vm->bits.vals[i]) && vm->bits.keys[i] < nb)
            raw[vm->bits.keys[i] >> 3] |= (u8)(1 << (vm->bits.keys[i] & 7));
    ob_put(&b, raw, nb / 8 + 1);
    free(raw);
    ob_u16(&b, ni);
    for (u32 k = 0; k < ni; k++) {
        val *v = vmap_slot(&vm->ints, k, 0);
        ob_u32(&b, v && !v->s ? (u32)v->i : 0);
    }
    u32 nc = 0;
    for (int i = 0; i < sc->objs.n; i++) if ((sc->objs.v[i]->flags & 0x2000) || sc->objs.v[i] == held) nc++;
    ob_u32(&b, nc);
    for (int i = 0; i < sc->objs.n; i++) if ((sc->objs.v[i]->flags & 0x2000) || sc->objs.v[i] == held) ob_obj(&b, sc->objs.v[i]);
    cb_scene *P = vm->purse;
    ob_u32(&b, P ? (u32)P->objs.n : 0);
    for (int i = 0; P && i < P->objs.n; i++) ob_obj(&b, P->objs.v[i]);
    if (held) ob_u32(&b, held->name);
    *n = b.n;
    return b.p;
}

static u32 rd_u32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 rd_u16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

/* 0x41F6F0: the save's scene comes in as a goto would, with its variables, the carried objects taken from
 * keep.gsf, the purse reloaded and filled, then the held one taken.  0 = a bad save (nothing changed). */
static int restore_game(cb_vm *vm, const u8 *b, size_t n)
{
    size_t p = 0;
#define NEED(k) do { if (p + (k) > n) return 0; } while (0)
    NEED(8);
    u32 mazes = rd_u32(b); u32 nl = rd_u32(b + 4); p = 8;
    if (nl > 0x40 || nl == 0) return 0;
    NEED(nl + 4);
    char name[0x41];
    memcpy(name, b + p, nl); name[nl] = 0; p += nl;
    s32 scroll = (s32)rd_u32(b + p); p += 4;
    NEED(2); u32 nb = rd_u16(b + p); p += 2;
    const u8 *bits = b + p; size_t bl = nb ? nb / 8 + 1 : 0; NEED(bl); p += bl;
    NEED(2); u32 ni = rd_u16(b + p); p += 2;
    const u8 *ints = b + p; NEED((size_t)ni * 4); p += (size_t)ni * 4;
    NEED(4); u32 nc = rd_u32(b + p); p += 4;
    const u8 *car = b + p; NEED((size_t)nc * 10); p += (size_t)nc * 10;
    NEED(4); u32 np = rd_u32(b + p); p += 4;
    const u8 *pur = b + p; NEED((size_t)np * 10); p += (size_t)np * 10;
    int has_held = p + 4 <= n;
    u32 held_name = has_held ? rd_u32(b + p) : 0;
#undef NEED
    say(vm, "restore %s scroll %d", name, scroll);
    shell_drop_game(vm);
    vmap_free(&vm->bits); vmap_free(&vm->ints);
    for (u32 k = 0; k < nb; k++)            /* through var_write: drops a riddle with no video (RIDWALL) */
        if (bits[k >> 3] >> (k & 7) & 1) var_write_i(vm, VI(0x80000000u | k), 1);
    for (u32 k = 0; k < ni; k++) { s32 v = (s32)rd_u32(ints + 4 * k); if (v) *vmap_slot(&vm->ints, k, 1) = VI(v); }
    vm->mazes = (int)mazes;
    purse_reload(vm);
    cb_scene *keep = scene_new(vm, "keep.gsf", 0);
    u8 table[256];
    remap_table(keep->pic->palette, vm->purse_pal, table);
    memcpy(vm->keep_pal, keep->pic->palette, 768);
    vm->carried_pal = vm->keep_pal;             /* the carried ones are re-mapped as the scene goes in */
    for (u32 i = 0; i < nc; i++) {
        const u8 *e = car + 10 * i;
        cb_obj *o = find(keep, rd_u32(e));
        if (!o) continue;
        unlist(keep, o);
        place(vm, o, (s16)rd_u16(e + 4), (s16)rd_u16(e + 6), 5);
        o->flags = rd_u16(e + 8) | 0x2000;
        l_push(&vm->carried, o);
    }
    for (u32 i = 0; vm->purse && i < np; i++) {
        const u8 *e = pur + 10 * i;
        cb_obj *o = find(vm->purse, rd_u32(e));
        if (!o && (o = find(keep, rd_u32(e))) != NULL) { unlist(keep, o); remap_object(o, table); to_top(vm->purse, o); }
        if (!o) continue;
        place(vm, o, (s16)rd_u16(e + 4), (s16)rd_u16(e + 6), 5);
        o->flags = rd_u16(e + 8);
    }
    scene_free(keep);
    vm->ncont = 0;                              /* a restore is not a goto's destination */
    load(vm, name, scroll);
    if (vm->scene->has_video)                   /* no install remap there: into the purse's colours as before */
        for (int i = 0; i < vm->scene->objs.n; i++)
            if (vm->scene->objs.v[i]->flags & 0x2000) remap_object(vm->scene->objs.v[i], table);
    vm->carried_pal = NULL;
    if (has_held && held_name && (!vm->pointer_obj || vm->pointer_obj->name != held_name)) {
        cb_obj *o = find(vm->scene, held_name);
        if (o) { take(vm, o); to_top(vm->scene, o); o->flags &= ~2; }
    }
    return 1;
}

static void new_game(cb_vm *vm)                 /* options request 4 (0x42073B) */
{
    say(vm, "new game");
    shell_drop_game(vm);
    vmap_free(&vm->bits); vmap_free(&vm->ints);
    vm->mazes = 0;
    purse_reload(vm);
    vm->ncont = 0;
    load(vm, "ENTRY.GSF", 0);
}

static void quit_game(cb_vm *vm)
{
    vm->stop.kind = CB_STOP_QUIT;
    vm_stop(vm, "('quit',)");
}

static void save_request(cb_vm *vm)             /* 0x41FD50's switch (0x420204 -> 0x4201DC) */
{
    s64 r = vm->req;
    if (r == 17) {                              /* as if Enter were pressed */
        type_key(vm, 0x0D);
        if (vm->req != 20) { menu_loop_start(vm); return; }
        r = 20;
    }
    if (r == 0 || r == 1) { menu_leave(vm, 1); return; }
    if (r >= 10 && r <= 15) {
        if (vm->save_err || vm->ovw_shown) vm->menu_keep = 1;
        else {
            typing_stop(vm);
            cb_obj *o = find(vm->view, (u32)(u64)as_int(vm, vm->req2));
            if (o && o->text && o->text[0]) {
                vm->ovw_slot = (int)(r - 10); vm->ovw_obj = o; vm->ovw_shown = 1; vm->menu_keep = 1;
                show_named(vm, "OVERWRITE", 1); show_named(vm, "OVERWRITEOK", 1); show_named(vm, "OVERWRITECANCEL", 1);
            } else if (o) {
                typing_start(vm, o); vm->type_slot = (int)(r - 10); vm->menu_keep = 1;
            }
        }
    } else if (r == 16) {
        typing_stop(vm);
    } else if (r == 20) {
        size_t n;
        u8 *blob = save_blob(vm, &n);
        int ok = vm->slot_wr && vm->type_slot >= 0 && vm->slot_wr(vm->slot_ctx, vm->type_slot, vm->typed, blob, n);
        free(blob);
        say(vm, "save slot %d \"%s\" %s", vm->type_slot, vm->typed, ok ? "written" : "failed");
        typing_stop(vm);
        if (ok) { menu_leave(vm, 1); return; }
        show_named(vm, "ERRORSAVINGGAME", 1); show_named(vm, "ERRORSAVINGGAMEOK", 1);
        vm->menu_keep = 1; vm->save_err = 1;
    } else if (r == 25) {
        show_named(vm, "ERRORSAVINGGAME", 0); show_named(vm, "ERRORSAVINGGAMEOK", 0);
        vm->save_err = 0;
    } else if (r == 26) {
        vm->menu_keep = 1; vm->ovw_shown = 0;
        typing_start(vm, vm->ovw_obj); vm->type_slot = vm->ovw_slot;
        show_named(vm, "OVERWRITE", 0); show_named(vm, "OVERWRITEOK", 0); show_named(vm, "OVERWRITECANCEL", 0);
    } else if (r == 27) {
        vm->ovw_shown = 0;
        show_named(vm, "OVERWRITE", 0); show_named(vm, "OVERWRITEOK", 0); show_named(vm, "OVERWRITECANCEL", 0);
    }
    menu_loop_start(vm);
}

static void restore_request(cb_vm *vm)          /* 0x420230's switch (0x4204F4 -> 0x4204E0) */
{
    s64 r = vm->req;
    if (r == 0 || r == 1) { menu_leave(vm, 1); return; }
    if (r >= 10 && r <= 15) {
        if (vm->load_err) vm->menu_keep = 1;
        else {
            cb_obj *o = find(vm->view, (u32)(u64)as_int(vm, vm->req2));
            if (o && o->text && o->text[0]) {
                u8 *blob = NULL; size_t n = 0;
                char label[64];
                int ok = vm->slot_rd && vm->slot_rd(vm->slot_ctx, (int)(r - 10), label, sizeof label, &blob, &n);
                cb_vm_stop keep_stop = vm->stop;
                ok = ok && restore_game(vm, blob, n);
                free(blob);
                if (ok) { vm->stop = keep_stop; return; }
                show_named(vm, "ERRORLOADINGGAME", 1); show_named(vm, "ERRORLOADINGGAMEOK", 1);
                vm->menu_keep = 1; vm->load_err = 1;
            } else {
                show_named(vm, "OUTLINE", 1); show_named(vm, "entry", 0);
            }
        }
    } else if (r == 25) {
        show_named(vm, "ERRORLOADINGGAME", 0); show_named(vm, "ERRORLOADINGGAMEOK", 0);
        vm->load_err = 0;
    }
    menu_loop_start(vm);
}

static void shell_pass(cb_vm *vm)               /* after a pass in which a menu's loop was told to stop */
{
    if (!vm->nmenu || !vm->menu_stop) return;
    vm->menu_stop = 0;
    int kind = vm->park[vm->nmenu - 1].kind;
    s64 r = vm->req;
    say(vm, "menu request %lld", (long long)r);
    if (kind == MENU_SAVE) { save_request(vm); return; }
    if (kind == MENU_RESTORE) { restore_request(vm); return; }
    if (kind == MENU_PAGE) {
        if (r == 0 || r == 1) menu_leave(vm, 1);
        else if (r == 5 && vm->req2.s) menu_enter(vm, MENU_PAGE, vm->req2.s);
        else menu_loop_start(vm);
        return;
    }
    switch (r) {                                /* the options menu (0x42083C) */
    case 0: quit_game(vm); break;
    case 1: menu_leave(vm, 1); break;
    case 2: menu_enter(vm, MENU_SAVE, "savegame.gsf"); break;
    case 3: menu_enter(vm, MENU_RESTORE, "restoregame.gsf"); break;
    case 4: new_game(vm); break;
    case 5: if (vm->req2.s) { menu_enter(vm, MENU_PAGE, vm->req2.s); break; } /* fall through */
    default: menu_loop_start(vm);
    }
}

/* the save menu's key handler (0x41F230, via the window's SaveGameInfo); 0 = not taken, the game's handler next */
static int type_key(cb_vm *vm, int vk)
{
    size_t len = vm->typing ? strlen(vm->typed) : 0;
    if (vk == 0x1B) {
        vm->req = vm->typing ? 21 : 1; vm->menu_stop = 1;
        typing_stop(vm);
        return 1;
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || vk == ' ') {
        if (!vm->typing) return 0;
        if ((s64)len + 1 <= (s64)(s32)vm->typing->f15c && len + 1 < sizeof vm->typed) {
            vm->typed[len] = (char)toupper(vk); vm->typed[len + 1] = 0;
        }
        return 1;
    }
    if (vk == 0x0D && vm->typing) {
        if (len) { vm->req = 20; vm->menu_stop = 1; }
        return 1;
    }
    if (vk == 8 && vm->typing) {
        if (len) vm->typed[len - 1] = 0;
        return 1;
    }
    if (vk == 0x23) { vm->req = 0; vm->menu_stop = 1; return 1; }
    return 0;
}

/* WM_KEYDOWN (0x410EE0) */
static void key(cb_vm *vm, int vk)
{
    if (vm->nmenu && vm->park[vm->nmenu - 1].kind == MENU_SAVE && type_key(vm, vk)) return;
    if (vk == 0x1B || vk == 0x23) {
        if (vm->nmenu) { vm->req = 1; vm->menu_stop = 1; }
        else if (!vm->player && vm->scene && !vm->scene->has_video) menu_enter(vm, MENU_OPTIONS, "options.gsf");
        return;
    }
    if (vk == 0x0D) return;
    /* 0x410F6F: Space while a full-screen video plays always stops it (0x423530) and raises nothing; with game
     * +0x5C clear it also sets +0x38, which cancels a transition's goto (see cb_vm_skip_video) */
    if (vk == 0x20 && vm->player) { cb_vm_skip_video(vm); return; }
    u32 h = vk == 0x20 ? H_KEY_SPACE : vk == 0x25 ? H_KEY_LEFT : vk == 0x26 ? H_KEY_UP : vk == 0x27 ? H_KEY_RIGHT
          : vk == 0x28 ? H_KEY_DOWN : (H_KEY + 2u * (u32)vk) & 0x7FFFFFFF;
    post(vm, h);
}

static void input(cb_vm *vm, const cb_vm_input *e)
{
    switch (e->kind) {
    case CB_IN_MOVE:
        vm->has_pointer = 1; vm->px = e->x; vm->py = e->y; vm->pointer_out = 0;
        say(vm, "pointer to (%d, %d)", e->x, e->y);
        break;
    case CB_IN_LEAVE: vm->pointer_out = 1; break;
    case CB_IN_DOWN: click_at(vm, e->x, e->y); break;
    case CB_IN_UP: drop_at(vm, e->x, e->y); break;
    case CB_IN_SCROLL: cb_vm_scroll_by(vm, e->x); break;
    case CB_IN_CLICK: click_at(vm, e->x, e->y); vm->up_pending = 1; vm->upx = e->x; vm->upy = e->y; break;
    case CB_IN_KEY: key(vm, e->x); break;
    default:
        say(vm, "input %s", event_name(e->name));
        click(vm, e->name != H_BACKGROUND ? e->name : 0);
    }
}

static int follow(cb_vm *vm, int r);

int cb_vm_send(cb_vm *vm, const cb_vm_input *e)
{
    vm->stop.kind = CB_STOP_NONE;
    jmp_buf jb;
    jmp_buf *prev = vm->jb;
    vm->jb = &jb;
    int r = setjmp(jb);
    if (r) {
        vm->jb = prev; vm->depth = 0;
        return vm->follow ? follow(vm, r) : r;
    }
    input(vm, e);
    vm->jb = prev;
    return CB_VM_OK;
}

static void run_for(cb_vm *vm, double ms, cb_vm_input *ev, int nev)
{
    double end = vm->t + ms;
    int k = 0;
    while (vm->t < end) {
        while (k < nev && ev[k].ms <= vm->t) input(vm, &ev[k++]);
        step(vm);
    }
}

static void step(cb_vm *vm)
{
    if (vm->player) video_scene_step(vm);
    else frame(vm, 0, 0);
    if (vm->up_pending) { vm->up_pending = 0; drop_at(vm, vm->upx, vm->upy); }
    shell_pass(vm);
}

static int guarded_load(cb_vm *vm, const char *name, int scroll)
{
    vm->stop.kind = CB_STOP_NONE;
    jmp_buf jb;
    jmp_buf *prev = vm->jb;
    vm->jb = &jb;
    int r = setjmp(jb);
    if (r) { vm->jb = prev; vm->depth = 0; return r; }
    load(vm, name, scroll);
    /* a transition whose video is missing ends at once */
    if (vm->has_dest && vm->scene->has_video && !vm->player) {
        vm->stop.kind = CB_STOP_VIDEO_END;
        vm->jb = prev;
        return CB_VM_STOP;
    }
    vm->jb = prev;
    return CB_VM_OK;
}

/* goto: the transition first (a .gvd or a video scene), then the scene; the end of a transition: its
 * destination.  Returns the result once nothing more is to follow. */
/* Our fix, not the original's (asked for by the developer, 10 December 2026).  Every drop into a 3D maze starts the
 * fall sound #33C7BE27 (5.4 s, the same bytes in all 18 scenes) and then plays a video whose last frame is the
 * grate flying open; the sound's clank starts 4.54 s in, but the last frame shows 4.27-4.33 s after the start
 * (2.2 s in dc900's short one), so in the original the clank comes late.  Bring the sound forward so its clank
 * meets that frame: it plays on from now, further in (its first 1.6 s are silence). */
#define FALL_SOUND 0x33C7BE27u
#define FALL_CLANK_MS 4540.0
static void maze_sync(cb_vm *vm)
{
    cb_overlay *v = vm->player;
    if (!v || !v->g.n) return;
    double grate = v->t0 + (double)(v->g.n - 1 - v->f0) * v->ms;
    for (int i = 0; i < vm->nsnds; i++) {
        cb_sound *s = vm->snds[i];
        if (s->hash != FALL_SOUND || !s->nsegs) continue;
        cb_seg *g = &s->segs[s->nsegs - 1];
        if (g->loop || g->has_cut) continue;
        double shift = g->t0 + FALL_CLANK_MS - grate;
        if (shift <= 0 || shift >= (double)(g->total * 1000) / g->rate) continue;
        if (!g->has_from) { g->has_from = 1; g->from = g->t0; }
        g->t0 -= shift;
        say(vm, "sound %s brought %.0f ms forward to meet the grate (our fix)", nm(FALL_SOUND), shift);
    }
}

static int maze_stop(cb_vm *vm, const char *name)
{
    vm->stop.kind = CB_STOP_MAZE;
    snprintf(vm->stop.scene, sizeof vm->stop.scene, "%s", name);
    vm->stop.scroll = vm->maze_drop;
    snprintf(vm->msg, sizeof vm->msg, "('maze', '%s', %d)", name, vm->maze_drop);
    return CB_VM_STOP;
}

static int follow(cb_vm *vm, int r);

/* --- the 3D mazes (maze_run 0x422900; the game itself is cb_maze.c) --- */

/* The mazes-won bits for each drop (0x422900's table) */
static const int maze_masks[19] = {
    0x3, 0x3, 0x1C, 0x1C, 0x1C, 0x60, 0x60, 0x180, 0x180, 0x600, 0x600, 0x1800, 0x1800, 0x6000, 0x6000,
    0x18000, 0x18000, 0x60000, 0x60000
};
/* Where each exit leads (0x442A08) */
static const struct { const char *scene; int scroll; } maze_exits[20] = {
    {"WV100.gsf", 224}, {"VK100.gsf", 2417}, {"WV100.gsf", 1000}, {"BB300.gsf", 416}, {"HP100.gsf", 1960},
    {"WV200.gsf", 224}, {"VV200.gsf", 2836}, {"WV330.gsf", 0}, {"HP100.gsf", 3728}, {"HP300.gsf", 2012},
    {"VK300.gsf", 329}, {"HP100.gsf", 2264}, {"VV300.gsf", 2399}, {"VV100.gsf", 1238}, {"VK100.gsf", 904},
    {"VV150.gsf", 0}, {"BB100.gsf", 1092}, {"HP500.gsf", 416}, {"DC900.gsf", 0}, {"VK700.gsf", 2536}
};

static int maze_mask(int drop) { return drop >= 0 && drop < 19 ? maze_masks[drop] : 0; }

int cb_vm_maze_won_before(const cb_vm *vm)
{
    return (vm->mazes & maze_mask(vm->maze_drop)) != 0;
}

int cb_vm_goto_maze(cb_vm *vm, const char *name, int drop)
{
    if (vm->scene) {
        snprintf(vm->maze_from, sizeof vm->maze_from, "%s", vm->scene->name);
        vm->maze_from_scroll = vm->scene->scroll;
    }
    vm->maze_drop = drop;
    vm->has_dest = 0;
    return maze_stop(vm, name);
}

int cb_vm_maze_end(cb_vm *vm, int exitno, int won, int tokens)
{
    int mask = maze_mask(vm->maze_drop);
    if (won) {
        vm->mazes |= mask;
        if (tokens) {
            s64 n = S32(as_int(vm, var_read(vm, TOKENS_VAR)));
            var_write_i(vm, VI(TOKENS_VAR), n + tokens);
        }
    } else vm->mazes &= ~mask;
    say(vm, "maze %s drop %d: %s, exit %d, %d tokens", vm->stop.scene, vm->maze_drop, won ? "won" : "not won",
        exitno, tokens);
    const char *to = vm->maze_from;
    int scroll = vm->maze_from_scroll;
    if (exitno >= 0 && exitno < 20) { to = maze_exits[exitno].scene; scroll = maze_exits[exitno].scroll; }
    char d[64];
    snprintf(d, sizeof d, "%s", to);
    vm->has_dest = 0;
    int r = guarded_load(vm, d, scroll);
    return vm->follow ? follow(vm, r) : r;
}

/* the rest of the handlers a goto left (keep_rest), in the destination scene, innermost first */
static int run_cont(cb_vm *vm)
{
    int n = vm->ncont;
    struct { cb_script s; u32 pc; } c[16];
    for (int i = 0; i < n; i++) { c[i].s = vm->cont[i].s; c[i].pc = vm->cont[i].pc; }
    vm->ncont = 0;
    vm->stop.kind = CB_STOP_NONE;
    jmp_buf jb;
    jmp_buf *prev = vm->jb;
    vm->jb = &jb;
    int r = setjmp(jb);
    if (r) { vm->jb = prev; vm->depth = 0; return r; }
    for (int i = 0; i < n; i++) {
        say(vm, "after the goto: the handler goes on at 0x%X", c[i].pc);
        run(vm, &c[i].s, c[i].pc, NULL);
    }
    vm->jb = prev;
    return CB_VM_OK;
}

static int follow_once(cb_vm *vm, int r);

static int follow(cb_vm *vm, int r)
{
    for (int guard = 0; guard < 16; guard++) {
        r = follow_once(vm, r);
        if (r != CB_VM_OK || !vm->ncont || vm->has_dest) return r;     /* not while a transition plays */
        r = run_cont(vm);
    }
    return r;
}

static int follow_once(cb_vm *vm, int r)
{
    for (int guard = 0; r == CB_VM_STOP && guard < 16; guard++) {
        if (vm->stop.kind == CB_STOP_GOTO) {
            cb_vm_stop s = vm->stop;
            if (has_ext(s.scene, ".maz") && vm->scene) {    /* 0x411E7B: the goto's scroll is the drop */
                snprintf(vm->maze_from, sizeof vm->maze_from, "%s", vm->scene->name);
                vm->maze_from_scroll = vm->scene->scroll;
                vm->maze_drop = s.scroll;
            }
            if (s.video[0]) {
                vm->has_dest = 1;
                snprintf(vm->dest, sizeof vm->dest, "%s", s.scene);
                vm->dest_scroll = s.scroll;
                vm->dest_cancelled = 0;
                snprintf(vm->dest_from, sizeof vm->dest_from, "%s", vm->scene ? vm->scene->name : "");
                vm->dest_from_scroll = vm->scene ? vm->scene->scroll : 0;
                r = guarded_load(vm, s.video, 0);
                if (has_ext(s.scene, ".maz")) maze_sync(vm);
            } else if (has_ext(s.scene, ".maz")) {
                return maze_stop(vm, s.scene);
            } else {
                vm->has_dest = 0;
                r = guarded_load(vm, s.scene, s.scroll);
            }
        } else if (vm->stop.kind == CB_STOP_VIDEO_END && vm->has_dest) {
            char d[64];
            snprintf(d, sizeof d, "%s", vm->dest);
            vm->has_dest = 0;
            vm->f5c = VI(1);                        /* 0x411E29: every transition sets +0x5C again */
            if (has_ext(d, ".maz")) return maze_stop(vm, d);   /* the host runs the maze (cb_maze.c) */
            if (vm->dest_cancelled && vm->dest_from[0]) {
                /* 0x411E52: Space during the transition: no destination; the goto's own scene again, at its
                 * scroll when the goto began (KB Q158241's "Esc restarts the dance": it was Space, the developer 13 Dec 2026) */
                vm->dest_cancelled = 0;
                say(vm, "back to %s scroll %d (transition skipped)", vm->dest_from, vm->dest_from_scroll);
                snprintf(d, sizeof d, "%s", vm->dest_from);
                r = guarded_load(vm, d, vm->dest_from_scroll);
                continue;
            }
            r = guarded_load(vm, d, vm->dest_scroll);
        } else {
            break;
        }
    }
    return r;
}

void cb_vm_set_follow(cb_vm *vm, int on) { vm->follow = on; }

void cb_vm_set_var(cb_vm *vm, u32 var, long long v) { var_write_i(vm, VI(var), v); }   /* tests: before the start */
void cb_vm_set_seed(cb_vm *vm, u32 seed) { vm->rand_s = seed; }

int cb_vm_start(cb_vm *vm, const char *name, int scroll)
{
    vm->has_dest = 0;
    vm->ncont = 0;
    int r = guarded_load(vm, name, scroll);
    return vm->follow ? follow(vm, r) : r;
}

int cb_vm_step(cb_vm *vm)
{
    vm->stop.kind = CB_STOP_NONE;
    jmp_buf jb;
    jmp_buf *prev = vm->jb;
    vm->jb = &jb;
    int r = setjmp(jb);
    if (r) {
        vm->jb = prev; vm->depth = 0;
        return vm->follow ? follow(vm, r) : r;
    }
    step(vm);
    vm->jb = prev;
    return CB_VM_OK;
}

const cb_vm_stop *cb_vm_stop_info(const cb_vm *vm) { return &vm->stop; }

void cb_vm_set_slots(cb_vm *vm, cb_vm_slot_read_fn rd, cb_vm_slot_write_fn wr, void *ctx)
{
    vm->slot_rd = rd; vm->slot_wr = wr; vm->slot_ctx = ctx;
}

int cb_vm_menus(const cb_vm *vm) { return vm->nmenu; }

u8 *cb_vm_save_blob(cb_vm *vm, size_t *n) { return save_blob(vm, n); }

int cb_vm_skip_video(cb_vm *vm)
{
    cb_overlay *p = vm->player;
    if (!p) return 0;
    p->f0 = p->g.n; p->t0 = vm->t; p->is_paused = 0;
    p->cur = (s64)p->g.n - 1;              /* the rest of its object blocks are not delivered */
    if (vm->has_dest && vm->hold_until <= 0 && !truthy(vm->f5c)) {  /* +0x5C clear (op 1E sub 3: dc850, wrstart):
                                                * 0x411E52, a skipped transition cancels the goto's scene */
        vm->dest_cancelled = 1;
        say(vm, "transition skipped: the goto's scene is dropped");
    }
    p->skipped = 1;                         /* not held; Space during the hold ends it */
    say(vm, "video skipped");
    return 1;
}

void cb_vm_view_info(const cb_vm *vm, cb_vm_view *v)
{
    memset(v, 0, sizeof *v);
    cb_scene *sc = vm->scene;
    if (!sc) return;
    v->pic = sc->pic; v->objs = sc->objs.v; v->nobjs = sc->objs.n;
    v->scroll = sc->scroll; v->range = sc->range; v->wrap = sc->wrap;
    v->name = sc->name;
    v->palette = sc->pic ? sc->pic->palette : NULL;
    v->fade = vm->fade_kind; v->shake = vm->fade_off;
    if (vm->player) {
        v->video = &vm->player->g;
        v->video_frame = vm->player->cur > 0 ? vm->player->cur : 0;
    }
    v->t = vm->t;
    cb_scene *p = vm->purse;
    if (p && vm->sliding) {
        int hp = (int)p->pic->h, h = (int)sc->pic->h;
        v->sliding = 1;
        /* 0x404F80 keeps each offset within 1 - h .. h - 1 */
        v->dy = -vm->slide < 1 - h ? 1 - h : -vm->slide;
        v->purse_dy = hp - vm->slide > hp - 1 ? hp - 1 : hp - vm->slide;
        v->purse_pic = p->pic; v->purse_objs = p->objs.v; v->npurse = p->objs.n;
        v->held = vm->held;
    } else if (p && vm->view == p) {
        v->purse_open = 1;
        v->pic = p->pic; v->objs = p->objs.v; v->nobjs = p->objs.n;
        v->scroll = p->scroll; v->range = p->range; v->wrap = p->wrap;
        v->held = vm->held;
    }
}

int cb_vm_take_warp(cb_vm *vm, int *x, int *y)
{
    if (!vm->warp) return 0;
    vm->warp = 0;
    *x = vm->warp_x; *y = vm->warp_y;
    return 1;
}

void cb_vm_pointer(cb_vm *vm, int x, int y)
{
    vm->has_pointer = 1; vm->px = x; vm->py = y; vm->pointer_out = 0;
}

int cb_vm_overlay(const cb_vm *vm, const cb_obj *o, cb_gvd **g, s64 *frame)
{
    (void)vm;
    if (o->type != CB_T_OVERLAY || !o->ov || !o->playing || (o->flags & 2)) return 0;
    *g = &o->ov->g;
    *frame = o->ov->cur > 0 ? o->ov->cur : 0;
    return 1;
}

int cb_vm_screen_x(cb_vm *vm, const cb_obj *o) { return screen_x(vm, o); }

void cb_vm_scroll_by(cb_vm *vm, int dx)
{
    if (vm->scene) scroll_by(vm->scene, dx);
}

int cb_vm_run_for(cb_vm *vm, double ms, const cb_vm_input *in, int nin)
{
    /* a stable sort by time: sort copies tagged with their order */
    cb_vm_input *ev = malloc((nin ? nin : 1) * sizeof *ev);
    if (!ev) abort();
    memcpy(ev, in, nin * sizeof *ev);
    for (int i = 1; i < nin; i++) {
        cb_vm_input t = ev[i];
        int j = i - 1;
        while (j >= 0 && ev[j].ms > t.ms) { ev[j + 1] = ev[j]; j--; }
        ev[j + 1] = t;
    }
    jmp_buf jb;
    jmp_buf *prev = vm->jb;
    vm->jb = &jb;
    int r = setjmp(jb);
    if (r) { vm->jb = prev; vm->depth = 0; free(ev); return r; }
    vm->stop.kind = CB_STOP_NONE;
    run_for(vm, ms, ev, nin);
    vm->jb = prev;
    free(ev);
    return CB_VM_OK;
}

void cb_vm_hidden(cb_vm *vm, char *out, size_t outsz)
{
    size_t k = 0;
    out[0] = 0;
    if (!vm->scene) return;
    for (int i = 0; i < vm->scene->objs.n; i++) {
        cb_obj *o = vm->scene->objs.v[i];
        if (!(o->flags & 2)) continue;
        int w = snprintf(out + k, outsz - k, "%s%s", k ? " " : "", nm(o->name));
        if (w < 0 || (size_t)w >= outsz - k) break;
        k += (size_t)w;
    }
}

void cb_fade_palette(int kind, const u8 in[768], u8 out[768])
{
    memcpy(out, in, 768);
    if (!kind) return;
    for (int k = 1; k < 254; k++) {
        const u8 *c = in + 3 * k;
        u8 *o = out + 3 * k;
        int sum = c[0] + c[1] + c[2];
        if (kind == 4) {
            int f = sum / 2 + 100;
            for (int j = 0; j < 3; j++) { int v = c[j] * f / 100; o[j] = (u8)(v > 255 ? 255 : v); }
        } else {
            o[0] = (u8)(sum / 3);
            o[1] = o[2] = kind == 2 ? 0x21 : 0;
        }
    }
}

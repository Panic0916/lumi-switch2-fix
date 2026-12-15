/* C port of lumi_switch2_patch.py. Every step mirrors the Python version so that, given the
 * same inputs and LZ4 v1.9.4 (HC level 12), the output files are byte-identical. */
#include "patcher.h"
#include "sha256.h"
#include "lz4.h"
#include "lz4hc.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const LumiCave BD_CAVES[] = {
    {0x18c1580, 0x18c164c}, {0x18c1670, 0x18c1718}, {0x18c1740, 0x18c17e4}, {0x18c1800, 0x18c1884}, {0x18c18a0, 0x18c1920},
    {0x18c1940, 0x18c19e4}, {0x18c1a10, 0x18c1ab0}, {0x18c1ac0, 0x18c1b84}, {0x18c1bb0, 0x18c1c60}, {0x2ceb850, 0x2ceb9f0},
};
static const LumiCave SP_CAVES[] = {
    {0x1d104e0, 0x1d105ac}, {0x1d105d0, 0x1d10678}, {0x1d106a0, 0x1d10744}, {0x1d10760, 0x1d107e4}, {0x1d10800, 0x1d10880},
    {0x1d108a0, 0x1d10944}, {0x1d10970, 0x1d10a10}, {0x1d10a20, 0x1d10ae4}, {0x1d10b10, 0x1d10bc0}, {0x2386d60, 0x2386f00},
};

const LumiGame LUMI_GAMES[] = {
    {"Brilliant Diamond 1.3.0", "94CEAE325C205C4B9D6F7235552F28FD", "0100000011D90000",
     "9c6b1d847d8fb3a1946b80539de7f0326108568194400044606f4affb5f0a677",
     "67a38fcf89cd13e040a021eb3d157072f38ebf6680a907874c35c7b231b5d4e2",
     "9c8a9786e09bef72797cd374296aa633ed2bd6134519bf6a633e2c932d6e4e8a",
     "f4fe05e206348f8e13c80f0d23539dd1d6952da8036d32a0fcabf4daa78f4f50",
     "67df39e4a633913cf65ec615694a590f53ab5419f7d080ac0288494d6b4c079e",
     "dd0bacaa83574c59642908b6dafacd048e51f48791946bf64cd76399da524054", 1,
     "a025f9ca67897167dc8b5a6915611a56f3c0cc1bbc3d3a2fe38fdd66fcb97d04",
     0x5062000, 0x6a6000, 0x4c530c8, 0x4b70630, BD_CAVES, (int)(sizeof BD_CAVES / sizeof BD_CAVES[0])},
    {"Shining Pearl 1.3.0", "38F59CBDA2EB9C44B72F94C4D25935A2", "010018E011D92000",
     "db3b38289975377eae2df2afae24d2e1802d2cbc5af6ec029ed72d1f1cd87c03",
     "67a38fcf89cd13e040a021eb3d157072f38ebf6680a907874c35c7b231b5d4e2",
     "9c1e50b7a85821efb7dfba186ee768ffbb49720f14ba244345dac3981663e4b4",
     "51caad670a838136dd6f221d95364e9e0110374fdd47e1c5bbfbf08f932d14d2",
     "7e90e7c1a855f764bf65b04371f2e06e3a2378cd4467b7ba31cf2d1e291faeb9",
     "3dc576a5e4fbd9de94ba11f26d674c4c868e25b06360410a6d7479f5b8920efb", 1,
     "052802984896fc5ca2ef351f2145dc42acd7f67f3c0c142477b796a6dd65dc9b",
     0x5062000, 0x6a6000, 0x4c530c8, 0x4b70630, SP_CAVES, (int)(sizeof SP_CAVES / sizeof SP_CAVES[0])},
};
const int LUMI_NGAMES = (int)(sizeof LUMI_GAMES / sizeof LUMI_GAMES[0]);

const LumiGame *lumi_find_game(const char *build_id) {
    for (int i = 0; i < LUMI_NGAMES; i++)
        if (!strcmp(LUMI_GAMES[i].build_id, build_id)) return &LUMI_GAMES[i];
    return NULL;
}

/* Progress hook added to the vendored lz4hc.c (it does not change the output). */
extern void (*LZ4HC_progress_cb)(size_t pos);

static lumi_progress_fn g_progress;
static size_t g_prog_base, g_prog_total;

static void lz4_progress(size_t pos) {
    if (g_progress) g_progress(g_prog_base + pos, g_prog_total);
}

void buf_free(Buf *b) {
    if (b) { free(b->data); b->data = NULL; b->size = 0; }
}

/* ------------------------------------------------------------------------------------------ */
/* Error handling: fail() jumps back to lumi_patch, which frees everything.                    */
/* ------------------------------------------------------------------------------------------ */
static jmp_buf g_jmp;
static char *g_err;
static size_t g_errlen;

static void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, g_errlen, fmt, ap);
    va_end(ap);
    longjmp(g_jmp, 1);
}

static void *xmalloc(size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) fail("out of memory (needed %lu bytes)", (unsigned long)n);
    return p;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* ------------------------------------------------------------------------------------------ */
/* NSO                                                                                         */
/* ------------------------------------------------------------------------------------------ */
typedef struct {
    uint32_t mo;
    uint8_t *d;
    size_t len, cap;
} Seg;

typedef struct {
    const char *name;
    const uint8_t *raw;
    size_t rawsize;
    Seg s[3];
    uint32_t bss;
} Nso;

static void nso_free(Nso *n) {
    for (int k = 0; k < 3; k++) { free(n->s[k].d); n->s[k].d = NULL; }
}

static void nso_load(Nso *n, const Buf *b, const char *name) {
    memset(n, 0, sizeof *n);
    n->name = name;
    n->raw = b->data;
    n->rawsize = b->size;
    if (b->size < 0x100 || memcmp(b->data, "NSO0", 4)) fail("%s is not an NSO file", name);
    uint32_t flags = rd32(b->data + 0xC);
    for (int k = 0; k < 3; k++) {
        uint32_t fo = rd32(b->data + 0x10 + 0x10 * k), mo = rd32(b->data + 0x14 + 0x10 * k);
        uint32_t sz = rd32(b->data + 0x18 + 0x10 * k), csz = rd32(b->data + 0x60 + 4 * k);
        if ((uint64_t)fo + csz > b->size) fail("%s: segment %d is truncated", name, k);
        n->s[k].mo = mo;
        n->s[k].len = sz;
        n->s[k].cap = sz;
    }
    /* Leave room for the code and tables the patch appends (text up to rodata, rodata up to data). */
    for (int k = 0; k < 2; k++)
        if (n->s[k + 1].mo > n->s[k].mo && n->s[k + 1].mo - n->s[k].mo > n->s[k].cap)
            n->s[k].cap = n->s[k + 1].mo - n->s[k].mo;
    for (int k = 0; k < 3; k++) {
        uint32_t fo = rd32(b->data + 0x10 + 0x10 * k), csz = rd32(b->data + 0x60 + 4 * k);
        Seg *s = &n->s[k];
        s->d = xmalloc(s->cap);
        if (flags & (1u << k)) {
            int r = LZ4_decompress_safe((const char *)b->data + fo, (char *)s->d, (int)csz, (int)s->len);
            if (r < 0 || (size_t)r != s->len) fail("%s: segment %d failed to decompress (damaged file?)", name, k);
        } else {
            if (csz < s->len) fail("%s: segment %d is truncated", name, k);
            memcpy(s->d, b->data + fo, s->len);
        }
        if ((flags >> (3 + k)) & 1) {
            uint8_t h[32];
            sha256(s->d, s->len, h);
            if (memcmp(h, b->data + 0xA0 + 0x20 * k, 32)) fail("%s: segment %d hash mismatch (damaged file?)", name, k);
        }
    }
    n->bss = rd32(b->data + 0x3C);
    if (n->s[0].mo != 0) fail("%s: unexpected segment layout", name);
}

static uint64_t nso_mem_end(const Nso *n) {
    return ((uint64_t)n->s[2].mo + n->s[2].len + n->bss + 0xFFF) & ~(uint64_t)0xFFF;
}

/* Reads from the loaded memory image (segments laid out at their offsets, zeros elsewhere). */
static void img_read(const Nso *n, uint64_t addr, void *out, size_t len) {
    if (addr + len > nso_mem_end(n)) fail("%s: read outside the module", n->name);
    memset(out, 0, len);
    for (int k = 0; k < 3; k++) {
        const Seg *s = &n->s[k];
        uint64_t a0 = addr > s->mo ? addr : s->mo;
        uint64_t a1 = addr + len < s->mo + s->len ? addr + len : s->mo + s->len;
        if (a0 < a1) memcpy((uint8_t *)out + (a0 - addr), s->d + (a0 - s->mo), a1 - a0);
    }
}

static uint32_t nso_u32(const Nso *n, int64_t addr) {
    for (int k = 0; k < 3; k++) {
        const Seg *s = &n->s[k];
        if (addr >= s->mo && (uint64_t)addr + 4 <= s->mo + s->len) return rd32(s->d + (addr - s->mo));
    }
    fail("%s: address 0x%llx is not in the file", n->name, (long long)addr);
    return 0;
}

static void nso_put(Nso *n, int64_t addr, uint32_t w) {
    for (int k = 0; k < 3; k++) {
        Seg *s = &n->s[k];
        if (addr >= s->mo && (uint64_t)addr + 4 <= s->mo + s->len) { wr32(s->d + (addr - s->mo), w); return; }
    }
    fail("%s: address 0x%llx is not in the file", n->name, (long long)addr);
}

typedef struct {
    int64_t off, dynamic, module_object;
} Mod0;

static Mod0 nso_mod0(const Nso *n) {
    Mod0 m;
    uint8_t h[28];
    if (n->s[0].len < 8) fail("%s: MOD0 header not found", n->name);
    m.off = rd32(n->s[0].d + 4);
    img_read(n, m.off, h, 28);
    if (memcmp(h, "MOD0", 4)) fail("%s: MOD0 header not found", n->name);
    m.dynamic = m.off + (int32_t)rd32(h + 4);
    m.module_object = m.off + (int32_t)rd32(h + 24);
    return m;
}

static size_t nso_compressed_bytes(const Nso *n) {
    uint32_t flags = rd32(n->raw + 0xC);
    size_t t = 0;
    for (int k = 0; k < 3; k++)
        if (flags & (1u << k)) t += n->s[k].len;
    return t;
}

static void nso_build(const Nso *n, Buf *out) {
    uint32_t flags = rd32(n->raw + 0xC), first = rd32(n->raw + 0x10);
    if (first < 0x100 || first > n->rawsize) fail("%s: bad header", n->name);
    uint8_t *comp[3] = {0};
    int clen[3];
    size_t total = first;
    for (int k = 0; k < 3; k++) {
        const Seg *s = &n->s[k];
        if (flags & (1u << k)) {
            int bound = LZ4_compressBound((int)s->len);
            comp[k] = malloc(bound);
            if (!comp[k]) { for (int j = 0; j < k; j++) free(comp[j]); fail("out of memory while compressing"); }
            LZ4HC_progress_cb = lz4_progress;
            clen[k] = LZ4_compress_HC((const char *)s->d, (char *)comp[k], (int)s->len, bound, 12);
            LZ4HC_progress_cb = NULL;
            if (clen[k] <= 0) { for (int j = 0; j <= k; j++) free(comp[j]); fail("%s: compression failed", n->name); }
            g_prog_base += s->len;
            lz4_progress(0);
        } else {
            clen[k] = (int)s->len;
        }
        total += clen[k];
    }
    uint8_t *o = malloc(total);
    if (!o) { for (int j = 0; j < 3; j++) free(comp[j]); fail("out of memory while compressing"); }
    memcpy(o, n->raw, first); /* header + anything between it and the first segment */
    size_t pos = first;
    for (int k = 0; k < 3; k++) {
        const Seg *s = &n->s[k];
        wr32(o + 0x10 + 0x10 * k, (uint32_t)pos);
        wr32(o + 0x18 + 0x10 * k, (uint32_t)s->len);
        wr32(o + 0x60 + 4 * k, (uint32_t)clen[k]);
        sha256(s->d, s->len, o + 0xA0 + 0x20 * k);
        memcpy(o + pos, comp[k] ? comp[k] : s->d, clen[k]);
        pos += clen[k];
        free(comp[k]);
    }
    out->data = o;
    out->size = total;
}

/* ------------------------------------------------------------------------------------------ */
/* Tiny AArch64 assembler (only what the stubs and walkers need)                               */
/* ------------------------------------------------------------------------------------------ */
#define RET 0xD65F03C0u
#define BRK 0xD4200000u
enum { EQ = 0, NE = 1, LO = 3 };

static uint32_t movz(int d, uint64_t imm, int sh) { return 0xD2800000u | ((sh / 16) << 21) | ((imm & 0xFFFF) << 5) | d; }
static uint32_t movk(int d, uint64_t imm, int sh) { return 0xF2800000u | ((sh / 16) << 21) | ((imm & 0xFFFF) << 5) | d; }
static uint32_t rel26(int64_t pc, int64_t t) {
    int64_t o = (t - pc) >> 2;
    if (o < -(1 << 25) || o >= (1 << 25)) fail("branch out of range");
    return (uint32_t)(o & 0x3FFFFFF);
}
static uint32_t b_(int64_t pc, int64_t t) { return 0x14000000u | rel26(pc, t); }
static uint32_t bl_(int64_t pc, int64_t t) { return 0x94000000u | rel26(pc, t); }
static uint32_t br_(int n) { return 0xD61F0000u | (n << 5); }
static uint32_t sub_sp(int i) { return 0xD10003FFu | (i << 10); }
static uint32_t add_sp(int i) { return 0x910003FFu | (i << 10); }
static uint32_t stp(int t1, int t2, int off) { return 0xA9000000u | (((off / 8) & 0x7F) << 15) | (t2 << 10) | (31 << 5) | t1; }
static uint32_t ldp(int t1, int t2, int off) { return 0xA9400000u | (((off / 8) & 0x7F) << 15) | (t2 << 10) | (31 << 5) | t1; }
static uint32_t ldrx(int t, int n, int off) { return 0xF9400000u | ((off / 8) << 10) | (n << 5) | t; }
static uint32_t movr(int d, int m) { return 0xAA0003E0u | (m << 16) | d; }
static uint32_t addr_(int d, int n, int m) { return 0x8B000000u | (m << 16) | (n << 5) | d; }
static uint32_t subr(int d, int n, int m) { return 0xCB000000u | (m << 16) | (n << 5) | d; }
static uint32_t add_i(int d, int n, uint32_t imm) { return 0x91000000u | (imm << 10) | (n << 5) | d; }
static uint32_t subs_i(int d, int n, uint32_t imm) { return 0xF1000000u | (imm << 10) | (n << 5) | d; }
static uint32_t cmpx(int n, int m) { return 0xEB00001Fu | (m << 16) | (n << 5); }
static uint32_t bcond(int64_t pc, int64_t t, int c) { return 0x54000000u | ((uint32_t)(((t - pc) >> 2) & 0x7FFFF) << 5) | c; }
static uint32_t adrp(int64_t pc, int d, int64_t target) {
    int64_t imm = (target >> 12) - (pc >> 12);
    return 0x90000000u | ((uint32_t)(imm & 3) << 29) | ((uint32_t)((imm >> 2) & 0x7FFFF) << 5) | d;
}
static uint32_t lsl2(int d, int n) { return 0xD37EF400u | (n << 5) | d; }
static uint32_t mrs_nzcv(int t) { return 0xD53B4200u | t; }
static uint32_t msr_nzcv(int t) { return 0xD51B4200u | t; }
static uint32_t ldrw_reg_lsl2(int t, int n, int m) { return 0xB8607800u | (m << 16) | (n << 5) | t; }
static uint32_t ldrx_reg(int t, int n, int m) { return 0xF8606800u | (m << 16) | (n << 5) | t; }
static uint32_t strx_reg(int t, int n, int m) { return 0xF8206800u | (m << 16) | (n << 5) | t; }
static uint32_t ldpw(int t1, int t2, int n, int off) { return 0x29400000u | (((off / 4) & 0x7F) << 15) | (t2 << 10) | (n << 5) | t1; }
static uint32_t ldpw_post(int t1, int t2, int n, int off) { return 0x28C00000u | (((off / 4) & 0x7F) << 15) | (t2 << 10) | (n << 5) | t1; }

static uint32_t ldur_w_m4(int t, int n) { return 0xB85FC000u | (n << 5) | t; }   /* ldur wT, [xN, #-4] */
static uint32_t sbfiz_x_2_26(int d, int n) { return 0x937E6400u | (n << 5) | d; } /* sbfiz xD, xN, #2, #26 */
static uint32_t lsr2(int d, int n) { return 0xD342FC00u | (n << 5) | d; }        /* lsr xD, xN, #2 */
static uint32_t adr_(int64_t pc, int d, int64_t target) {
    int64_t imm = target - pc;
    if (imm < -(1 << 20) || imm >= (1 << 20)) fail("adr out of range");
    return 0x10000000u | ((uint32_t)(imm & 3) << 29) | ((uint32_t)((imm >> 2) & 0x7FFFF) << 5) | d;
}

typedef struct {
    uint32_t code[128];
    int n;
    int64_t base;
    int64_t loop, found, fail_, done, fix; /* labels, kept between the two passes */
} Asm;

#define HERE(a) ((a)->base + 4 * (int64_t)(a)->n)
static void emit(Asm *a, uint32_t w) {
    if (a->n >= (int)(sizeof a->code / sizeof a->code[0])) fail("internal: walker too long");
    a->code[a->n++] = w;
}
static void mov64(Asm *a, int d, uint64_t val) {
    emit(a, movz(d, val & 0xFFFF, 0));
    for (int sh = 16; sh < 64; sh += 16)
        if ((val >> sh) & 0xFFFF) emit(a, movk(d, (val >> sh) & 0xFFFF, sh));
}
static void save_regs(Asm *a) {
    emit(a, sub_sp(0x40));
    emit(a, stp(9, 10, 0x00)); emit(a, stp(11, 12, 0x10)); emit(a, stp(13, 14, 0x20));
    emit(a, mrs_nzcv(9)); emit(a, stp(15, 9, 0x30));
}
static void restore_and_jump(Asm *a) {
    emit(a, ldp(15, 9, 0x30)); emit(a, msr_nzcv(9));
    emit(a, ldp(9, 10, 0x00)); emit(a, ldp(11, 12, 0x10)); emit(a, ldp(13, 14, 0x20));
    emit(a, add_sp(0x40)); emit(a, br_(17));
}
/* x9 = list head (own ModuleObject). Leaves the matching module's base in x11. */
static void walk(Asm *a, uint64_t key) {
    emit(a, movr(10, 9));
    mov64(a, 12, key);
    emit(a, movz(15, 64, 0));
    a->loop = HERE(a);
    emit(a, ldrx(11, 10, 0x20)); emit(a, ldrx(13, 10, 0x28)); emit(a, subr(13, 13, 11));
    emit(a, cmpx(13, 12)); emit(a, bcond(HERE(a), a->found, EQ));
    emit(a, ldrx(10, 10, 0)); emit(a, cmpx(10, 9)); emit(a, bcond(HERE(a), a->fail_, EQ));
    emit(a, subs_i(15, 15, 1)); emit(a, bcond(HERE(a), a->loop, NE));
    a->fail_ = HERE(a); emit(a, BRK);
    a->found = HERE(a);
}

/* Lives in main. x16 = (mod offset >> 2). Finds the mod, fixes its pointers once, jumps. */
static void walker_main(Asm *a, int64_t base, int64_t mainobj, uint64_t key_mod, uint64_t fixtbl, uint64_t nfix) {
    memset(a, 0, sizeof *a);
    a->base = base;
    for (int pass = 0; pass < 2; pass++) {
        a->n = 0;
        save_regs(a);
        emit(a, lsl2(16, 16));
        emit(a, adrp(HERE(a), 9, mainobj)); emit(a, add_i(9, 9, mainobj & 0xFFF));
        walk(a, key_mod);
        emit(a, adrp(HERE(a), 9, 0)); /* x9 = main base */
        mov64(a, 10, fixtbl);
        emit(a, addr_(10, 11, 10));
        emit(a, ldpw(12, 13, 10, 0));
        emit(a, ldrx_reg(14, 11, 12)); emit(a, addr_(15, 9, 13));
        emit(a, cmpx(14, 15)); emit(a, bcond(HERE(a), a->done, EQ));
        mov64(a, 17, nfix * 8);
        emit(a, addr_(17, 10, 17));
        a->fix = HERE(a);
        emit(a, ldpw_post(12, 13, 10, 8)); emit(a, addr_(14, 9, 13)); emit(a, strx_reg(14, 11, 12));
        emit(a, cmpx(10, 17)); emit(a, bcond(HERE(a), a->fix, LO));
        a->done = HERE(a);
        emit(a, addr_(17, 11, 16));
        restore_and_jump(a);
    }
}

/* Lives in the mod. x16 = index into a u32 table of main offsets. */
static void walker_mod(Asm *a, int64_t base, int64_t selfobj, uint64_t key_main, int64_t table) {
    memset(a, 0, sizeof *a);
    a->base = base;
    for (int pass = 0; pass < 2; pass++) {
        a->n = 0;
        save_regs(a);
        emit(a, adrp(HERE(a), 9, table)); emit(a, add_i(9, 9, table & 0xFFF)); emit(a, ldrw_reg_lsl2(16, 9, 16));
        emit(a, adrp(HERE(a), 9, selfobj)); emit(a, add_i(9, 9, selfobj & 0xFFF));
        walk(a, key_main);
        emit(a, addr_(17, 11, 16));
        restore_and_jump(a);
    }
}

static int64_t branch_target(int64_t pc, uint32_t w) {
    int64_t imm = w & 0x3FFFFFF;
    if (imm & 0x2000000) imm -= 1 << 26;
    return pc + imm * 4;
}
static int is_branch(uint32_t w) { return (w >> 26) == 0x05 || (w >> 26) == 0x25; }

/* ------------------------------------------------------------------------------------------ */
/* Patching                                                                                    */
/* ------------------------------------------------------------------------------------------ */
typedef struct {
    int64_t addr;
    uint32_t word;
    uint32_t order;
} Word;

typedef struct {
    Word *w;
    size_t n, cap;
} Words;

static void words_add(Words *ws, int64_t addr, uint32_t word) {
    if (ws->n == ws->cap) {
        size_t nc = ws->cap ? ws->cap * 2 : 256;
        Word *p = realloc(ws->w, nc * sizeof *p);
        if (!p) fail("out of memory");
        ws->w = p;
        ws->cap = nc;
    }
    ws->w[ws->n].addr = addr;
    ws->w[ws->n].word = word;
    ws->w[ws->n].order = (uint32_t)ws->n;
    ws->n++;
}
static int cmp_word(const void *x, const void *y) {
    const Word *a = x, *b = y;
    if (a->addr != b->addr) return a->addr < b->addr ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}
/* Sorts by address; for repeated addresses the last write wins (like a Python dict). */
static void words_finish(Words *ws) {
    qsort(ws->w, ws->n, sizeof *ws->w, cmp_word);
    size_t o = 0;
    for (size_t i = 0; i < ws->n; i++) {
        if (o && ws->w[o - 1].addr == ws->w[i].addr) ws->w[o - 1] = ws->w[i];
        else ws->w[o++] = ws->w[i];
    }
    ws->n = o;
}
static Word *words_find(const Words *ws, int64_t addr) {
    size_t lo = 0, hi = ws->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (ws->w[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return lo < ws->n && ws->w[lo].addr == addr ? &ws->w[lo] : NULL;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

static void parse_ips(const Buf *b, Words *ws) {
    const uint8_t *r = b->data;
    size_t n = b->size, p = 5;
    if (n < 5 || memcmp(r, "IPS32", 5)) fail("patch is not an IPS32 file");
    for (;;) {
        if (p + 4 > n) fail("patch file is truncated");
        if (!memcmp(r + p, "EEOF", 4)) break;
        if (p + 6 > n) fail("patch file is truncated");
        int64_t off = be32(r + p);
        uint32_t ln = be16(r + p + 4);
        p += 6;
        uint8_t *v;
        size_t vl;
        if (ln == 0) {
            if (p + 3 > n) fail("patch file is truncated");
            vl = be16(r + p);
            v = xmalloc(vl);
            memset(v, r[p + 2], vl);
            p += 3;
        } else {
            if (p + ln > n) fail("patch file is truncated");
            vl = ln;
            v = xmalloc(vl);
            memcpy(v, r + p, vl);
            p += ln;
        }
        if (vl % 4 || ((off - 0x100) & 3)) { free(v); fail("unexpected IPS record layout"); }
        for (size_t k = 0; k < vl; k += 4) words_add(ws, off - 0x100 + (int64_t)k, rd32(v + k));
        free(v);
    }
    words_finish(ws);
}

static int cmp_i64(const void *x, const void *y) {
    int64_t a = *(const int64_t *)x, b = *(const int64_t *)y;
    return a < b ? -1 : a > b;
}

typedef struct {
    int jumps, targets, fixups;
    uint64_t fixtbl;
} ModResult;

typedef struct {
    int64_t pc, mt;
    uint32_t w;
} Site;

typedef struct {
    int64_t mt;
    int idx;
} TIdx;

static int cmp_tidx(const void *x, const void *y) {
    int64_t a = ((const TIdx *)x)->mt, b = ((const TIdx *)y)->mt;
    return a < b ? -1 : a > b;
}

/* Patcher-owned allocations, freed by lumi_patch whether or not it succeeds. */
static struct {
    Nso main, s0, mod;
    uint8_t *mod_text_orig;
    Site *sites;
    int64_t *targets, *stub_at, *table;
    TIdx *order;
    uint8_t *has_b;
    Words ips, extra;
} G;

static int target_index(int64_t mt, size_t ntg) {
    TIdx key = {mt, 0};
    TIdx *f = bsearch(&key, G.order, ntg, sizeof(TIdx), cmp_tidx);
    if (!f) fail("internal: unknown target");
    return f->idx;
}

static void seg_append(Seg *s, const void *p, size_t n, const char *what) {
    if (s->len + n > s->cap) fail("not enough spare space %s", what);
    memcpy(s->d + s->len, p, n);
    s->len += n;
}
static void seg_append32(Seg *s, uint32_t v, const char *what) {
    uint8_t b[4];
    wr32(b, v);
    seg_append(s, b, 4, what);
}
static void seg_pad(Seg *s, size_t to, const char *what) {
    static const uint8_t z[8] = {0};
    if (to > s->len) seg_append(s, z, to - s->len, what);
}

/* Rewrites mod->main jumps through a walker and builds the pointer fix-up table. */
static ModResult patch_mod(Nso *mod, int64_t sub1_base, uint64_t key_main) {
    static const char *ro_msg = "in the mod's read-only data";
    static const char *tx_msg = "after the mod's code";
    Seg *text = &mod->s[0], *ro = &mod->s[1];
    uint32_t ro_mo = ro->mo, d_mo = mod->s[2].mo;
    int64_t n = (int64_t)text->len, memend = (int64_t)nso_mem_end(mod);
    Mod0 m0 = nso_mod0(mod);
    ModResult res = {0};

    /* dynamic tags: first DT_RELA (7) and DT_RELASZ (8) */
    int64_t rela = -1, relasz = -1;
    for (int64_t i = m0.dynamic;; i += 16) {
        uint8_t e[16];
        img_read(mod, i, e, 16);
        int64_t tag = (int64_t)rd64(e);
        if (tag == 0) break;
        if (tag == 7 && rela < 0) rela = (int64_t)rd64(e + 8);
        if (tag == 8 && relasz < 0) relasz = (int64_t)rd64(e + 8);
    }
    if (rela < 0 || relasz < 0) fail("subsdk1: relocation table not found");

    /* R_AARCH64_RELATIVE relocations pointing outside the mod = pointers into main */
    size_t nfix = 0, fixcap = (size_t)relasz / 24 + 1;
    uint32_t *fix = xmalloc(fixcap * 8);
    for (int64_t j = rela; j < rela + relasz; j += 24) {
        uint8_t e[24];
        img_read(mod, j, e, 24);
        uint64_t r_off = rd64(e), r_info = rd64(e + 8);
        int64_t r_add = (int64_t)rd64(e + 16);
        if ((r_info & 0xFFFFFFFF) == 1027 && (r_add < 0 || r_add > memend)) {
            if (!((int64_t)r_off >= d_mo && (int64_t)r_off < memend)) { free(fix); fail("unexpected relocation outside the mod's data"); }
            int64_t t = r_add + sub1_base;
            if (t < 0 || t > 0xFFFFFFFFLL) { free(fix); fail("relocation target out of range"); }
            fix[2 * nfix] = (uint32_t)r_off;
            fix[2 * nfix + 1] = (uint32_t)t;
            nfix++;
        }
    }

    /* direct jumps out of the mod */
    size_t nsites = 0;
    G.sites = xmalloc(sizeof(Site) * (size_t)(n / 4 + 1));
    for (int64_t pc = 0; pc + 4 <= n; pc += 4) {
        uint32_t w = rd32(text->d + pc);
        if (is_branch(w)) {
            int64_t t = branch_target(pc, w);
            if (t < 0 || t >= memend) { G.sites[nsites].pc = pc; G.sites[nsites].w = w; G.sites[nsites].mt = t + sub1_base; nsites++; }
        }
    }
    /* unique targets, sorted */
    G.targets = xmalloc(sizeof(int64_t) * (nsites + 1));
    size_t ntg = 0;
    for (size_t i = 0; i < nsites; i++) G.targets[i] = G.sites[i].mt;
    qsort(G.targets, nsites, sizeof(int64_t), cmp_i64);
    for (size_t i = 0; i < nsites; i++)
        if (!ntg || G.targets[ntg - 1] != G.targets[i]) G.targets[ntg++] = G.targets[i];
    if (ntg > 0xFFFF) { free(fix); fail("too many targets"); }

    /* Compact layout, only when the normal one doesn't fit (e.g. Shining Pearl): targets reached
     * by BL get 4-byte stubs and come first in the jump table. */
    Asm a;
    walker_mod(&a, n, 0, key_main, 0);
    int walker_len = a.n;
    int compact = n + 4 * (int64_t)walker_len + 8 * (int64_t)ntg > (int64_t)ro_mo;
    size_t nbl = 0;
    G.order = xmalloc(sizeof(TIdx) * (ntg + 1)); /* (target, index), sorted by target */
    G.table = xmalloc(sizeof(int64_t) * (ntg + 1)); /* targets in jump-table order */
    G.has_b = xmalloc(ntg + 1);
    if (!compact) {
        for (size_t i = 0; i < ntg; i++) { G.table[i] = G.targets[i]; G.order[i].mt = G.targets[i]; G.order[i].idx = (int)i; }
    } else {
        /* BL targets first (sorted), then the rest (sorted) */
        uint8_t *is_bl = xmalloc(ntg + 1);
        for (size_t i = 0; i < nsites; i++)
            if ((G.sites[i].w >> 26) == 0x25) {
                int64_t *f = bsearch(&G.sites[i].mt, G.targets, ntg, sizeof(int64_t), cmp_i64);
                is_bl[f - G.targets] = 1;
            }
        size_t k = 0;
        for (size_t i = 0; i < ntg; i++)
            if (is_bl[i]) G.table[k++] = G.targets[i];
        nbl = k;
        for (size_t i = 0; i < ntg; i++)
            if (!is_bl[i]) G.table[k++] = G.targets[i];
        free(is_bl);
        for (size_t i = 0; i < ntg; i++) { G.order[i].mt = G.table[i]; G.order[i].idx = (int)i; }
        qsort(G.order, ntg, sizeof(TIdx), cmp_tidx);
    }
    for (size_t i = 0; i < nsites; i++)
        if ((G.sites[i].w >> 26) == 0x05) G.has_b[target_index(G.sites[i].mt, ntg)] = 1;

    size_t tbl_off = (ro->len + 3) & ~(size_t)3;
    uint64_t tbl = ro_mo + tbl_off;
    seg_pad(ro, tbl_off, ro_msg);
    for (size_t i = 0; i < ntg; i++) {
        if (G.table[i] < 0 || G.table[i] > 0xFFFFFFFFLL) { free(fix); fail("jump target out of range"); }
        seg_append32(ro, (uint32_t)G.table[i], ro_msg);
    }
    size_t fix_off = (ro->len + 7) & ~(size_t)7;
    res.fixtbl = ro_mo + fix_off;
    seg_pad(ro, fix_off, ro_msg);
    for (size_t i = 0; i < nfix; i++) { seg_append32(ro, fix[2 * i], ro_msg); seg_append32(ro, fix[2 * i + 1], ro_msg); }
    free(fix);
    if (ro_mo + ro->len > d_mo) fail("not enough spare space %s", ro_msg);

    G.stub_at = xmalloc(sizeof(int64_t) * (ntg + 1));
    int64_t entry = n, wbase = n, bl_stubs = 0;
    if (!compact) {
        walker_mod(&a, n, m0.module_object, key_main, (int64_t)tbl);
        for (int i = 0; i < a.n; i++) seg_append32(text, a.code[i], tx_msg);
        for (size_t i = 0; i < ntg; i++) {
            int64_t s = (int64_t)text->len;
            G.stub_at[i] = s;
            seg_append32(text, movz(16, i, 0), tx_msg);
            seg_append32(text, b_(s + 4, n), tx_msg);
        }
    } else {
        /* Entry for the 4-byte BL stubs ("b entry"). The BL site left its return address in x30, so
         * the instruction before it is the "bl stub" that got here: its offset gives the stub, and the
         * stub's position gives the index. Uses only x16/x17, then falls through into the walker. */
        wbase = n + 4 * 6;
        bl_stubs = wbase + 4 * (int64_t)walker_len;
        seg_append32(text, ldur_w_m4(16, 30), tx_msg);
        seg_append32(text, sbfiz_x_2_26(16, 16), tx_msg);
        seg_append32(text, addr_(16, 16, 30), tx_msg);
        seg_append32(text, adr_(entry + 12, 17, bl_stubs + 4), tx_msg);
        seg_append32(text, subr(16, 16, 17), tx_msg);
        seg_append32(text, lsr2(16, 16), tx_msg);
        walker_mod(&a, wbase, m0.module_object, key_main, (int64_t)tbl);
        for (int i = 0; i < a.n; i++) seg_append32(text, a.code[i], tx_msg);
        for (size_t i = 0; i < nbl; i++) {
            int64_t s = (int64_t)text->len;
            if (s != bl_stubs + 4 * (int64_t)i) fail("internal: stub layout");
            seg_append32(text, b_(s, entry), tx_msg);
        }
        for (size_t i = 0; i < ntg; i++) {
            G.stub_at[i] = -1;
            if (!G.has_b[i]) continue;
            int64_t s = (int64_t)text->len;
            G.stub_at[i] = s;
            seg_append32(text, movz(16, i, 0), tx_msg);
            seg_append32(text, b_(s + 4, wbase), tx_msg);
        }
    }
    if (text->len > ro_mo) fail("not enough spare space %s", tx_msg);
    for (size_t i = 0; i < nsites; i++) {
        int idx = target_index(G.sites[i].mt, ntg);
        int is_bl = (G.sites[i].w >> 26) == 0x25;
        int64_t s = (compact && is_bl) ? bl_stubs + 4 * (int64_t)idx : G.stub_at[idx];
        if (s < 0) fail("internal: missing stub");
        wr32(text->d + G.sites[i].pc, is_bl ? bl_(G.sites[i].pc, s) : b_(G.sites[i].pc, s));
    }
    /* verify: follow each rewritten jump to its stub and check that the stub selects the right target */
    for (size_t i = 0; i < nsites; i++) {
        int64_t s = branch_target(G.sites[i].pc, rd32(text->d + G.sites[i].pc));
        uint32_t sw = rd32(text->d + s), idx;
        if (compact && (G.sites[i].w >> 26) == 0x25) {
            if (sw != b_(s, entry) || (s - bl_stubs) % 4) fail("internal: verification failed");
            idx = (uint32_t)((s - bl_stubs) / 4);
        } else {
            idx = (sw >> 5) & 0xFFFF;
        }
        if (rd32(ro->d + tbl_off + 4 * idx) != (uint32_t)G.sites[i].mt) fail("internal: verification failed");
    }
    res.jumps = (int)nsites;
    res.targets = (int)ntg;
    res.fixups = (int)nfix;
    return res;
}

typedef struct {
    int64_t c0, c1;
} Cave;

typedef struct {
    int routed, disabled, stubs;
} MainResult;

/* What patch_main needs to know about the game's main: read from the file itself (BreRun mode),
 * or built in for a known game (home-screen mode, which has no game files). */
typedef struct {
    int64_t main_end, sub1_base, module_object;
    Nso *main;                 /* if set, function ends are found by reading main */
    const LumiCave *caves;     /* otherwise, from this table */
    int ncaves;
} MainLayout;

static int64_t cave_end(const MainLayout *L, int64_t a) {
    if (L->main) {
        int64_t r = a;
        while (nso_u32(L->main, r) != RET) r += 4; /* main is unchanged at this point */
        return r;
    }
    for (int i = 0; i < L->ncaves; i++)
        if (L->caves[i].site == a) return L->caves[i].end;
    fail("unexpected patch layout");
    return 0;
}

/* Rewrites the .ips so every jump into the mod goes through a runtime walker. Leaves the result
 * in words (the .ips's own words, changed) and G.extra (new code); the caller writes them out. */
static MainResult patch_main(const MainLayout *L, Words *words, const uint8_t *mod_text, size_t mod_text_len,
                             uint64_t key_mod, uint64_t fixtbl, uint64_t nfix) {
    int64_t main_end = L->main_end, sub1_base = L->sub1_base;
    MainResult res = {0};
    Cave caves[256];
    int ncaves = 0;
    for (size_t i = 0; i < words->n; i++) {
        int64_t a = words->w[i].addr;
        uint32_t w = words->w[i].word;
        Word *next = words_find(words, a + 4);
        if ((w >> 26) == 0x05 && next && next->word == RET && branch_target(a, w) >= main_end) {
            int64_t r = cave_end(L, a);
            if (ncaves == 256) fail("too many free code areas");
            caves[ncaves].c0 = a + 8;
            caves[ncaves].c1 = r;
            ncaves++;
        }
    }
    if (!ncaves) fail("no free code space found (unexpected patch layout)");
    for (size_t i = 0; i < words->n; i++)
        for (int c = 0; c < ncaves; c++)
            if (words->w[i].addr >= caves[c].c0 && words->w[i].addr < caves[c].c1) fail("patch overlaps free code space (unexpected patch layout)");
    /* stable sort, largest first */
    for (int i = 1; i < ncaves; i++) {
        Cave c = caves[i];
        int j = i - 1;
        while (j >= 0 && (caves[j].c1 - caves[j].c0) < (c.c1 - c.c0)) { caves[j + 1] = caves[j]; j--; }
        caves[j + 1] = c;
    }
    int64_t W = caves[0].c0;
    Asm a;
    walker_main(&a, W, L->module_object, key_mod, fixtbl, nfix);
    caves[0].c0 += 4 * a.n;
    if (caves[0].c0 > caves[0].c1) fail("walker does not fit");
    for (int i = 0; i < a.n; i++) words_add(&G.extra, W + 4 * i, a.code[i]);

    int64_t stub_T[1024], stub_s[1024];
    int nstubs = 0;
    for (size_t i = 0; i < words->n; i++) {
        int64_t ad = words->w[i].addr;
        uint32_t w = words->w[i].word;
        if (!(is_branch(w) && branch_target(ad, w) >= main_end)) continue;
        int64_t T = branch_target(ad, w) - sub1_base;
        if (T < 0 || T >= (int64_t)mod_text_len) fail("patch jumps outside the mod's code");
        Word *next = words_find(words, ad + 4);
        if ((w >> 26) == 0x05 && next && next->word == RET && T + 4 <= (int64_t)mod_text_len && rd32(mod_text + T) == RET) {
            words->w[i].word = RET;
            res.disabled++;
            continue;
        }
        int64_t s = -1;
        for (int k = 0; k < nstubs; k++)
            if (stub_T[k] == T) { s = stub_s[k]; break; }
        if (s < 0) {
            for (int c = 0; c < ncaves && s < 0; c++) {
                if (caves[c].c1 - caves[c].c0 >= 8) {
                    s = caves[c].c0;
                    caves[c].c0 += 8;
                    if (T % 4 || (T >> 2) > 0xFFFF) fail("mod offset out of range");
                    words_add(&G.extra, s, movz(16, (uint64_t)(T >> 2), 0));
                    words_add(&G.extra, s + 4, b_(s + 4, W));
                    if (nstubs == 1024) fail("too many stubs");
                    stub_T[nstubs] = T;
                    stub_s[nstubs] = s;
                    nstubs++;
                }
            }
            if (s < 0) fail("out of free code space");
        }
        words->w[i].word = (w >> 26) == 0x25 ? bl_(ad, s) : b_(ad, s);
        res.routed++;
    }
    for (size_t i = 0; i < G.extra.n; i++)
        if (words_find(words, G.extra.w[i].addr)) fail("internal overlap");
    res.stubs = nstubs;
    return res;
}

/* An IPS32 patch (offsets = memory address + 0x100, as kaiHEN and Atmosphere expect) that writes
 * the words into main. Both lists are sorted by address and don't overlap. */
static void build_ips32(const Words *a, const Words *b, Buf *out) {
    size_t n = a->n + b->n, cap = 5 + n * (6 + 4) + 4, pos = 0;
    uint8_t *o = malloc(cap);
    if (!o) fail("out of memory");
    memcpy(o, "IPS32", 5);
    pos = 5;
    size_t i = 0, j = 0;
    int64_t run_start = -1, run_next = -1;
    size_t len_at = 0;
    while (i < a->n || j < b->n) {
        const Word *w = (j >= b->n || (i < a->n && a->w[i].addr < b->w[j].addr)) ? &a->w[i++] : &b->w[j++];
        if (run_start < 0 || w->addr != run_next || run_next - run_start >= 0xFFFC) {
            if (run_start >= 0) { o[len_at] = (uint8_t)((run_next - run_start) >> 8); o[len_at + 1] = (uint8_t)(run_next - run_start); }
            int64_t off = w->addr + 0x100;
            if (off < 0 || off > 0xFFFFFFFFLL || off == 0x45454F46) { free(o); fail("patch offset can't be stored in IPS32"); }
            o[pos++] = (uint8_t)(off >> 24); o[pos++] = (uint8_t)(off >> 16); o[pos++] = (uint8_t)(off >> 8); o[pos++] = (uint8_t)off;
            len_at = pos;
            pos += 2;
            run_start = w->addr;
            run_next = w->addr;
        }
        wr32(o + pos, w->word);
        pos += 4;
        run_next += 4;
    }
    if (run_start >= 0) { o[len_at] = (uint8_t)((run_next - run_start) >> 8); o[len_at + 1] = (uint8_t)(run_next - run_start); }
    memcpy(o + pos, "EEOF", 4);
    pos += 4;
    out->data = o;
    out->size = pos;
}

static void cleanup(void) {
    nso_free(&G.main);
    nso_free(&G.s0);
    nso_free(&G.mod);
    free(G.mod_text_orig);
    free(G.sites);
    free(G.targets);
    free(G.stub_at);
    free(G.table);
    free(G.order);
    free(G.has_b);
    free(G.ips.w);
    free(G.extra.w);
    memset(&G, 0, sizeof G);
}

int lumi_build_id(const uint8_t *nso, size_t size, char out[33]) {
    static const char hx[] = "0123456789ABCDEF";
    if (size < 0x100 || memcmp(nso, "NSO0", 4)) return -1;
    for (int i = 0; i < 16; i++) { out[2 * i] = hx[nso[0x40 + i] >> 4]; out[2 * i + 1] = hx[nso[0x40 + i] & 15]; }
    out[32] = 0;
    return 0;
}

static void logf_(lumi_log_fn log, const char *fmt, ...) {
    char msg[256];
    va_list ap;
    if (!log) return;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    log(msg);
}

int lumi_patch(const Buf *main_raw, const Buf *s0_raw, const Buf *sub_raw, const Buf *ips_raw,
               Buf *out_main, Buf *out_mod, LumiStats *st, lumi_log_fn log, lumi_progress_fn progress,
               char *err, size_t errlen) {
    memset(&G, 0, sizeof G);
    memset(out_main, 0, sizeof *out_main);
    memset(out_mod, 0, sizeof *out_mod);
    g_err = err;
    g_errlen = errlen;
    g_progress = NULL;
    if (setjmp(g_jmp)) {
        LZ4HC_progress_cb = NULL;
        g_progress = NULL;
        cleanup();
        buf_free(out_main);
        buf_free(out_mod);
        return -1;
    }
    logf_(log, "Reading the game and mod code ...\n");
    nso_load(&G.main, main_raw, "main");
    nso_load(&G.s0, s0_raw, "subsdk0");
    nso_load(&G.mod, sub_raw, "subsdk1");
    parse_ips(ips_raw, &G.ips);

    size_t mtl = G.mod.s[0].len;
    G.mod_text_orig = xmalloc(mtl);
    memcpy(G.mod_text_orig, G.mod.s[0].d, mtl);
    int64_t main_end = (int64_t)nso_mem_end(&G.main);
    int64_t sub1_base = main_end + (int64_t)nso_mem_end(&G.s0);
    Mod0 mm0 = nso_mod0(&G.main), md0 = nso_mod0(&G.mod);
    uint64_t key_main = (uint64_t)mm0.dynamic, key_mod = (uint64_t)md0.dynamic;
    if (key_main == key_mod) fail("cannot tell main and the mod apart");

    logf_(log, "Rewriting the mod ...\n");
    ModResult r1 = patch_mod(&G.mod, sub1_base, key_main);
    logf_(log, "  %d jumps into the game (%d functions), %d stored pointers\n", r1.jumps, r1.targets, r1.fixups);
    logf_(log, "Rewriting the game's code patch ...\n");
    MainLayout L = {main_end, sub1_base, mm0.module_object, &G.main, NULL, 0};
    MainResult r2 = patch_main(&L, &G.ips, G.mod_text_orig, mtl, key_mod, r1.fixtbl, (uint64_t)r1.fixups);
    for (size_t i = 0; i < G.ips.n; i++) nso_put(&G.main, G.ips.w[i].addr, G.ips.w[i].word);
    for (size_t i = 0; i < G.extra.n; i++) nso_put(&G.main, G.extra.w[i].addr, G.extra.w[i].word);
    logf_(log, "  %d jumps into the mod routed (%d stubs), %d switched off directly\n", r2.routed, r2.stubs, r2.disabled);
    logf_(log, "Compressing the patched code (this takes a minute or two) ...\n");
    g_progress = progress;
    g_prog_base = 0;
    g_prog_total = nso_compressed_bytes(&G.main) + nso_compressed_bytes(&G.mod);
    lz4_progress(0);
    nso_build(&G.main, out_main);
    nso_build(&G.mod, out_mod);
    g_progress = NULL;
    if (st) {
        st->jumps = r1.jumps; st->targets = r1.targets; st->fixups = r1.fixups;
        st->routed = r2.routed; st->stubs = r2.stubs; st->disabled = r2.disabled;
    }
    cleanup();
    return 0;
}

int lumi_patch_home(const LumiGame *game, const Buf *sub_raw, const Buf *ips_raw, Buf *out_mod, Buf *out_ips,
                    LumiStats *st, lumi_log_fn log, lumi_progress_fn progress, char *err, size_t errlen) {
    memset(&G, 0, sizeof G);
    memset(out_mod, 0, sizeof *out_mod);
    memset(out_ips, 0, sizeof *out_ips);
    g_err = err;
    g_errlen = errlen;
    g_progress = NULL;
    if (setjmp(g_jmp)) {
        LZ4HC_progress_cb = NULL;
        g_progress = NULL;
        cleanup();
        buf_free(out_mod);
        buf_free(out_ips);
        return -1;
    }
    logf_(log, "Reading the mod code ...\n");
    nso_load(&G.mod, sub_raw, "subsdk1");
    parse_ips(ips_raw, &G.ips);
    size_t mtl = G.mod.s[0].len;
    G.mod_text_orig = xmalloc(mtl);
    memcpy(G.mod_text_orig, G.mod.s[0].d, mtl);
    int64_t main_end = game->main_end, sub1_base = (int64_t)game->main_end + game->subsdk0_end;
    Mod0 md0 = nso_mod0(&G.mod);
    uint64_t key_main = game->dynamic, key_mod = (uint64_t)md0.dynamic;
    if (key_main == key_mod) fail("cannot tell main and the mod apart");

    logf_(log, "Rewriting the mod ...\n");
    ModResult r1 = patch_mod(&G.mod, sub1_base, key_main);
    logf_(log, "  %d jumps into the game (%d functions), %d stored pointers\n", r1.jumps, r1.targets, r1.fixups);
    logf_(log, "Rewriting the game's code patch ...\n");
    MainLayout L = {main_end, sub1_base, game->module_object, NULL, game->caves, game->ncaves};
    MainResult r2 = patch_main(&L, &G.ips, G.mod_text_orig, mtl, key_mod, r1.fixtbl, (uint64_t)r1.fixups);
    logf_(log, "  %d jumps into the mod routed (%d stubs), %d switched off directly\n", r2.routed, r2.stubs, r2.disabled);
    words_finish(&G.extra);
    build_ips32(&G.ips, &G.extra, out_ips);
    logf_(log, "Compressing the patched mod ...\n");
    g_progress = progress;
    g_prog_base = 0;
    g_prog_total = nso_compressed_bytes(&G.mod);
    lz4_progress(0);
    nso_build(&G.mod, out_mod);
    g_progress = NULL;
    if (st) {
        st->jumps = r1.jumps; st->targets = r1.targets; st->fixups = r1.fixups;
        st->routed = r2.routed; st->stubs = r2.stubs; st->disabled = r2.disabled;
    }
    cleanup();
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* NX2 BreRun fingerprint lists                                                                */
/* ------------------------------------------------------------------------------------------ */
static void hexname(const char *name, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (; *name; name++) { *out++ = hx[(uint8_t)*name >> 4]; *out++ = hx[(uint8_t)*name & 15]; }
    *out = 0;
}

int lumi_update_list(const Buf *in, int use_sha, const Buf *new_main, const Buf *new_mod, Buf *out,
                     char *err, size_t errlen) {
    const char *names[2] = {"main", "subsdk1"};
    const Buf *datas[2] = {new_main, new_mod};
    char key[2][64], stub[2][64], val[2][80];
    for (int i = 0; i < 2; i++) {
        char tmp[32];
        hexname(names[i], key[i]);
        snprintf(tmp, sizeof tmp, "%s.stub", names[i]);
        hexname(tmp, stub[i]);
        if (use_sha) sha256_hex(datas[i]->data, datas[i]->size, val[i]);
        else snprintf(val[i], sizeof val[i], "%lu", (unsigned long)datas[i]->size);
    }
    size_t cap = in->size + 512;
    char *o = malloc(cap);
    if (!o) { snprintf(err, errlen, "out of memory"); return -1; }
    size_t olen = 0;
    int hit[2] = {0, 0};
    const char *p = (const char *)in->data, *end = p + in->size;
    for (;;) {
        const char *nl = memchr(p, '\n', end - p);
        const char *le = nl ? nl : end;
        size_t ll = le - p;
        int replaced = -1;
        if (olen + ll + 256 > cap) {
            cap = (olen + ll + 256) * 2;
            char *q = realloc(o, cap);
            if (!q) { free(o); snprintf(err, errlen, "out of memory"); return -1; }
            o = q;
        }
        for (int i = 0; i < 2; i++) {
            size_t kl = strlen(key[i]), sl = strlen(stub[i]);
            if ((ll > kl && !memcmp(p, key[i], kl) && p[kl] == '=') || (ll > sl && !memcmp(p, stub[i], sl) && p[sl] == '=')) {
                replaced = i;
                hit[i] = 1;
            }
        }
        if (replaced >= 0) {
            int w = snprintf(o + olen, cap - olen, "%s=%s", key[replaced], val[replaced]);
            olen += w;
        } else {
            memcpy(o + olen, p, ll);
            olen += ll;
        }
        if (!nl) break;
        o[olen++] = '\n';
        p = nl + 1;
    }
    for (int i = 0; i < 2; i++)
        if (!hit[i]) {
            free(o);
            snprintf(err, errlen, "the BreRun %s list has no entry for %s", use_sha ? "content" : "inventory", names[i]);
            return -1;
        }
    out->data = (uint8_t *)o;
    out->size = olen;
    return 0;
}

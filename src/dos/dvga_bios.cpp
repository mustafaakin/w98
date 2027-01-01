// Video BIOS (int 10h).
#include "dvga.h"

namespace dos::vga {

// ------------------------------------------------------------------ guest memory
u32 gptr_(int seg, int reg) {
    const DSeg& s = C.s[seg];
    return s.base + (s.big ? C.r[reg] : (C.r[reg] & 0xffff));
}
static inline bool slow(u32 a, u32 n) { return (C.cr0 & 0x80000000u) || (a < 0xC0000 && a + n > 0xA0000) || u64(a) + n > RAM_SIZE; }
u8 g8(u32 a) { return slow(a, 1) ? cpu_rd8(a) : m8(a); }
u16 g16(u32 a) { return slow(a, 2) ? cpu_rd16(a) : m16(a); }
u32 g32(u32 a) { return slow(a, 4) ? cpu_rd32(a) : m32(a); }
void g8w(u32 a, u8 v) { if (slow(a, 1)) cpu_wr8(a, v); else s8w(a, v); }
void g16w(u32 a, u16 v) { if (slow(a, 2)) cpu_wr16(a, v); else s16w(a, v); }
void g32w(u32 a, u32 v) { if (slow(a, 4)) cpu_wr32(a, v); else s32w(a, v); }
void gread(u32 a, void* d, u32 n) {
    if (!slow(a, n)) { memcpy(d, P(a), n); return; }
    for (u32 i = 0; i < n; i++) ((u8*)d)[i] = cpu_rd8(a + i);
}
void gwrite(u32 a, const void* s, u32 n) {
    if (!slow(a, n)) { memcpy(P(a), s, n); return; }
    for (u32 i = 0; i < n; i++) cpu_wr8(a + i, ((const u8*)s)[i]);
}
void gset_es(u16 seg) {
    if (C.cr0 & 1 && !(C.fl & 0x20000)) return;
    cpu_set_real_seg(ES, seg);
}

// ------------------------------------------------------------------ standard modes
enum { P_CGA, P_EGA, P_VGA, P_MONO };

#define CR_T40(ms, ctl) {0x2d,0x27,0x28,0x90,0x2b,0xa0,0xbf,0x1f,0x00,ms,0x0d,0x0e,0,0,0,0,0x9c,0x8e,0x8f,0x14,ctl,0x96,0xb9,0xa3,0xff}
#define CR_T80(ms, ctl) {0x5f,0x4f,0x50,0x82,0x55,0x81,0xbf,0x1f,0x00,ms,0x0d,0x0e,0,0,0,0,0x9c,0x8e,0x8f,0x28,ctl,0x96,0xb9,0xa3,0xff}
#define CR_350 {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x40,0,0,0,0,0,0,0x83,0x85,0x5d,0x28,0x0f,0x63,0xba,0xe3,0xff}
#define CR_480 {0x5f,0x4f,0x50,0x82,0x54,0x80,0x0b,0x3e,0x00,0x40,0,0,0,0,0,0,0xea,0x8c,0xdf,0x28,0x00,0xe7,0x04,0xe3,0xff}
#define AC_64 0,1,2,3,4,5,0x14,7,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f
#define AC_16 0,1,2,3,4,5,6,7,0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17
#define GC_PL {0,0,0,0,0,0x00,0x05,0x0f,0xff}

static const ModeDef modes[] = {
    {0x00, K_TEXT, 40, 25, 16, 0x0800, P_EGA, 0x67, {0x08,3,0,2}, CR_T40(0x4f,0x1f), {AC_64,0x0c,0,0x0f,8}, {0,0,0,0,0,0x10,0x0e,0x0f,0xff}},
    {0x01, K_TEXT, 40, 25, 16, 0x0800, P_EGA, 0x67, {0x08,3,0,2}, CR_T40(0x4f,0x1f), {AC_64,0x0c,0,0x0f,8}, {0,0,0,0,0,0x10,0x0e,0x0f,0xff}},
    {0x02, K_TEXT, 80, 25, 16, 0x1000, P_EGA, 0x67, {0x00,3,0,2}, CR_T80(0x4f,0x1f), {AC_64,0x0c,0,0x0f,8}, {0,0,0,0,0,0x10,0x0e,0x0f,0xff}},
    {0x03, K_TEXT, 80, 25, 16, 0x1000, P_EGA, 0x67, {0x00,3,0,2}, CR_T80(0x4f,0x1f), {AC_64,0x0c,0,0x0f,8}, {0,0,0,0,0,0x10,0x0e,0x0f,0xff}},
    {0x04, K_CGA4, 40, 25, 8, 0x4000, P_CGA, 0x63, {0x09,3,0,2},
     {0x2d,0x27,0x28,0x90,0x2b,0x80,0xbf,0x1f,0x00,0xc1,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x14,0x00,0x96,0xb9,0xa2,0xff},
     {0x00,0x13,0x15,0x17,2,4,6,7,0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x01,0,0x03,0}, {0,0,0,0,0,0x30,0x0f,0x0f,0xff}},
    {0x05, K_CGA4, 40, 25, 8, 0x4000, P_CGA, 0x63, {0x09,3,0,2},
     {0x2d,0x27,0x28,0x90,0x2b,0x80,0xbf,0x1f,0x00,0xc1,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x14,0x00,0x96,0xb9,0xa2,0xff},
     {0x00,0x13,0x15,0x17,2,4,6,7,0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x01,0,0x03,0}, {0,0,0,0,0,0x30,0x0f,0x0f,0xff}},
    {0x06, K_PLANAR, 80, 25, 8, 0x4000, P_CGA, 0x63, {0x01,1,0,6},
     {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0xc1,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x28,0x00,0x96,0xb9,0xc2,0xff},
     {0,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x01,0,0x01,0}, {0,0,0,0,0,0x00,0x0d,0x0f,0xff}},
    {0x07, K_TEXT, 80, 25, 16, 0x1000, P_MONO, 0x66, {0x00,3,0,2}, CR_T80(0x4f,0x0f),
     {0,8,8,8,8,8,8,8,0x10,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x0e,0,0x0f,8}, {0,0,0,0,0,0x10,0x0a,0x0f,0xff}},
    {0x0d, K_PLANAR, 40, 25, 8, 0x2000, P_CGA, 0x63, {0x09,0x0f,0,6},
     {0x2d,0x27,0x28,0x90,0x2b,0x80,0xbf,0x1f,0x00,0xc0,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x14,0x00,0x96,0xb9,0xe3,0xff},
     {AC_16,0x01,0,0x0f,0}, GC_PL},
    {0x0e, K_PLANAR, 80, 25, 8, 0x4000, P_CGA, 0x63, {0x01,0x0f,0,6},
     {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0xc0,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x28,0x00,0x96,0xb9,0xe3,0xff},
     {AC_16,0x01,0,0x0f,0}, GC_PL},
    {0x0f, K_PLANAR, 80, 25, 14, 0x8000, P_MONO, 0xa3, {0x01,0x0f,0,6}, CR_350,
     {0,8,0,0,0x18,0x18,0,0,0,8,0,0,8,0x18,0,0,0x0b,0,0x05,0}, GC_PL},
    {0x10, K_PLANAR, 80, 25, 14, 0x8000, P_EGA, 0xa3, {0x01,0x0f,0,6}, CR_350, {AC_64,0x01,0,0x0f,0}, GC_PL},
    {0x11, K_PLANAR, 80, 30, 16, 0xa000, P_EGA, 0xe3, {0x01,0x0f,0,6}, CR_480,
     {0,0x3f,0,0x3f,0,0x3f,0,0x3f,0,0x3f,0,0x3f,0,0x3f,0,0x3f,0x01,0,0x0f,0}, GC_PL},
    {0x12, K_PLANAR, 80, 30, 16, 0xa000, P_EGA, 0xe3, {0x01,0x0f,0,6}, CR_480, {AC_64,0x01,0,0x0f,0}, GC_PL},
    {0x13, K_256, 40, 25, 8, 0x2000, P_VGA, 0x63, {0x01,0x0f,0,0x0e},
     {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x41,0,0,0,0,0,0,0x9c,0x8e,0x8f,0x28,0x40,0x96,0xb9,0xa3,0xff},
     {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,0x41,0,0x0f,0}, {0,0,0,0,0,0x40,0x05,0x0f,0xff}},
    {0x6a, K_PLANAR, 100, 37, 16, 0xf000, P_EGA, 0xe3, {0x01,0x0f,0,6},
     {0x7f,0x63,0x63,0x83,0x6b,0x1b,0x72,0xf0,0x00,0x60,0,0,0,0,0,0,0x59,0x8d,0x57,0x32,0x00,0x57,0x73,0xe3,0xff},
     {AC_64,0x01,0,0x0f,0}, GC_PL},
};

const ModeDef* find_mode(int m) {
    for (auto& d : modes) if (d.mode == m) return &d;
    return nullptr;
}

// ------------------------------------------------------------------ default palettes
static void cga_rgb(int c, u8* o) {
    int hi = c & 8 ? 0x15 : 0;
    o[0] = (c & 4 ? 0x2a : 0) + hi; o[1] = (c & 2 ? 0x2a : 0) + hi; o[2] = (c & 1 ? 0x2a : 0) + hi;
    if (c == 6) o[1] = 0x15;
}
static void put(int i, int r, int g, int b) { V.dac[i][0] = r; V.dac[i][1] = g; V.dac[i][2] = b; }

void load_default_pal(int which) {
    memset(V.dac, 0, sizeof V.dac);
    V.dacmask = 0xff; V.dacbits = 6;
    u8 c[3];
    switch (which) {
    case P_CGA:
        for (int i = 0; i < 64; i++) { cga_rgb((i & 7) | ((i & 0x10) >> 1), c); put(i, c[0], c[1], c[2]); }
        break;
    case P_EGA:
        for (int i = 0; i < 64; i++)
            put(i, (i & 4 ? 0x2a : 0) + (i & 0x20 ? 0x15 : 0), (i & 2 ? 0x2a : 0) + (i & 0x10 ? 0x15 : 0), (i & 1 ? 0x2a : 0) + (i & 8 ? 0x15 : 0));
        break;
    case P_MONO:
        for (int i = 0; i < 64; i++) { int g = (i & 8 ? 0x2a : 0) + (i & 0x10 ? 0x15 : 0); put(i, g, g, g); }
        break;
    default: {
        for (int i = 0; i < 16; i++) { cga_rgb(i, c); put(i, c[0], c[1], c[2]); }
        static const u8 grey[16] = {0,5,8,11,14,17,20,24,28,32,36,40,45,50,56,63};
        for (int i = 0; i < 16; i++) put(16 + i, grey[i], grey[i], grey[i]);
        static const u8 ramp[9][5] = {
            {0,16,31,47,63}, {31,39,47,55,63}, {45,49,54,58,63},
            {0,7,14,21,28},  {14,17,21,24,28}, {20,22,24,26,28},
            {0,4,8,12,16},   {8,10,12,14,16},  {11,12,13,15,16}};
        int i = 32;
        for (auto& r : ramp)
            for (int k = 0; k < 24; k++, i++) {
                int seg = k / 4, t = k % 4, up = r[t], dn = r[4 - t], lo = r[0], hi = r[4];
                switch (seg) {
                case 0: put(i, up, lo, hi); break;
                case 1: put(i, hi, lo, dn); break;
                case 2: put(i, hi, up, lo); break;
                case 3: put(i, dn, hi, lo); break;
                case 4: put(i, lo, hi, up); break;
                default: put(i, lo, dn, hi); break;
                }
            }
    }
    }
    V.paldirty = V.dirty = true;
}

static void grey_sum(int first, int n) {
    for (int i = 0; i < n; i++) {
        u8* c = V.dac[(first + i) & 255];
        int g = (c[0] * 77 + c[1] * 151 + c[2] * 28 + 128) >> 8;
        c[0] = c[1] = c[2] = g;
    }
    V.paldirty = V.dirty = true;
}

// ------------------------------------------------------------------ BDA helpers
static inline int cols() { int c = m16(0x44a); return c ? c : 80; }
static inline int rows() { return m8(0x484) + 1; }
static inline int chh() { int c = m16(0x485); return c && c <= 32 ? c : 8; }
static inline int curpage() { return m8(0x462) & 7; }
static inline u32 pageoff(int p) { return V.mode == 0x13 ? 0 : u32(m16(0x44c)) * (p & 7); }

static void load_font(const u8* f, int count, int first, int block, int h) {
    u32 base = font_block(block);
    for (int i = 0; i < count; i++) {
        int ch = first + i;
        if (ch > 255) break;
        for (int y = 0; y < 32; y++) plane(2, base + ch * 32 + y) = y < h ? f[i * h + y] : 0;
    }
    V.dirty = true;
}
static u32 rom_font(int h) { return farptr(h == 8 ? ROM_F8 : h == 14 ? ROM_F14 : ROM_F16); }

static void set_cursor_shape(u16 cx) {
    s16w(0x460, cx);
    if (V.kind != K_TEXT) return;
    int s = (cx >> 8) & 0x1f, e = cx & 0x1f, h = chh();
    if ((cx & 0x6000) == 0x2000 || (cx & 0x6000) == 0x6000) { V.cr[0x0a] = 0x20; V.cr[0x0b] = 0; V.dirty = true; return; }
    if (!(m8(0x487) & 1) && h > 8 && s < 8 && e < 8 && e >= s) {
        if (e != s + 1) s = (s + 1) * h / 8 - 1; else s = (e + 1) * h / 8 - 2;
        e = (e + 1) * h / 8 - 1;
        if (s < 0) s = 0;
    }
    V.cr[0x0a] = s; V.cr[0x0b] = e;
    V.dirty = true;
}

static void set_cursor(int page, int x, int y) {
    page &= 7;
    s16w(0x450 + page * 2, (y & 0xff) << 8 | (x & 0xff));
    if (page == curpage() && V.kind == K_TEXT) {
        u32 a = pageoff(page) / 2 + y * cols() + x;
        V.cr[0x0e] = a >> 8; V.cr[0x0f] = a;
        V.dirty = true;
    }
}

bool set_mode(int m, bool clear) {
    const ModeDef* d = find_mode(m);
    if (!d) return false;
    if (trace_level()) logf("vga: mode %02x%s", m, clear ? "" : " (no clear)");
    vbe_off();
    V.mode = m; V.kind = d->kind;
    V.cga_legacy = false; memset(V.cga_cr, 0, sizeof V.cga_cr);
    memset(V.seq, 0, sizeof V.seq); memset(V.gc, 0, sizeof V.gc); memset(V.cr, 0, sizeof V.cr); memset(V.ac, 0, sizeof V.ac);
    V.misc = d->misc;
    V.seq[0] = 3; memcpy(V.seq + 1, d->seq, 4);
    memcpy(V.cr, d->cr, 25); memcpy(V.ac, d->ac, 20); memcpy(V.gc, d->gc, 9);
    V.aci = 0x20; V.acflip = false;
    V.latch = 0;
    int h = d->ch;
    const u8* f = h == 8 ? font8 : h == 14 ? font14 : font16;
    u8 ctl = m8(0x489);
    int pal = d->pal;
    if (d->kind == K_TEXT) {
        if (ctl & 0x80 && m != 7) {  // 200 lines
            h = 8; f = font8; V.cr[9] = 0xc7; V.cr[0x0a] = 6; V.cr[0x0b] = 7; V.seq[1] |= 1; V.misc = 0x63;
            static const u8 a16[16] = {AC_16}; memcpy(V.ac, a16, 16); V.ac[0x13] = 0; pal = P_CGA;
        } else if (!(ctl & 0x10)) {  // 350 lines
            h = 14; f = font14; V.cr[9] = 0x4d; V.cr[0x0a] = 0x0b; V.cr[0x0b] = 0x0c;
            V.cr[0x10] = 0x83; V.cr[0x11] = 0x85; V.cr[0x12] = 0x5d; V.cr[0x15] = 0x63; V.cr[0x16] = 0xba;
            V.misc = (V.misc & 1) | 0xa2;
            if (m == 7) V.cr[0x14] = 0x0d;
        }
    }
    if (!(ctl & 8)) {
        load_default_pal(pal);
        if (ctl & 2) grey_sum(0, 256);
    } else if (V.dacbits == 8) V.dacbits = 6;

    static const u8 cgam[8] = {0x2c, 0x28, 0x2d, 0x29, 0x2a, 0x2e, 0x1e, 0x29};
    V.cga_mode = m < 8 ? cgam[m] : 0x29;
    V.cga_color = m == 6 ? 0x3f : 0x30;
    if (m == 5) cga_apply_color();

    if (clear) {
        if (d->kind == K_TEXT) for (int i = 0; i < 0x4000; i++) { plane(0, i) = 0x20; plane(1, i) = 7; }
        else memset(vram, 0, 0x40000);
    }
    if (d->kind == K_TEXT) load_font(f, 256, 0, 0, h);

    s8w(0x449, m);
    s16w(0x44a, d->cols);
    s16w(0x44c, d->pagesz);
    s16w(0x44e, 0);
    memset(P(0x450), 0, 16);
    s16w(0x460, d->kind == K_TEXT ? 0x0607 : 0);
    s8w(0x462, 0);
    s16w(0x463, V.misc & 1 ? 0x3d4 : 0x3b4);
    s8w(0x465, V.cga_mode);
    s8w(0x466, V.cga_color);
    s8w(0x484, d->rows - 1);
    s16w(0x485, h);
    s8w(0x487, (m8(0x487) & 0x7f) | (clear ? 0 : 0x80));
    s8w(0x489, ctl & 0x7f);
    s32w(0x1f * 4, farptr(ROM_F8 + 1024));
    s32w(0x43 * 4, rom_font(h));
    // Equipment word: bits 4-5 select mono or color.
    u8 eq = m8(0x410) & ~0x30;
    s8w(0x410, eq | (m == 7 ? 0x30 : 0x20));

    update_access();
    update_geo();
    set_start(0);
    announce();
    return true;
}

// ------------------------------------------------------------------ pixels
static inline u8& cga_byte(u32 o) { return plane(o & 1, (o >> 1) & 0x3fff); }
static inline u32 cga_off(int x, int y) { return (y & 1) * 0x2000 + (y >> 1) * 80 + x; }

static void put_px(int page, int x, int y, u8 c) {
    V.dirty = true;
    switch (V.kind) {
    case K_CGA4: {
        if (x >= 320 || y >= 200) return;
        u8& b = cga_byte(cga_off(x >> 2, y));
        int sh = 6 - (x & 3) * 2; u8 v = (c & 3) << sh;
        b = c & 0x80 ? b ^ v : (b & ~(3 << sh)) | v;
        break;
    }
    case K_PLANAR: {
        u32 o = V.mode == 6 ? cga_off(x >> 3, y) : pageoff(page) + y * cols() + (x >> 3);
        u32& d = vram[o & 0xffff];
        u32 bit = 0x01010101u << (7 - (x & 7)), v = 0;
        for (int p = 0; p < 4; p++) if (c >> p & 1) v |= 0xffu << (p * 8);
        v &= bit;
        d = c & 0x80 ? d ^ v : (d & ~bit) | v;
        break;
    }
    case K_256: vb()[(y * 320 + x) & 0xffff] = c; break;
    case K_SVGA:
        if (V.sv.bpp == 8 && x < V.sv.w && y < V.sv.h) svmem[y * V.sv.pitch + x] = c;
        break;
    }
}
static u8 get_px(int page, int x, int y) {
    switch (V.kind) {
    case K_CGA4: return (cga_byte(cga_off(x >> 2, y)) >> (6 - (x & 3) * 2)) & 3;
    case K_PLANAR: {
        u32 o = V.mode == 6 ? cga_off(x >> 3, y) : pageoff(page) + y * cols() + (x >> 3);
        u32 d = vram[o & 0xffff] >> (7 - (x & 7));
        u8 c = (d & 1) | ((d >> 7) & 2) | ((d >> 14) & 4) | ((d >> 21) & 8);
        return V.mode == 6 ? c & 1 : c;
    }
    case K_256: return vb()[(y * 320 + x) & 0xffff];
    case K_SVGA: return V.sv.bpp == 8 && x < V.sv.w && y < V.sv.h ? svmem[y * V.sv.pitch + x] : 0;
    }
    return 0;
}

// ------------------------------------------------------------------ characters
static void glyph(u8 ch, u8* out, int h) {
    u32 v;
    if (V.mode >= 4 && V.mode <= 6 && ch >= 128 && h == 8) { v = m32(0x1f * 4); ch -= 128; }
    else v = m32(0x43 * 4);
    u32 a = lin(v >> 16, v & 0xffff);
    if (!v) { memcpy(out, (h == 8 ? font8 : h == 14 ? font14 : font16) + ch * (h == 8 || h == 14 ? h : 16), std::min(h, 16)); return; }
    gread(a + ch * h, out, h);
}

static inline u32 tcell(int page, int x, int y) { return (pageoff(page) / 2 + y * cols() + x) & 0x3fff; }

static void put_ch(int page, int x, int y, u8 ch, u8 at, bool setattr) {
    if (V.kind == K_TEXT) {
        u32 c = tcell(page, x, y);
        plane(0, c) = ch;
        if (setattr) plane(1, c) = at;
        V.dirty = true;
        return;
    }
    if (x >= cols() || y >= rows()) return;
    int h = chh();
    u8 g[32] = {};
    glyph(ch, g, h);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < 8; i++) {
            bool on = g[j] & (0x80 >> i);
            if (V.kind == K_256 || V.kind == K_SVGA) put_px(page, x * 8 + i, y * h + j, on ? at : 0);
            else if (at & 0x80) { if (on) put_px(page, x * 8 + i, y * h + j, at); }
            else put_px(page, x * 8 + i, y * h + j, on ? at : 0);
        }
}

static u16 get_ch(int page, int x, int y) {
    if (V.kind == K_TEXT) { u32 c = tcell(page, x, y); return plane(0, c) | plane(1, c) << 8; }
    int h = chh();
    u8 g[32] = {}, t[32] = {};
    for (int j = 0; j < h; j++)
        for (int i = 0; i < 8; i++) if (get_px(page, x * 8 + i, y * h + j)) g[j] |= 0x80 >> i;
    for (int c = 0; c < 256; c++) {
        glyph(c, t, h);
        if (!memcmp(g, t, h)) return c;
    }
    return 0;
}

static void scroll(int n, int x0, int y0, int x1, int y1, u8 at) {  // n > 0 up, n < 0 down, 0 clear
    int C_ = cols(), R = rows(), page = curpage();
    x1 = std::min(x1, C_ - 1); y1 = std::min(y1, R - 1);
    if (x0 > x1 || y0 > y1) return;
    int hgt = y1 - y0 + 1;
    if (n >= hgt || -n >= hgt) n = 0;
    V.dirty = true;
    for (int k = 0; k < hgt; k++) {
        int y = n >= 0 ? y0 + k : y1 - k;
        int sy = y + n;
        bool fill = n == 0 || sy < y0 || sy > y1;
        if (V.kind == K_TEXT) {
            for (int x = x0; x <= x1; x++) {
                u32 d = tcell(page, x, y);
                if (fill) { plane(0, d) = ' '; plane(1, d) = at; }
                else { u32 s = tcell(page, x, sy); plane(0, d) = plane(0, s); plane(1, d) = plane(1, s); }
            }
            continue;
        }
        int h = chh();
        for (int j = 0; j < h; j++) {
            int dy = y * h + j, fy = sy * h + j;
            switch (V.kind) {
            case K_CGA4:
                for (int b = x0 * 2; b < x1 * 2 + 2; b++) cga_byte(cga_off(b, dy)) = fill ? at : cga_byte(cga_off(b, fy));
                break;
            case K_PLANAR: {
                u32 v = 0;
                for (int p = 0; p < 4; p++) if (at >> p & 1) v |= 0xffu << (p * 8);
                if (V.mode == 6) v = at * 0x01010101u;
                u32 d = V.mode == 6 ? cga_off(0, dy) : pageoff(page) + dy * C_;
                u32 s = V.mode == 6 ? cga_off(0, fy) : pageoff(page) + fy * C_;
                for (int b = x0; b <= x1; b++) vram[(d + b) & 0xffff] = fill ? v : vram[(s + b) & 0xffff];
                break;
            }
            case K_256: {
                u8* d = vb() + ((dy * 320 + x0 * 8) & 0xffff);
                int w = (x1 - x0 + 1) * 8;
                if (fill) memset(d, at, w); else memcpy(d, vb() + ((fy * 320 + x0 * 8) & 0xffff), w);
                break;
            }
            case K_SVGA:
                if (V.sv.bpp == 8 && dy < V.sv.h) {
                    u8* d = svmem + dy * V.sv.pitch + x0 * 8;
                    int w = (x1 - x0 + 1) * 8;
                    if (fill) memset(d, at, w); else memcpy(d, svmem + fy * V.sv.pitch + x0 * 8, w);
                }
                break;
            }
        }
    }
}

static void teletype(int page, int& x, int& y, u8 ch, u8 at, bool setattr) {
    switch (ch) {
    case 7: break;
    case 8: if (x > 0) x--; break;
    case 10: y++; break;
    case 13: x = 0; break;
    default:
        put_ch(page, x, y, ch, at, setattr);
        if (++x >= cols()) { x = 0; y++; }
    }
    if (y >= rows()) {
        y = rows() - 1;
        u8 fill = V.kind == K_TEXT ? plane(1, tcell(page, x, y)) : 0;
        scroll(1, 0, 0, cols() - 1, rows() - 1, fill);
    }
}

// ------------------------------------------------------------------ state save/restore
struct HwSave { u8 misc, feat, seqi, gci, cri, aci, flip, cgam, cgac, legacy; u8 seq[8], gc[16], cr[32], ac[32], cga_cr[32]; u32 latch; };
struct BdaSave { u8 a[0x1e], b[6], mode, kind, dcc, pad; u32 i1f, i43; };
struct DacSave { u8 w, r, mask, state, bits, pad[3]; u8 dac[768]; };

int state_xfer(int cmd, int what, u32 addr) {
    u32 off = 0;
    auto xfer = [&](void* p, u32 n, auto get, auto set) {
        if (cmd == 1) { get(); gwrite(addr + off, p, n); }
        else if (cmd == 2) { gread(addr + off, p, n); set(); }
        off += n;
    };
    if (what & 1) {
        HwSave s{};
        xfer(&s, sizeof s, [&] {
            s.misc = V.misc; s.feat = V.feat; s.seqi = V.seqi; s.gci = V.gci; s.cri = V.cri; s.aci = V.aci; s.flip = V.acflip;
            s.cgam = V.cga_mode; s.cgac = V.cga_color; s.legacy = V.cga_legacy; s.latch = V.latch;
            memcpy(s.seq, V.seq, 8); memcpy(s.gc, V.gc, 16); memcpy(s.cr, V.cr, 32); memcpy(s.ac, V.ac, 32); memcpy(s.cga_cr, V.cga_cr, 32);
        }, [&] {
            V.misc = s.misc; V.feat = s.feat; V.seqi = s.seqi; V.gci = s.gci; V.cri = s.cri; V.aci = s.aci; V.acflip = s.flip;
            V.cga_mode = s.cgam; V.cga_color = s.cgac; V.cga_legacy = s.legacy; V.latch = s.latch;
            memcpy(V.seq, s.seq, 8); memcpy(V.gc, s.gc, 16); memcpy(V.cr, s.cr, 32); memcpy(V.ac, s.ac, 32); memcpy(V.cga_cr, s.cga_cr, 32);
        });
    }
    if (what & 2) {
        BdaSave s{};
        xfer(&s, sizeof s, [&] {
            memcpy(s.a, P(0x449), 0x1e); memcpy(s.b, P(0x484), 6);
            s.mode = V.mode; s.kind = V.kind; s.dcc = V.dcc; s.i1f = m32(0x7c); s.i43 = m32(0x10c);
        }, [&] {
            memcpy(P(0x449), s.a, 0x1e); memcpy(P(0x484), s.b, 6);
            V.mode = s.mode; V.kind = s.kind; V.dcc = s.dcc; s32w(0x7c, s.i1f); s32w(0x10c, s.i43);
        });
    }
    if (what & 4) {
        DacSave s{};
        xfer(&s, sizeof s, [&] {
            s.w = V.dacw; s.r = V.dacr; s.mask = V.dacmask; s.state = V.dacstate; s.bits = V.dacbits; memcpy(s.dac, V.dac, 768);
        }, [&] {
            V.dacw = s.w; V.dacr = s.r; V.dacmask = s.mask; V.dacstate = s.state; V.dacbits = s.bits == 8 ? 8 : 6;
            V.dacwc = V.dacrc = 0; memcpy(V.dac, s.dac, 768);
        });
    }
    if (what & 8) {
        Svga s;
        xfer(&s, sizeof s, [&] { s = V.sv; }, [&] {
            if (s.on) { vbe_mem(); if (!svmem || s.w <= 0 || s.h <= 0 || s.w > 4096 || s.h > 4096 || !s.pitch) s = Svga{}; }
            V.sv = s;
        });
    }
    if (cmd == 2) { update_access(); update_geo(); set_start((V.cr[0x0c] << 8) | V.cr[0x0d]); }
    return off;
}

// ------------------------------------------------------------------ ROM
void bios_init() {
    memset(P(ROM_BASE), 0, 0x100);
    memset(P(ROM_STATIC), 0, 0xA00);
    s8w(ROM_BASE, 0x55); s8w(ROM_BASE + 1, 0xaa); s8w(ROM_BASE + 2, 0x40);
    s8w(ROM_BASE + 3, 0xcb);  // retf
    memcpy(P(ROM_BASE + 0x1e), "IBM COMPATIBLE", 14);
    const char* id = "w98 VGA BIOS 01/01/98";
    memcpy(P(ROM_BASE + 0x40), id, strlen(id));
    memcpy(P(ROM_F16), font16, 4096);
    memcpy(P(ROM_F14), font14, 256 * 14);
    memcpy(P(ROM_F8), font8, 2048);
    s8w(ROM_FALT, 0);
    // The classic location of the 8x8 font, if the system ROM left it free.
    bool free_ = true;
    for (int i = 0; i < 1024 && free_; i++) { u8 b = m8(0xFFA6E + i); if (b != 0 && b != 0xff) free_ = false; }
    if (free_) memcpy(P(0xFFA6E), font8, 1024);

    static const u8 st[16] = {0xff, 0xe0, 0x0f, 0, 0, 0, 0, 0x07, 0x02, 0x08, 0xff, 0x0e, 0, 0, 0x3f, 0};
    memcpy(P(ROM_STATIC), st, 16);
    s32w(ROM_SAVEPTR, farptr(ROM_PARAMS));
    static const u8 pm[29] = {0,1,2,3,4,5,6,7,7,7,7,7,7,0x0d,0x0e,0x0f,0x10,0x0f,0x10,0,1,2,3,0,3,7,0x11,0x12,0x13};
    for (int i = 0; i < 29; i++) {
        const ModeDef* d = find_mode(pm[i]);
        u32 a = ROM_PARAMS + i * 64;
        s8w(a, d->cols); s8w(a + 1, d->rows - 1); s8w(a + 2, d->ch); s16w(a + 3, d->pagesz);
        memcpy(P(a + 5), d->seq, 4); s8w(a + 9, d->misc);
        memcpy(P(a + 10), d->cr, 25); memcpy(P(a + 35), d->ac, 20); memcpy(P(a + 55), d->gc, 9);
    }
    // 6845 parameter table behind int 1Dh.
    static const u8 c6845[88] = {
        0x38,0x28,0x2d,0x0a,0x1f,0x06,0x19,0x1c,0x02,0x07,0x06,0x07,0,0,0,0,
        0x71,0x50,0x5a,0x0a,0x1f,0x06,0x19,0x1c,0x02,0x07,0x06,0x07,0,0,0,0,
        0x38,0x28,0x2d,0x0a,0x7f,0x06,0x64,0x70,0x02,0x01,0x06,0x07,0,0,0,0,
        0x61,0x50,0x52,0x0f,0x19,0x06,0x19,0x19,0x02,0x0d,0x0b,0x0c,0,0,0,0,
        0x00,0x08,0x00,0x10,0x00,0x40,0x00,0x40, 40,40,80,80,40,40,80,80, 0x2c,0x28,0x2d,0x29,0x2a,0x2e,0x1e,0x29};
    if (m32(0x1d * 4) == 0xf000f0a4) memcpy(P(0xff0a4), c6845, sizeof c6845);
    s32w(0x4a8, farptr(ROM_SAVEPTR));
    s8w(0x487, 0x60); s8w(0x488, 0xf9); s8w(0x489, 0x51); s8w(0x48a, 0x08);
    V.dcc = 8;
    set_mode(3, true);
}

// ------------------------------------------------------------------ services
static void palette_fn() {
    switch (C.al()) {
    case 0x00: if (C.bl() <= 0x14) ac_w(C.bl(), C.bh()); break;
    case 0x01: ac_w(0x11, C.bh()); break;
    case 0x02: { u8 t[17]; gread(gptr_(ES, EDX), t, 17); for (int i = 0; i < 16; i++) ac_w(i, t[i]); ac_w(0x11, t[16]); break; }
    case 0x03:
        ac_w(0x10, (V.ac[0x10] & ~8) | (C.bl() & 1 ? 8 : 0));
        s8w(0x465, (m8(0x465) & ~0x20) | (C.bl() & 1 ? 0x20 : 0));
        break;
    case 0x07: if (C.bl() <= 0x14) C.h(EBX, V.ac[C.bl()]); break;
    case 0x08: C.h(EBX, V.ac[0x11]); break;
    case 0x09: { u8 t[17]; memcpy(t, V.ac, 16); t[16] = V.ac[0x11]; gwrite(gptr_(ES, EDX), t, 17); break; }
    case 0x10: dac_set(C.bl(), C.dh(), C.ch(), C.cl()); break;
    case 0x12: {
        u32 a = gptr_(ES, EDX); int n = std::min<int>(C.cx(), 256);
        for (int i = 0; i < n; i++, a += 3) dac_set(C.bx() + i, g8(a), g8(a + 1), g8(a + 2));
        break;
    }
    case 0x13:
        if (!(C.bl() & 1)) ac_w(0x10, (V.ac[0x10] & 0x7f) | (C.bh() & 1) << 7);
        else ac_w(0x14, (V.ac[0x10] & 0x80 ? C.bh() : C.bh() << 2) & 15);
        break;
    case 0x15: { u8* c = V.dac[C.bl()]; C.h(EDX, c[0]); C.w(ECX, c[1] << 8 | c[2]); break; }
    case 0x17: {
        u32 a = gptr_(ES, EDX); int n = std::min<int>(C.cx(), 256);
        for (int i = 0; i < n; i++, a += 3) gwrite(a, V.dac[(C.bx() + i) & 255], 3);
        break;
    }
    case 0x18: V.dacmask = C.bl(); V.paldirty = V.dirty = true; break;
    case 0x19: C.l(EBX, V.dacmask); break;
    case 0x1a: {
        bool m = V.ac[0x10] & 0x80;
        C.w(EBX, (m ? 1 : 0) | ((m ? V.ac[0x14] & 15 : (V.ac[0x14] & 15) >> 2) << 8));
        break;
    }
    case 0x1b: grey_sum(C.bx(), std::min<int>(C.cx(), 256)); break;
    }
}

static void set_text_height(int h) {
    if (V.kind != K_TEXT || h < 1) return;
    V.cr[9] = (V.cr[9] & 0xe0) | ((h - 1) & 0x1f);
    int lines = vdisp_lines() / (V.cr[9] & 0x80 ? 2 : 1);
    int r = std::max(1, lines / h);
    if (lines == 350 && h == 8) r = 43;
    s8w(0x484, r - 1); s16w(0x485, h);
    s16w(0x44c, (cols() * r * 2 + 0xff) & ~0xff);
    if (V.mode == 7) V.cr[0x14] = h - 1;
    set_cursor_shape(h <= 8 ? 0x0607 : ((h - 3) << 8 | (h - 2)));
    if (h <= 8) { V.cr[0x0a] = 6; V.cr[0x0b] = 7; }
    update_geo();
}

static void gfx_font(u32 ptr, int h) {
    s32w(0x43 * 4, ptr);
    int r = C.bl() == 0 ? C.dl() : C.bl() == 1 ? 14 : C.bl() == 3 ? 43 : 25;
    if (!r) r = 25;
    s8w(0x484, r - 1); s16w(0x485, h);
}

static void font_fn() {
    u8 f = C.al();
    u32 user = u32(C.s[ES].sel) << 16 | C.bp();
    int h = 0;
    switch (f) {
    case 0x00: case 0x10: {
        h = C.bh();
        int n = std::min<int>(C.cx(), 256);
        if (h > 32 || !h) return;
        std::vector<u8> b(n * h);
        gread(gptr_(ES, EBP), b.data(), b.size());
        load_font(b.data(), n, C.dx(), C.bl(), h);
        break;
    }
    case 0x01: case 0x11: h = 14; load_font(font14, 256, 0, C.bl(), 14); break;
    case 0x02: case 0x12: h = 8; load_font(font8, 256, 0, C.bl(), 8); break;
    case 0x04: case 0x14: h = 16; load_font(font16, 256, 0, C.bl(), 16); break;
    case 0x03: seq_w(3, C.bl()); return;
    case 0x20: s32w(0x1f * 4, user); return;
    case 0x21: gfx_font(user, C.cl()); return;
    case 0x22: gfx_font(rom_font(14), 14); return;
    case 0x23: gfx_font(rom_font(8), 8); return;
    case 0x24: gfx_font(rom_font(16), 16); return;
    case 0x30: {
        u32 p;
        switch (C.bh()) {
        case 0: p = m32(0x1f * 4); break;
        case 1: p = m32(0x43 * 4); break;
        case 2: p = rom_font(14); break;
        case 3: p = rom_font(8); break;
        case 4: p = farptr(ROM_F8 + 1024); break;
        case 6: p = rom_font(16); break;
        case 5: case 7: p = farptr(ROM_FALT); break;
        default: return;
        }
        gset_es(p >> 16); C.w(EBP, p & 0xffff);
        C.w(ECX, m16(0x485)); C.l(EDX, m8(0x484));
        return;
    }
    default: return;
    }
    if (f & 0x10) set_text_height(h);
}

static void alt_fn() {
    u8 ctl = m8(0x489);
    switch (C.bl()) {
    case 0x10: C.w(EBX, (V.misc & 1 ? 0 : 0x100) | 3); C.w(ECX, m8(0x488) & 15); return;
    case 0x20: return;
    case 0x30:
        switch (C.al()) {
        case 0: ctl = (ctl & ~0x10) | 0x80; s8w(0x488, 0xf8); break;
        case 1: ctl &= ~0x90; s8w(0x488, 0xf9); break;
        case 2: ctl = (ctl & ~0x80) | 0x10; s8w(0x488, 0xf9); break;
        default: return;
        }
        s8w(0x489, ctl); break;
    case 0x31: s8w(0x489, (ctl & ~8) | (C.al() & 1) << 3); break;
    case 0x32: V.misc = (V.misc & ~2) | (C.al() & 1 ? 0 : 2); update_access(); break;
    case 0x33: s8w(0x489, (ctl & ~2) | (C.al() & 1 ? 0 : 2)); break;
    case 0x34: s8w(0x487, (m8(0x487) & ~1) | (C.al() & 1)); break;
    case 0x35: break;
    case 0x36: seq_w(1, (V.seq[1] & ~0x20) | (C.al() & 1 ? 0x20 : 0)); break;
    default: return;
    }
    C.l(EAX, 0x12);
}

static void state_info() {
    u8 b[64] = {};
    u32 p = farptr(ROM_STATIC);
    memcpy(b, &p, 4);
    memcpy(b + 4, P(0x449), 0x1e);
    b[0x22] = m8(0x484) + 1; b[0x23] = m8(0x485); b[0x24] = m8(0x486);
    b[0x25] = V.dcc;
    int colors = 16, pages = 8;
    switch (V.mode) {
    case 4: case 5: colors = 4; pages = 1; break;
    case 6: case 0x11: colors = 2; pages = 1; break;
    case 7: colors = 0; break;
    case 0x0e: colors = 16; pages = 4; break;
    case 0x0f: colors = 0; pages = 2; break;
    case 0x10: pages = 2; break;
    case 0x12: case 0x6a: pages = 1; break;
    case 0x13: colors = 256; pages = 1; break;
    }
    b[0x27] = colors; b[0x28] = colors >> 8; b[0x29] = pages;
    int l = vdisp_lines();
    b[0x2a] = (l == 400 && V.cr[9] & 0x80) || (V.mode == 0x13) ? 0 : l == 350 ? 1 : l == 400 ? 2 : 3;
    b[0x2b] = ((V.seq[3] >> 2) & 3) | ((V.seq[3] >> 3) & 4);
    b[0x2c] = (V.seq[3] & 3) | ((V.seq[3] >> 2) & 4);
    u8 ctl = m8(0x489);
    b[0x2d] = 1 | (ctl & 2) | (V.misc & 1 ? 0 : 4) | (ctl & 8) | (m8(0x487) & 1 ? 0 : 0x10) | (V.ac[0x10] & 8 ? 0x20 : 0);
    b[0x31] = 3;
    gwrite(gptr_(ES, EDI), b, 64);
    C.l(EAX, 0x1b);
}

}  // namespace dos::vga

namespace dos {
using namespace vga;

void vga_int10() {
    u8 ah = C.ah();
    if (trace_level() && ah != 0x0e && ah != 0x02 && ah != 0x03 && ah != 0x09 && ah != 0x0c)
        logf("vga: int10 ax=%04x bx=%04x cx=%04x dx=%04x", C.ax(), C.bx(), C.cx(), C.dx());
    int page = C.bh() & 7;
    switch (ah) {
    case 0x00: {
        int m = C.al() & 0x7f;
        if (set_mode(m, !(C.al() & 0x80))) C.l(EAX, m > 7 ? 0x20 : m == 6 ? 0x3f : 0x30);
        else if (trace_level() || g_verbose) logf("vga: unsupported mode %02x", m);
        break;
    }
    case 0x01: set_cursor_shape(C.cx()); break;
    case 0x02: set_cursor(page, C.dl(), C.dh()); break;
    case 0x03: C.w(ECX, m16(0x460)); C.w(EDX, m16(0x450 + page * 2)); break;
    case 0x04: C.w(EAX, 0); C.w(EBX, 0); C.w(ECX, 0); C.w(EDX, 0); break;
    case 0x05: {
        int p = C.al() & 7;
        u32 o = pageoff(p);
        s8w(0x462, p); s16w(0x44e, o);
        set_start(V.kind == K_TEXT ? o / 2 : o);
        set_cursor(p, m8(0x450 + p * 2), m8(0x451 + p * 2));
        break;
    }
    case 0x06: scroll(C.al(), C.cl(), C.ch(), C.dl(), C.dh(), C.bh()); break;
    case 0x07: scroll(-int(C.al()), C.cl(), C.ch(), C.dl(), C.dh(), C.bh()); break;
    case 0x08: C.w(EAX, get_ch(page, m8(0x450 + page * 2), m8(0x451 + page * 2))); break;
    case 0x09: case 0x0a: {
        int x = m8(0x450 + page * 2), y = m8(0x451 + page * 2);
        for (int i = C.cx(); i > 0; i--) {
            if (V.kind == K_TEXT) {
                u32 c = tcell(page, x++, y);
                plane(0, c) = C.al();
                if (ah == 9) plane(1, c) = C.bl();
                V.dirty = true;
            } else {
                put_ch(page, x, y, C.al(), C.bl(), true);
                if (++x >= cols()) { x = 0; if (++y >= rows()) break; }
            }
        }
        break;
    }
    case 0x0b: {
        u8 c = m8(0x466);
        if (C.bh() == 0) c = (c & 0xe0) | (C.bl() & 0x1f);
        else c = (c & ~0x20) | (C.bl() & 1) << 5;
        s8w(0x466, c); V.cga_color = c;
        if (V.mode <= 6) cga_apply_color();
        else if (C.bh() == 0 && V.kind == K_PLANAR) ac_w(0, (c & 7) | ((c & 8) << 1));
        break;
    }
    case 0x0c: put_px(page, C.cx(), C.dx(), C.al()); break;
    case 0x0d: C.l(EAX, get_px(page, C.cx(), C.dx())); break;
    case 0x0e: {
        page = curpage();
        int x = m8(0x450 + page * 2), y = m8(0x451 + page * 2);
        teletype(page, x, y, C.al(), C.bl(), false);
        set_cursor(page, x, y);
        break;
    }
    case 0x0f:
        C.w(EAX, (m8(0x449) | (m8(0x487) & 0x80)) | (m8(0x44a) << 8));
        C.h(EBX, m8(0x462));
        break;
    case 0x10: palette_fn(); break;
    case 0x11: font_fn(); break;
    case 0x12: alt_fn(); break;
    case 0x13: {
        int x = C.dl(), y = C.dh();
        u32 a = gptr_(ES, EBP);
        u8 at = C.bl();
        for (int i = C.cx(); i > 0; i--) {
            u8 ch = g8(a++);
            if (C.al() & 2) at = g8(a++);
            teletype(page, x, y, ch, at, true);
        }
        if (C.al() & 1) set_cursor(page, x, y);
        break;
    }
    case 0x1a:
        if (C.al() == 0) { C.l(EAX, 0x1a); C.w(EBX, V.dcc); }
        else if (C.al() == 1) { V.dcc = C.bl(); s8w(0x48a, V.dcc); C.l(EAX, 0x1a); }
        break;
    case 0x1b: if (C.bx() == 0) state_info(); break;
    case 0x1c: {
        int what = C.cx();
        if (what & ~7 || C.al() > 2) break;
        int n = state_xfer(C.al(), what, gptr_(ES, EBX));
        if (C.al() == 0) C.w(EBX, (n + 63) / 64);
        C.l(EAX, 0x1c);
        break;
    }
    case 0x4f: vbe_call(); break;
    }
}

}  // namespace dos

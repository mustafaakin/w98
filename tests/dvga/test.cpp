// Standalone tests for src/dos/dvga*.
#include "dos/dvga.h"
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

using namespace dos;
using namespace dos::vga;

// ---------------- stubs ----------------
u64 g_frames;
bool g_verbose;
int g_screen_w = 640, g_screen_h = 480;
static std::vector<u32> shot;
static int shot_w, shot_h;
void set_screen(int w, int h) { g_screen_w = w; g_screen_h = h; }
void host_present(const u32* p, int w, int h) { shot.assign(p, p + w * h); shot_w = w; shot_h = h; }
void logf(const char* f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); }

namespace dos {
u8* RAM; u32 RAM_SIZE = 32 << 20;
DCpu C;
static u64 T = 1000000000;
static std::function<u32(u16, int)> IN[65536];
static std::function<void(u16, u32, int)> OUT[65536];
static std::vector<std::function<void()>> CB;
static MouseCursor MC;
static u32 lfb;
u64 emu_ns() { return T; }
void emu_idle(u64 n) { T += n; }
u32 sched(u64, std::function<void()>) { return 0; }
u32 mach_lfb(u32) { return lfb; }
u32 ext_alloc(u32) { return 0; }
u32 ext_largest() { return 0; }
MouseCursor mouse_cursor() { return MC; }
void cpu_frame_stat(const u32*, int) {}
void io_reg(u16 p, u16 n, std::function<u32(u16, int)> i, std::function<void(u16, u32, int)> o) { for (int k = 0; k < n; k++) { IN[p + k] = i; OUT[p + k] = o; } }
u32 io_in(u16 p, int n) { return IN[p](p, n); }
void io_out(u16 p, u32 v, int n) { OUT[p](p, v, n); }
u16 cb_new(const char*, std::function<void()> f) { CB.push_back(f); return CB.size() - 1; }
u32 cb_code(u32 a, u16 id) { RAM[a] = 0x0f; RAM[a + 1] = 0xff; s16w(a + 2, id); return a + 4; }
void cpu_set_real_seg(int s, u16 v) { C.s[s].sel = v; C.s[s].base = u32(v) << 4; }
static bool isv(u32 a) { return a - 0xA0000 < 0x20000; }
u8 cpu_rd8(u32 a) { return isv(a) ? vga_rd(a, 1) : m8(a); }
u16 cpu_rd16(u32 a) { return isv(a) ? vga_rd(a, 2) : m16(a); }
u32 cpu_rd32(u32 a) { return isv(a) ? vga_rd(a, 4) : m32(a); }
void cpu_wr8(u32 a, u8 v) { if (isv(a)) vga_wr(a, v, 1); else s8w(a, v); }
void cpu_wr16(u32 a, u16 v) { if (isv(a)) vga_wr(a, v, 2); else s16w(a, v); }
void cpu_wr32(u32 a, u32 v) { if (isv(a)) vga_wr(a, v, 4); else s32w(a, v); }
}

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { checks++; long long a_ = (a), b_ = (b); if (a_ != b_) { fails++; printf("FAIL %s:%d: %s = %llx, want %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static std::string outdir;
static void bios(u16 ax, u16 bx = 0, u16 cx = 0, u16 dx = 0) { C.r[EAX] = ax; C.r[EBX] = bx; C.r[ECX] = cx; C.r[EDX] = dx; vga_int10(); }
static void mode(int m) { bios(m); }
static void seq(int i, int v) { io_out(0x3c4, i | v << 8, 2); }
static void gc(int i, int v) { io_out(0x3ce, i | v << 8, 2); }
static void cr(int i, int v) { io_out(0x3d4, i | v << 8, 2); }
static void ac(int i, int v) { io_in(0x3da, 1); io_out(0x3c0, i, 1); io_out(0x3c0, v, 1); io_out(0x3c0, 0x20, 1); }
static void W(u32 o, u32 v, int n = 1) { vga_wr(0xA0000 + o, v, n); }
static u32 R(u32 o, int n = 1) { return vga_rd(0xA0000 + o, n); }
static void frame() { T += 40000000; u64 f = g_frames; vga_frame(); EQ(g_frames, f + 1); CHECK(shot_w * 3 == shot_h * 4); }
static u32 px(int x, int y) { return native_frame()[y * g_screen_w + x] & 0xffffff; }
static void save(const char* n) { save_png(outdir + "/" + n + ".png", shot.data(), shot_w, shot_h); }
static void puts_(const char* s, int c = 7) { while (*s) bios(0x0e00 | u8(*s++), c); }
static void es(u16 seg, u16 off = 0) { cpu_set_real_seg(ES, seg); C.r[EDI] = C.r[EBP] = off; }

static const u32 EGA[16] = {0x000000, 0x0000aa, 0x00aa00, 0x00aaaa, 0xaa0000, 0xaa00aa, 0xaa5500, 0xaaaaaa,
                            0x555555, 0x5555ff, 0x55ff55, 0x55ffff, 0xff5555, 0xff55ff, 0xffff55, 0xffffff};

static void t_text() {
    mode(3);
    bios(0x0f00); EQ(C.ax(), 0x5003);
    bios(0x0100, 0, 0x2000);
    puts_("Hello\r\nWorld");
    EQ(vga_rd(0xB8000, 2), 0x0748);
    EQ(vga_rd(0xB8000 + 160, 1), 'W');
    bios(0x0300); EQ(C.dx(), 0x0105);
    bios(0x0200, 0, 0, 0x0001); bios(0x0800); EQ(C.ax(), 0x0765);
    bios(0x0601, 0x1f00, 0, 0x184f);
    EQ(vga_rd(0xB8000, 1), 'W'); EQ(vga_rd(0xB8000 + 24 * 160, 2), 0x1f20);
    bios(0x0701, 0x0700, 0, 0x184f); EQ(vga_rd(0xB8000 + 160, 1), 'W');
    // glyph rendering
    mode(3); bios(0x0100, 0, 0x2000);
    vga_wr(0xB8000, 0x1e41, 2);
    frame(); EQ(g_screen_w, 640); EQ(g_screen_h, 400);
    for (int y = 0; y < 16; y++) for (int x = 0; x < 8; x++) EQ(px(x, y), font16['A' * 16 + y] & (0x80 >> x) ? EGA[14] : EGA[1]);
    // pages
    bios(0x0501); puts_("Z"); EQ(vga_rd(0xB9000, 1), 'Z');
    frame(); EQ(px(0, 0), 0);
    bios(0x0500);
    // font info and 50 lines
    bios(0x1130, 0x0600); EQ(C.cx(), 16); EQ(C.dl(), 24);
    EQ(m8(lin(C.s[ES].sel, C.bp()) + 'A' * 16 + 5), font16['A' * 16 + 5]);
    bios(0x1112); EQ(m8(0x484), 49);
    bios(0x1114); EQ(m8(0x484), 24);
    // user font
    es(0x2000); memset(P(0x20000), 0xff, 16);
    bios(0x1100, 0x1000, 1, 'A');
    vga_wr(0xB8000, 0x0f41, 2); frame(); EQ(px(0, 0), 0xffffff);
    // text mouse cursor
    MC = {true, 80, 16, 640, 200, 0, 0, true, 0x77ff, 0x7700, nullptr};
    frame(); EQ(px(80, 32), EGA[7]);
    MC = {};
    // sample
    mode(3); bios(0x0100, 0, 0x2000);
    for (int i = 0; i < 256; i++) vga_wr(0xB8000 + ((i / 32 + 2) * 80 + i % 32 * 2 + 4) * 2, (i % 15 + 1) << 8 | i, 2);
    for (int i = 0; i < 16; i++) { bios(0x0200, 0, 0, 12 << 8 | i * 5); bios(0x09db, i, 5); }
    bios(0x0200, 0, 0, 14 << 8);
    puts_("\xc9\xcd\xcd\xcd\xcd\xbb\r\n\xba    \xba The quick brown fox jumps over the lazy dog 0123456789\r\n\xc8\xcd\xcd\xcd\xcd\xbc");
    frame(); save("text");
    mode(1); frame(); EQ(g_screen_w, 320); EQ(g_screen_h, 400);
}

static void t_cga() {
    mode(4);
    vga_wr(0xB8000, 0x1b, 1); vga_wr(0xBA000, 0xff, 1); vga_wr(0xB8050, 0x40, 1);
    frame(); EQ(g_screen_w, 320); EQ(g_screen_h, 200);
    EQ(px(0, 0), 0); EQ(px(1, 0), EGA[11]); EQ(px(2, 0), EGA[13]); EQ(px(3, 0), EGA[15]);
    EQ(px(0, 1), EGA[15]); EQ(px(0, 2), EGA[11]);
    bios(0x0b00, 0x0100); frame(); EQ(px(1, 0), EGA[10]); EQ(px(2, 0), EGA[12]); EQ(px(3, 0), EGA[14]);
    bios(0x0b00, 0x0001); frame(); EQ(px(0, 0), EGA[1]); EQ(px(1, 0), EGA[2]);
    io_out(0x3d9, 0x30, 1); frame(); EQ(px(1, 0), EGA[11]);
    bios(0x0c02, 0, 100, 51); bios(0x0d00, 0, 100, 51); EQ(C.al(), 2);
    bios(0x0200, 0, 0, 0x0a05); bios(0x0e51, 3); bios(0x0200, 0, 0, 0x0a05); bios(0x0800); EQ(C.al(), 'Q');
    for (int y = 0; y < 200; y++) for (int x = 0; x < 320; x++) bios(0x0c00 | ((x / 20 + y / 20) & 3), 0, x, y);
    bios(0x0200, 0, 0, 0); puts_("CGA mode 4", 3);
    frame(); save("cga4");
    mode(6);
    vga_wr(0xB8000, 0x80, 1); vga_wr(0xBA001, 0x01, 1);
    frame(); EQ(g_screen_w, 640); EQ(g_screen_h, 200);
    EQ(px(0, 0), 0xffffff); EQ(px(1, 0), 0); EQ(px(15, 1), 0xffffff);
}

static void t_planar() {
    struct { int m, w, h; } ms[] = {{0x0d, 320, 200}, {0x0e, 640, 200}, {0x10, 640, 350}, {0x12, 640, 480}};
    for (auto& m : ms) {
        mode(m.m);
        for (int c = 0; c < 16; c++) bios(0x0c00 | c, 0, c * 3, 10);
        frame(); EQ(g_screen_w, m.w); EQ(g_screen_h, m.h);
        for (int c = 0; c < 16; c++) { EQ(px(c * 3, 10), EGA[c]); bios(0x0d00, 0, c * 3, 10); EQ(C.al(), c); }
        bios(0x0c0f, 0, m.w - 1, m.h - 1); frame(); EQ(px(m.w - 1, m.h - 1), 0xffffff);
    }
    mode(0x0d);
    // write mode 0 + map mask
    seq(2, 1); W(0, 0xf0); seq(2, 2); W(0, 0xcc); seq(2, 4); W(0, 0xaa); seq(2, 8); W(0, 0x0f);
    EQ(vram[0], 0x0faaccf0);
    for (int p = 0; p < 4; p++) { gc(4, p); EQ(R(0), (0x0faaccf0u >> p * 8) & 255); }
    // write mode 1
    gc(5, 1); seq(2, 15); R(0); W(1, 0); EQ(vram[1], vram[0]);
    seq(2, 3); W(2, 0x1234, 2); EQ(vram[2], 0xccf0); EQ(vram[3], 0xccf0); seq(2, 15);
    // write mode 2 + bit mask
    gc(5, 2); gc(8, 0x81); R(4); W(4, 5); EQ(vram[4], 0x00810081);
    // write mode 3
    gc(5, 3); gc(8, 0xff); gc(0, 9); R(5); W(5, 0x3c); EQ(vram[5], 0x3c00003c);
    // set/reset, rotate, logic ops
    gc(5, 0); gc(0, 6); gc(1, 15); W(6, 0); EQ(vram[6], 0x00ffff00);
    gc(1, 0); gc(3, 4); W(7, 0x0f); EQ(vram[7], 0xf0f0f0f0);
    gc(3, 0x18); R(7); W(7, 0xff); EQ(vram[7], 0x0f0f0f0f);
    gc(3, 0x08); R(7); W(7, 0x3c); EQ(vram[7], 0x0c0c0c0c);
    gc(3, 0x10); R(7); W(7, 0x01); EQ(vram[7], 0x0d0d0d0d);
    gc(3, 0);
    // read mode 1
    gc(5, 8); gc(2, 1); gc(7, 15); EQ(R(0), 0x10);
    gc(7, 1); EQ(R(0), 0xf0);
    gc(5, 0); gc(7, 15);

    // scrolling, panning, split
    mode(0x0d);
    cr(0x13, 40);  // 640 pixels per line
    auto plot = [](int x, int y, int c) { gc(5, 2); gc(8, 0x80 >> (x & 7)); R(y * 80 + x / 8); W(y * 80 + x / 8, c); };
    plot(0, 0, 4); plot(83, 5, 2); plot(0, 100, 9);
    cr(0x0c, (400 + 10) >> 8); cr(0x0d, (400 + 10) & 0xff);
    frame(); EQ(px(3, 0), EGA[2]);
    ac(0x13, 3); frame(); EQ(px(0, 0), EGA[2]);
    cr(0x18, 199); cr(7, V.cr[7] & ~0x10); cr(9, V.cr[9] & ~0x40);
    ac(0x10, 0x21);
    frame(); EQ(px(0, 100), EGA[4]); EQ(px(0, 0), EGA[2]);
    ac(0x10, 0x01); frame(); EQ(px(0, 100), 0);
    // start address is latched at retrace
    T += V.frame_ns - (T - V.tbase) % V.frame_ns + 1000000;
    vga_frame();
    cr(0x0c, 0); cr(0x0d, 0); ac(0x13, 0);
    T += 1000000; vga_frame(); EQ(px(0, 0), EGA[2]);
    frame(); EQ(px(0, 0), EGA[4]);
    // palette
    bios(0x1000, 0x3f04); frame(); EQ(px(0, 0), 0xffffff);
    // sample
    mode(0x12);
    for (int y = 0; y < 480; y += 1) for (int x = 0; x < 80; x++) { gc(5, 2); gc(8, 0xff); W(y * 80 + x, (x / 5 + y / 60) & 15); }
    gc(5, 0); bios(0x0200, 0, 0, 0x0f14); puts_("EGA/VGA planar 640x480", 15);
    frame(); save("planar");
}

static void t_256() {
    mode(0x13);
    for (int i = 0; i < 64000; i++) W(i, i & 255);
    EQ(R(1000, 4), 0xebeae9e8);
    frame(); EQ(g_screen_w, 320); EQ(g_screen_h, 200);
    EQ(px(4, 0), EGA[4]); EQ(px(32, 0), 0x0000ff);
    io_out(0x3c8, 4, 1); io_out(0x3c9, 63, 1); io_out(0x3c9, 0, 1); io_out(0x3c9, 63, 1);
    EQ(io_in(0x3c8, 1), 5);
    frame(); EQ(px(4, 0), 0xff00ff);
    io_out(0x3c7, 4, 1); EQ(io_in(0x3c7, 1), 3); EQ(io_in(0x3c9, 1), 63); EQ(io_in(0x3c9, 1), 0); EQ(io_in(0x3c9, 1), 63);
    io_out(0x3c6, 0x03, 1); frame(); EQ(px(4, 0), 0);
    mode(0x13);
    for (int y = 0; y < 200; y++) for (int x = 0; x < 320; x++) W(y * 320 + x, (y / 13) * 16 + x / 20);
    frame(); save("mode13");

    // Mode X 320x240
    mode(0x13);
    seq(4, 6); cr(0x14, 0); cr(0x17, 0xe3);
    io_out(0x3c2, 0xe3, 1); cr(0x11, 0x0e);
    static const u16 mx[] = {0x0d06, 0x3e07, 0x4109, 0xea10, 0xac11, 0xdf12, 0x0014, 0xe715, 0x0616, 0xe317};
    for (u16 v : mx) io_out(0x3d4, v, 2);
    seq(2, 15); W(0, 1); EQ(vram[0], 0x01010101);
    seq(2, 4); W(80 * 239 + 79, 2); seq(2, 8); W(80 * 239 + 79, 3);
    frame(); EQ(g_screen_w, 320); EQ(g_screen_h, 240);
    EQ(px(3, 0), EGA[1]); EQ(px(318, 239), EGA[2]); EQ(px(319, 239), EGA[3]);
    CHECK(vga_refresh() > 59 && vga_refresh() < 61);
    gc(4, 2); EQ(R(80 * 239 + 79), 2);
    gc(5, 0x41); seq(2, 15); W(100, 0); EQ(vram[100], 0x03020000);
    gc(5, 0x40);
    gc(5, 0x59); R(100); W(101, 0); EQ(vram[101], 0x03020000);  // odd/even bit alone doesn't change addressing
    gc(5, 0x40);
    // page flip and pan
    u32 pg = 80 * 240; seq(2, 2); W(pg, 5);
    cr(0x0c, pg >> 8); cr(0x0d, pg & 255); ac(0x13, 2);
    frame(); EQ(px(0, 0), EGA[5]);
    // Mode Y: unchain only
    mode(0x13); seq(4, 6); seq(2, 2); W(80, 7);
    frame(); EQ(g_screen_h, 200); EQ(px(1, 1), EGA[7]);
    CHECK(vga_refresh() > 69 && vga_refresh() < 71);
}

static void t_retrace() {
    mode(0x13);
    int rises = 0, prev = 0, hblank = 0, act = 0;
    for (int i = 0; i < 100000; i++) {
        T += 10000;
        int s = io_in(0x3da, 1);
        if ((s & 8) && !(prev & 8)) rises++;
        if (s & 8) CHECK(s & 1);
        (s & 1 ? hblank : act)++;
        prev = s;
    }
    CHECK(rises >= 69 && rises <= 71);
    CHECK(act > hblank && hblank > 10000);
}

static void t_vbe() {
    es(0x3000);
    memcpy(P(0x30000), "VBE2", 4);
    bios(0x4f00); EQ(C.ax(), 0x4f); CHECK(!memcmp(P(0x30000), "VESA", 4)); EQ(m16(0x30004), 0x200);
    u32 l = m32(0x3000e); EQ(m16(lin(l >> 16, l & 0xffff)), 0x100);
    struct { int id, bpp; u32 v, want; } ms[] = {{0x101, 8, 4, 0xaa0000}, {0x110, 15, 0x7c00, 0xff0000}, {0x111, 16, 0x07e0, 0x00ff00}, {0x112, 32, 0x123456, 0x123456}};
    for (auto& m : ms) {
        bios(0x4f01, 0, m.id); EQ(C.ax(), 0x4f);
        EQ(m16(0x30012), 640); EQ(m16(0x30014), 480); EQ(m8(0x30019), m.bpp); CHECK(m8(0x30000) & 0x80);
        u32 pitch = m16(0x30010), fb = m32(0x30028), fn = m32(0x3000c);
        int bp = (m.bpp + 7) / 8;
        bios(0x4f02, m.id); EQ(C.ax(), 0x4f);
        bios(0x4f03); EQ(C.bx(), m.id);
        u32 o = 400 * pitch + 100 * bp;
        bios(0x4f05, 0, 0, o >> 16); EQ(C.ax(), 0x4f);
        W(o & 0xffff, m.v, bp); EQ(R(o & 0xffff, bp), m.v);
        frame(); EQ(g_screen_w, 640); EQ(px(100, 400), m.want);
        C.r[EBX] = 0x100; CB[m16(lin(fn >> 16, fn & 0xffff) + 2)](); EQ(C.dx(), o >> 16);
        bios(0x4f02, m.id | 0x4000); EQ(C.ax(), 0x4f);
        memcpy(P(fb + o), &m.v, bp);
        frame(); EQ(px(100, 400), m.want);
        bios(0x4f07, 0, 0, 100); EQ(C.ax(), 0x4f);
        frame(); EQ(px(100, 300), m.want);
        bios(0x4f07, 1); EQ(C.dx(), 100);
        bios(0x4f06, 0, 1024); EQ(C.bx(), 1024 * bp);
    }
    bios(0x4f02, 0x101);
    bios(0x4f08, 0x0800); EQ(C.bh(), 8);
    s32w(0x30000, 0x00102030); bios(0x4f09, 0, 1, 9); EQ(C.ax(), 0x4f);
    W(0, 9); frame(); EQ(px(0, 0), 0x102030);
    bios(0x4f0a, 0); EQ(C.ax(), 0x4f); CHECK(C.cx() > 8);
    // save / restore
    es(0x4000); bios(0x4f04, 0, 15, 0); CHECK(C.bx() > 0);
    bios(0x4f04, 0, 15, 1); mode(3); bios(0x4f04, 0, 15, 2); EQ(C.ax(), 0x4f);
    frame(); EQ(g_screen_h, 480); EQ(px(0, 0), 0x102030);
    bios(0x4f02, 0x1ff); EQ(C.ax(), 0x14f);
    bios(0x4f02, 0x102); frame(); EQ(g_screen_w, 800); EQ(g_screen_h, 600);
    bios(0x4f02, 3); EQ(m8(0x449), 3);
}

static void t_misc() {
    bios(0x1a00); EQ(C.al(), 0x1a); EQ(C.bl(), 8);
    bios(0x1200, 0x10); EQ(C.bx(), 3);
    es(0x3000); bios(0x1b00); EQ(C.al(), 0x1b); EQ(m8(0x30004), 3);
    strcpy((char*)P(0x30000), "abc"); bios(0x1301, 0x1e, 3, 0x0203); EQ(vga_rd(0xB8000 + (2 * 80 + 5) * 2, 2), 0x1e63);
    bios(0x1c00, 0, 7); EQ(C.al(), 0x1c);
    bios(0x1c01, 0, 7); mode(0x13); bios(0x1c02, 0, 7); EQ(m8(0x449), 3);
    // graphics mouse cursor
    static u16 mk[32]; for (int i = 0; i < 16; i++) { mk[i] = 0x0fff; mk[16 + i] = 0xc000; }
    mode(0x13); MC = {true, 200, 50, 640, 200, 0, 0, false, 0, 0, mk};
    frame(); EQ(px(100, 50), 0xffffff); EQ(px(102, 50), 0);
    MC = {};
    // garbage register values must not crash
    srand(1);
    for (int k = 0; k < 200; k++) {
        mode(k % 3 == 0 ? 3 : k % 3 == 1 ? 0x0d : 0x13);
        cr(0x11, 0);
        for (int i = 0; i < 25; i++) cr(i, rand());
        for (int i = 0; i < 9; i++) gc(i, rand());
        for (int i = 1; i < 5; i++) seq(i, rand());
        ac(0x10, rand()); ac(0x13, rand());
        for (int i = 0; i < 64; i++) { vga_wr(0xA0000 + (rand() & 0x1fffc), rand(), 4); vga_rd(0xA0000 + (rand() & 0x1fffe), 2); }
        T += 40000000; vga_frame();
    }
    mode(3);
}

static void bench() {
    auto tm = [](const char* n, auto f) {
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 200; i++) f();
        double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 200;
        printf("  %-22s %8.1f us\n", n, us);
    };
    auto fr = [] { V.dirty = true; vga_frame(); };
    mode(3); tm("text frame", fr);
    mode(0x0d); tm("ega 320x200 frame", fr);
    tm("ega 8000 writes", [] { seq(2, 1); for (int i = 0; i < 8000; i++) W(i, i); });
    tm("ega 8000 masked", [] { gc(8, 0x55); for (int i = 0; i < 8000; i++) { R(i); W(i, i); } });
    mode(0x12); tm("vga 640x480 frame", fr);
    mode(0x13); tm("mode 13h frame", fr);
    bios(0x4f02, 0x101); tm("vbe 640x480x8 frame", fr);
}

int main(int argc, char** argv) {
    outdir = argc > 1 ? argv[1] : ".";
    RAM = (u8*)calloc(1, RAM_SIZE);
    lfb = 24 << 20;
    vga_init();
    t_text(); t_cga(); t_planar(); t_256(); t_retrace(); t_vbe(); t_misc();
    if (argc > 2) bench();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}

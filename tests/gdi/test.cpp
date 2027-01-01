// Standalone GDI tests with stubbed runtime services.
#include "gdi/gdi.h"
#include "games.h"
#include <cstdarg>
#include <cstdio>
#include <dirent.h>
#include <sys/mman.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)
#define EQ(a, b) do { long long a_ = (u32)(a), b_ = (u32)(b); if (a_ != b_) { fprintf(stderr, "%s:%d: %s = %llx, want %llx\n", __FILE__, __LINE__, #a, a_, b_); fails++; } } while (0)

// ---------------- runtime stubs ----------------
u8* MEM; Config cfg; bool g_verbose; GameDef g_game; u64 g_frames; Module* g_exe;
int g_screen_w = 640, g_screen_h = 480;
static u64 clock_us = 10000000;
u64 now_us() { return clock_us; }
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
void fatal(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); _exit(2); }
std::string lower(std::string s) { for (auto& c : s) c = tolower((u8)c); return s; }

static u32 heap = 0x100000;
static std::map<u32, u32> sizes;
u32 galloc(u32 n) { u32 p = heap; heap += (n + 31) & ~15u; if (heap > 0x30000000) fatal("oom"); sizes[p] = n; memset(MEM + p, 0, n); return p; }
void gfree(u32 p) { if (p && !sizes.erase(p)) fatal("bad free %x", p); }
u32 gstrdup(const std::string& s) { u32 p = galloc(s.size() + 1); strcpy((char*)MEM + p, s.c_str()); return p; }
void gstrcpy(u32 d, const std::string& s, u32 cap) { if (d && cap) { u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0; } }

struct Api { ApiFn fn; int n; std::function<u32(std::vector<u32>)> host; };
static std::vector<Api>& apis() { static std::vector<Api> v; return v; }
static std::map<std::string, u32>& names() { static std::map<std::string, u32> m; return m; }
void api_def(const char*, const char* name, int n, ApiFn fn) {
    if (names().count(name)) fatal("duplicate %s", name);
    apis().push_back({fn, n, nullptr}); names()[name] = TRAP_BASE + 4 * (apis().size() - 1);
}
u32 api_find(const char*, const char* name) { auto it = names().find(name); return it == names().end() ? 0 : it->second; }
static u32 callback(std::function<u32(std::vector<u32>)> f) { apis().push_back({nullptr, 0, f}); return TRAP_BASE + 4 * (apis().size() - 1); }
static int depth;
static u32 invoke(u32 fn, std::vector<u32> args) {
    Api a = apis()[(fn - TRAP_BASE) / 4];
    if (a.host) return a.host(args);
    if (int(args.size()) != a.n) fatal("arg count %zu != %d", args.size(), a.n);
    static u32 stack = galloc(0x10000);
    u32 sp = stack + 0x100 * depth++;
    memset(MEM + sp, 0, 0x100); memcpy(MEM + sp, args.data(), 4 * args.size());
    u32 r = a.fn(Args{nullptr, sp}); depth--; return r;
}
u32 guest_call(u32 fn, std::initializer_list<u32> args) { return invoke(fn, args); }
template <class... T> static u32 A(const char* n, T... v) {
    u32 f = api_find("", n); if (!f) fatal("no api %s", n);
    return invoke(f, std::vector<u32>{(u32)v...});
}
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> f) { ticks.push_back(f); }
static void tick(u64 us = 20000) { clock_us += us; for (auto& f : ticks) f(); }

static std::string hostpath(std::string p) { for (auto& c : p) if (c == '\\') c = '/'; return cfg.root + "/" + p[0] + p.substr(2); }
bool vfs_load(const std::string& p, std::vector<u8>& out) {
    if (p.size() < 3 || p[1] != ':') return false;
    FILE* f = fopen(hostpath(p).c_str(), "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); out.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(out.data(), 1, out.size(), f); fclose(f); return true;
}
std::vector<VEntry> vfs_list(const std::string& d) {
    std::vector<VEntry> v; DIR* dir = opendir(hostpath(d).c_str()); if (!dir) return v;
    while (auto* e = readdir(dir)) if (e->d_name[0] != '.') v.push_back({e->d_name, false, 0, 0});
    closedir(dir); return v;
}
VFile* vfs_open(const std::string&, bool, bool, bool) { return nullptr; }
s64 vfs_write(VFile*, const void*, u32) { return 0; }
void vfs_close(VFile*) {}
u32 res_find(u32, u32, u32, u32*) { return 0; }

static std::vector<u32> frame; static int fw, fh, presents;
void host_present(const u32* p, int w, int h) { frame.assign(p, p + w * h); fw = w; fh = h; presents++; }
static bool fglide; static int fdd;
bool gdi::glide_owns() { return fglide; }
int gdi::ddraw_owns() { return fdd; }

static std::vector<u32> sent;
bool user_client_rect(u32 h, int& x, int& y, int& w, int& hh) {
    if (h == 0x100) { x = 0; y = 0; w = 640; hh = 480; return true; }
    if (h == 0x104) { x = 100; y = 50; w = 200; hh = 100; return true; }
    return false;
}
u32 user_send(u32, u32 m, u32, u32) { sent.push_back(m); return 1; }
void user_validate(u32) {}
bool user_window_rect(u32 h, int& x, int& y, int& w, int& hh) { return user_client_rect(h, x, y, w, hh); }
bool user_ui_active() { return false; }
bool user_fullscreen() { return false; }
void user_painted(u32) {}

// ---------------- helpers ----------------
static u32 S(const char* s) { return gstrdup(s); }
static u32 buf(u32 n = 256) { return galloc(n); }
static u32 ints(std::initializer_list<int> v) { u32 p = buf(4 * v.size() + 16); int i = 0; for (int x : v) w32(p + 4 * i++, x); return p; }
static u32 RC(int l, int t, int r, int b) { return ints({l, t, r, b}); }
static u32 bmi(int w, int h, int bpp, int comp = 0) { u32 p = buf(40 + 1024 + 16); w32(p, 40); w32(p + 4, w); w32(p + 8, h); w16(p + 12, 1); w16(p + 14, bpp); w32(p + 16, comp); return p; }
constexpr u32 RGB(int r, int g, int b) { return r | g << 8 | b << 16; }
constexpr u32 SRCCOPY = 0xcc0020, RED = 0xff, GREEN = 0xff00, BLUE = 0xff0000, WHITE = 0xffffff;
struct Canvas { u32 dc, bmp, bits; int w, h; u32 at(int x, int y) { return r32(bits + 4 * (y * w + x)) & 0xffffff; } };
static Canvas canvas(int w, int h, int bpp = 32) {
    Canvas c{A("CreateCompatibleDC", 0), 0, 0, w, h}; u32 o = buf();
    c.bmp = A("CreateDIBSection", c.dc, bmi(w, -h, bpp), 0, o, 0, 0); c.bits = r32(o);
    A("SelectObject", c.dc, c.bmp); return c;
}
static u32 pix(u32 dc, int x, int y) { return A("GetPixel", dc, x, y); }
static void fill(u32 dc, int l, int t, int r, int b, u32 c) { u32 br = A("CreateSolidBrush", c); A("FillRect", dc, RC(l, t, r, b), br); A("DeleteObject", br); }
static int count(Canvas& c, int l, int t, int r, int b, u32 bg) { int n = 0; for (int y = t; y < b; y++) for (int x = l; x < r; x++) n += c.at(x, y) != bg; return n; }
static u32 font(int h, int w, const char* face, int esc = 0, int it = 0) { return A("CreateFontA", h, 0, esc, esc, w, it, 0, 0, 0, 0, 0, 0, 0, S(face)); }

// ---------------- tests ----------------
static void t_objects() {
    u32 o = buf();
    EQ(A("GetObjectA", A("GetStockObject", 0), 12, o), 12); EQ(r32(o + 4), WHITE);
    EQ(A("GetObjectA", A("GetStockObject", 7), 16, o), 16); EQ(r32(o + 12), 0);
    EQ(A("GetObjectA", A("GetStockObject", 13), 60, o), 60); CHECK(!strcmp(gstr(o + 28), "System"));
    EQ(A("GetObjectA", A("GetStockObject", 15), 2, o), 2); EQ(r16(o), 20);
    u32 p = A("CreatePen", 2, 1, 0x123456); A("GetObjectA", p, 16, o); EQ(r32(o), 2); EQ(r32(o + 12), 0x123456);
    EQ(A("GetObjectType", p), 1);
    u32 b = A("CreateBitmap", 13, 7, 1, 1, 0); EQ(A("GetObjectA", b, 24, o), 24);
    EQ(r32(o + 4), 13); EQ(r32(o + 8), 7); EQ(r32(o + 12), 2); EQ(r16(o + 18), 1); EQ(r32(o + 20), 0);
    u32 d = A("CreateDIBSection", 0, bmi(10, 20, 24), 0, o, 0, 0), bits = r32(o);
    EQ(A("GetObjectA", d, 84, o), 84); EQ(r32(o + 20), bits); EQ(r32(o + 24), 40); EQ(r32(o + 32), 20); EQ(r32(o + 44), 32 * 20);
    u32 f = font(-12, 700, "Arial"); A("GetObjectA", f, 60, o); EQ(r32(o), -12); EQ(r32(o + 16), 700);
    u32 f2 = A("CreateFontIndirectA", o); CHECK(f2); EQ(A("GetObjectType", f2), 6);
    u32 dc = A("CreateCompatibleDC", 0);
    EQ(A("SelectObject", dc, p), A("GetStockObject", 7)); EQ(A("GetCurrentObject", dc, 1), p);
    EQ(A("GetObjectType", dc), 10);
    A("DeleteObject", p); A("DeleteDC", dc);
    CHECK(!A("DeleteObject", p));
}

static void t_dib() {
    // 8bpp bottom-up 4x4: scan line y (from bottom) has value y*4+x.
    u32 h = bmi(4, 4, 8), bits = buf(16);
    for (int i = 0; i < 256; i++) w32(h + 40 + 4 * i, i << 16 | (255 - i) << 8 | 7);
    for (int i = 0; i < 16; i++) w8(bits + i, i);
    auto col = [](int i) { return RGB(i, 255 - i, 7); };
    Canvas c = canvas(32, 32);
    EQ(A("SetDIBitsToDevice", c.dc, 0, 0, 4, 4, 0, 0, 0, 4, bits, h, 0), 4);
    EQ(pix(c.dc, 0, 0), col(12)); EQ(pix(c.dc, 3, 3), col(3));
    // Sub-rectangle measured from the bottom-left.
    fill(c.dc, 0, 0, 32, 32, 0);
    A("SetDIBitsToDevice", c.dc, 10, 10, 2, 2, 1, 1, 0, 4, bits, h, 0);
    EQ(pix(c.dc, 10, 10), col(9)); EQ(pix(c.dc, 11, 11), col(6)); EQ(pix(c.dc, 12, 10), 0);
    // Banded: only scan lines 1..2 supplied.
    fill(c.dc, 0, 0, 32, 32, 0);
    EQ(A("SetDIBitsToDevice", c.dc, 0, 0, 4, 4, 0, 0, 1, 2, bits + 4, h, 0), 2);
    EQ(pix(c.dc, 0, 0), 0); EQ(pix(c.dc, 0, 1), col(8)); EQ(pix(c.dc, 0, 2), col(4)); EQ(pix(c.dc, 0, 3), 0);
    // Stretch.
    fill(c.dc, 0, 0, 32, 32, 0);
    CHECK(A("StretchDIBits", c.dc, 4, 4, 8, 8, 2, 0, 2, 2, bits, h, 0, SRCCOPY));
    EQ(pix(c.dc, 4, 4), col(6)); EQ(pix(c.dc, 7, 7), col(6)); EQ(pix(c.dc, 8, 4), col(7)); EQ(pix(c.dc, 11, 11), col(3)); EQ(pix(c.dc, 12, 12), 0);
    // Top-down.
    w32(h + 8, -4);
    A("SetDIBitsToDevice", c.dc, 0, 0, 4, 4, 0, 0, 0, 4, bits, h, 0);
    EQ(pix(c.dc, 0, 0), col(0)); EQ(pix(c.dc, 0, 3), col(12));
    w32(h + 8, 4);
    // CreateDIBitmap + GetDIBits round trip.
    u32 sdc = A("GetDC", 0), b = A("CreateDIBitmap", sdc, h, 4, bits, h, 0); CHECK(b);
    u32 q = buf(40 + 1024); w32(q, 40);
    CHECK(A("GetDIBits", sdc, b, 0, 4, 0, q, 0)); EQ(r32(q + 4), 4); EQ(r32(q + 8), 4); EQ(r16(q + 14), 32);
    u32 out = buf(64); w32(q + 16, 0);
    EQ(A("GetDIBits", sdc, b, 0, 4, out, q, 0), 4); EQ(r32(out + 4) & 0xffffff, 1 << 16 | 254 << 8 | 7);
    // SetDIBits of a single scan line.
    u32 one = buf(4); memset(MEM + one, 100, 4);
    EQ(A("SetDIBits", sdc, b, 1, 1, one, h, 0), 1);
    u32 m = A("CreateCompatibleDC", sdc); A("SelectObject", m, b);
    EQ(pix(m, 0, 2), col(100)); EQ(pix(m, 0, 3), col(0));
    // All depths through a DIB section.
    for (int bpp : {1, 4, 8, 16, 24, 32}) {
        u32 hh = bmi(9, 5, bpp);
        if (bpp <= 8) for (int i = 0; i < (1 << bpp); i++) w32(hh + 40 + 4 * i, i == 0 ? 0 : i == 1 ? 0xff0000 : 0xffffff);
        u32 o = buf(), s = A("CreateDIBSection", sdc, hh, 0, o, 0, 0); CHECK(s && r32(o));
        A("SelectObject", m, s); A("SetPixel", m, 3, 0, RED);
        EQ(pix(m, 3, 0), RED); EQ(pix(m, 2, 0), 0);
        u32 ddb = A("CreateBitmap", 9, 5, 1, bpp, 0); CHECK(ddb);
        u32 ob = buf(); A("GetObjectA", ddb, 24, ob); EQ(r16(ob + 18), bpp);
        if (bpp == 8) { w32(ob, 0x00ff00); EQ(A("SetDIBColorTable", m, 1, 1, ob), 1); EQ(pix(m, 3, 0), GREEN); w32(ob, 0); A("GetDIBColorTable", m, 1, 1, ob); EQ(r32(ob), 0xff00); }
    }
    // RLE8.
    u32 r = bmi(4, 2, 8, 1); w32(r + 20, 8); w32(r + 44, 0xff); u32 rb = buf(8);
    u8 rle[] = {4, 1, 0, 0, 4, 0, 0, 1}; memcpy(MEM + rb, rle, 8);
    A("StretchDIBits", c.dc, 0, 0, 4, 2, 0, 0, 4, 2, rb, r, 0, SRCCOPY);
    EQ(pix(c.dc, 1, 1), BLUE); EQ(pix(c.dc, 1, 0), 0);
    // Packed DIB loader.
    u32 pk = buf(40 + 1024 + 16); memcpy(MEM + pk, MEM + h, 1064); memcpy(MEM + pk + 1064, MEM + bits, 16);
    u32 lb = gdi_load_dib(pk); int w, hgt; CHECK(gdi_bitmap_size(lb, w, hgt)); EQ(w, 4); EQ(hgt, 4);
    gdi_blit_bitmap(c.dc, 20, 20, lb); EQ(pix(c.dc, 20, 20), col(12));
}

static void t_blt() {
    Canvas s = canvas(4, 4), d = canvas(16, 16);
    const u32 sv = 0x3c5a96, dv = 0x0ff0cc, pv = 0x55aa33;
    A("SelectObject", d.dc, A("CreateSolidBrush", gdi::swap_rb(pv)));
    for (u32 r = 0; r < 256; r++) {
        w32(s.bits, sv); w32(d.bits, dv);
        A("BitBlt", d.dc, 0, 0, 1, 1, s.dc, 0, 0, r << 16);
        u32 want = 0;
        for (int i = 0; i < 24; i++) { int k = ((pv >> i) & 1) << 2 | ((sv >> i) & 1) << 1 | ((dv >> i) & 1); want |= ((r >> k) & 1) << i; }
        EQ(d.at(0, 0), want);
    }
    A("PatBlt", d.dc, 0, 0, 16, 16, 0xff0062); EQ(d.at(5, 5), 0xffffff);
    A("PatBlt", d.dc, 0, 0, 16, 16, 0x550009); EQ(d.at(5, 5), 0);
    // Stretch and mirror.
    w32(s.bits, 0xff0000); w32(s.bits + 4, 0x00ff00);
    A("StretchBlt", d.dc, 0, 0, 8, 8, s.dc, 0, 0, 4, 4, SRCCOPY); EQ(d.at(1, 1), 0xff0000); EQ(d.at(2, 0), 0xff00);
    A("StretchBlt", d.dc, 4, 0, -4, 4, s.dc, 0, 0, 4, 4, SRCCOPY); EQ(d.at(3, 0), 0xff0000);
    // Mono conversions.
    u32 mb = buf(8); w8(mb, 0x80); u32 mono = A("CreateBitmap", 8, 1, 1, 1, mb), m = A("CreateCompatibleDC", 0); A("SelectObject", m, mono);
    A("SetTextColor", d.dc, RED); A("SetBkColor", d.dc, BLUE);
    A("BitBlt", d.dc, 0, 0, 8, 1, m, 0, 0, SRCCOPY); EQ(d.at(0, 0), 0xff); EQ(d.at(1, 0), 0xff0000);
    A("SetBkColor", d.dc, RED); A("BitBlt", m, 0, 0, 8, 1, d.dc, 0, 0, SRCCOPY); A("GetBitmapBits", mono, 2, mb); EQ(r8(mb), 0x7f);
    // MaskBlt and TransparentBlt.
    fill(d.dc, 0, 0, 16, 16, GREEN);
    A("MaskBlt", d.dc, 0, 0, 4, 1, s.dc, 0, 0, mono, 0, 0, 0xaacc0000); EQ(d.at(0, 0), 0xff00); EQ(d.at(1, 0), 0xff00);
    w32(s.bits + 4, 0x123456);
    A("MaskBlt", d.dc, 0, 0, 4, 1, s.dc, 0, 0, mono, 0, 0, 0xaacc0000); EQ(d.at(0, 0), 0xff00); EQ(d.at(1, 0), 0x123456);
    fill(d.dc, 0, 0, 16, 16, BLUE);
    A("TransparentBlt", d.dc, 0, 0, 4, 4, s.dc, 0, 0, 4, 4, RED); EQ(d.at(0, 0), 0xff); EQ(d.at(1, 0), 0x123456);
    // Overlapping self blit.
    A("BitBlt", d.dc, 2, 0, 4, 1, d.dc, 1, 0, SRCCOPY); EQ(d.at(2, 0), 0x123456); EQ(d.at(3, 0), 0);
}

static void t_draw() {
    Canvas c = canvas(64, 64); u32 dc = c.dc;
    fill(dc, 0, 0, 64, 64, WHITE);
    A("SelectObject", dc, A("CreatePen", 0, 1, RED)); A("SelectObject", dc, A("CreateSolidBrush", GREEN));
    A("Rectangle", dc, 2, 2, 12, 12);
    EQ(pix(dc, 2, 2), RED); EQ(pix(dc, 11, 11), RED); EQ(pix(dc, 5, 5), GREEN); EQ(pix(dc, 12, 12), WHITE);
    A("MoveToEx", dc, 20, 20, 0); A("LineTo", dc, 30, 20);
    EQ(pix(dc, 20, 20), RED); EQ(pix(dc, 29, 20), RED); EQ(pix(dc, 30, 20), WHITE);
    A("Ellipse", dc, 20, 30, 60, 60); EQ(pix(dc, 40, 45), GREEN); EQ(pix(dc, 21, 31), WHITE);
    A("Polygon", dc, ints({0, 40, 15, 40, 0, 60}), 3); EQ(pix(dc, 3, 44), GREEN); EQ(pix(dc, 14, 58), WHITE);
    // Clipping, mapping, save/restore.
    u32 o = buf();
    EQ(A("SaveDC", dc), 1);
    A("SetViewportOrgEx", dc, 10, 10, 0); A("IntersectClipRect", dc, 0, 0, 5, 5);
    A("GetClipBox", dc, o); EQ(r32(o), 0); EQ(r32(o + 8), 5);
    fill(dc, -5, -5, 20, 20, BLUE); A("SetViewportOrgEx", dc, 0, 0, 0);
    EQ(pix(dc, 10, 10), BLUE); EQ(pix(dc, 14, 14), BLUE); CHECK(pix(dc, 15, 15) != BLUE); CHECK(pix(dc, 9, 9) != BLUE);
    A("SetMapMode", dc, 8); A("SetWindowExtEx", dc, 100, 100, 0); A("SetViewportExtEx", dc, 200, -200, 0);
    u32 pt = ints({3, 4}); A("LPtoDP", dc, pt, 1); EQ(r32(pt), 6); EQ(r32(pt + 4), -8);
    A("DPtoLP", dc, pt, 1); EQ(r32(pt), 3); EQ(r32(pt + 4), 4);
    CHECK(A("RestoreDC", dc, -1)); EQ(A("GetMapMode", dc), 1);
    A("GetClipBox", dc, o); EQ(r32(o + 8), 64);
    // Regions.
    u32 a = A("CreateRectRgn", 0, 0, 10, 10), b = A("CreateRectRgn", 5, 5, 15, 15), r = A("CreateRectRgn", 0, 0, 0, 0);
    EQ(A("CombineRgn", r, a, b, 1), 2); A("GetRgnBox", r, o); EQ(r32(o), 5); EQ(r32(o + 8), 10);
    EQ(A("CombineRgn", r, a, b, 2), 3); CHECK(A("PtInRegion", r, 12, 12)); CHECK(!A("PtInRegion", r, 12, 2));
    EQ(A("CombineRgn", r, a, b, 4), 3); CHECK(!A("PtInRegion", r, 7, 7)); CHECK(A("PtInRegion", r, 7, 2));
    u32 n = A("GetRegionData", r, 0, 0); u32 rd = buf(n); EQ(A("GetRegionData", r, n, rd), n);
    CHECK(A("EqualRgn", r, A("ExtCreateRegion", 0, n, rd)));
    u32 e = A("CreateEllipticRgn", 0, 0, 20, 20); CHECK(A("PtInRegion", e, 10, 10)); CHECK(!A("PtInRegion", e, 0, 0));
    A("SelectClipRgn", dc, a); A("ExcludeClipRect", dc, 0, 0, 5, 10); CHECK(!A("PtVisible", dc, 2, 2)); CHECK(A("PtVisible", dc, 7, 2));
    A("SelectClipRgn", dc, 0);
    // Hatch and pattern brushes, flood fill.
    fill(dc, 0, 0, 64, 64, BLUE); A("SetBkMode", dc, 1);
    A("FillRect", dc, RC(0, 0, 16, 16), A("CreateHatchBrush", 0, RED)); EQ(pix(dc, 0, 3), RED); EQ(pix(dc, 0, 2), BLUE);
    Canvas p = canvas(2, 2); w32(p.bits, 0xff0000); w32(p.bits + 4, 0xff00);
    A("FillRect", dc, RC(0, 20, 8, 28), A("CreatePatternBrush", p.bmp)); EQ(pix(dc, 2, 20), RED); EQ(pix(dc, 3, 20), GREEN);
    A("ExtFloodFill", dc, 40, 40, BLUE, 1); EQ(pix(dc, 63, 63), GREEN); EQ(pix(dc, 0, 3), RED);
}

static void t_text() {
    Canvas c = canvas(200, 100); u32 dc = c.dc, o = buf();
    fill(dc, 0, 0, 200, 100, WHITE);
    A("SelectObject", dc, font(-16, 400, "Arial"));
    CHECK(A("GetTextMetricsA", dc, o)); CHECK(r32(o) >= 16 && r32(o) <= 22); EQ(r32(o), r32(o + 4) + r32(o + 8));
    u32 s = S("Hello"); CHECK(A("GetTextExtentPoint32A", dc, s, 5, o)); int w = r32(o), h = r32(o + 4);
    CHECK(w > 25 && w < 60);
    A("GetCharWidthA", dc, 'H', 'H', o); CHECK(r32(o) > 5);
    A("GetTextFaceA", dc, 32, o); CHECK(!strcmp(gstr(o), "Arial"));
    A("SetBkColor", dc, BLUE); A("SetTextColor", dc, RED);
    A("TextOutA", dc, 10, 10, s, 5);
    EQ(c.at(10, 10), 0xff); CHECK(count(c, 10, 10, 10 + w, 10 + h, 0xff) > 30); EQ(c.at(10 + w, 10), 0xffffff);
    A("SetBkMode", dc, 1); A("SetTextAlign", dc, 2 | 8);
    A("TextOutA", dc, 190, 90, s, 5); CHECK(count(c, 190 - w, 90 - h, 190, 90, 0xffffff) > 30); EQ(count(c, 191, 60, 200, 100, 0xffffff), 0);
    A("SetTextAlign", dc, 0);
    A("ExtTextOutA", dc, 0, 0, 2, RC(100, 0, 120, 20), 0, 0, 0); EQ(c.at(110, 10), 0xff);
    u32 r = RC(0, 0, 60, 0); u32 t = S("one two three four five");
    int th = A("DrawTextA", dc, t, -1, r, 0x400 | 0x10); CHECK(th >= 2 * h); EQ(r32(r + 12), th); CHECK(r32(r + 8) <= 60);
    r = RC(0, 40, 100, 70); A("DrawTextExA", dc, S("&Ok"), -1, r, 0x25, 0); CHECK(count(c, 30, 45, 70, 65, 0xffffff) > 10);
    int n = 0; u32 cb = callback([&](std::vector<u32> v) { n++; CHECK(*gstr(v[0] + 28)); return 1u; });
    A("EnumFontFamiliesA", dc, 0, cb, 0); CHECK(n >= 5);
    n = 0; A("EnumFontFamiliesExA", dc, buf(60), cb, 0, 0); CHECK(n >= 3);
    n = 0; A("EnumFontsA", dc, S("Arial"), cb, 0); CHECK(n >= 1);
    u32 mat = ints({0x10000, 0, 0, 0x10000});
    u32 sz = A("GetGlyphOutlineA", dc, 'A', 6, o, 0, 0, mat); CHECK(sz && sz != 0xffffffff);
    EQ(A("GetGlyphOutlineA", dc, 'A', 6, o, sz, buf(sz), mat), sz);
    sz = A("GetGlyphOutlineA", dc, 'O', 2, o, 0, 0, mat); u32 gl = buf(sz); A("GetGlyphOutlineA", dc, 'O', 2, o, sz, gl, mat); EQ(r32(gl + 4), 24);
    sz = A("GetOutlineTextMetricsA", dc, 0, 0); u32 otm = buf(sz); A("GetOutlineTextMetricsA", dc, sz, otm); CHECK(!strcmp(gstr(otm + r32(otm + 196)), "Arial"));
    int tw, thh; gdi_text_size(0, "Hello", tw, thh); CHECK(tw > 10 && thh > 8);
    u32 f = gdi_make_font(-20, true, "Tahoma"); int tw2; gdi_text_size(dc, "Hello", tw2, thh, f); CHECK(tw2 > tw);
    gdi_text(dc, 120, 30, "Hi", GREEN, f); CHECK(count(c, 120, 30, 150, 55, 0xffffff) > 20);
}

static void t_surface() {
    u32 bits = buf(40 * 10);
    u32 dc = gdi_surface_dc(bits, 16, 10, 40, 16, 0xf800, 0x7e0, 0x1f, nullptr);
    gdi_fill(dc, 1, 2, 3, 4, RED); EQ(r16(bits + 80 + 2), 0xf800); EQ(r16(bits + 80), 0);
    A("SetPixel", dc, 0, 0, GREEN); EQ(r16(bits), 0x7e0);
    gdi_release_dc(dc); CHECK(!A("GetObjectType", dc));
    u32 pal[256] = {}; pal[7] = 0x00ff00; pal[9] = 0xffffff;
    bits = buf(64 * 32); dc = gdi_surface_dc(bits, 60, 32, 64, 8, 0, 0, 0, pal);
    fill(dc, 0, 0, 4, 4, GREEN); EQ(r8(bits + 64 + 3), 7);
    A("SetBkMode", dc, 1); A("SetTextColor", dc, WHITE); A("TextOutA", dc, 5, 10, S("Text"), 4);
    int n = 0; for (int i = 0; i < 64 * 32; i++) { u8 v = r8(bits + i); n += v == 9; CHECK(v == 0 || v == 7 || v == 9); }
    CHECK(n > 20); gdi_release_dc(dc);
}

static void t_icon() {
    names()["GetIconInfo"] = callback([](std::vector<u32> v) {
        u32 m = buf(16); for (int i = 0; i < 8; i++) w8(m + 2 * i, 0x0f);
        w32(v[1] + 12, A("CreateBitmap", 8, 8, 1, 1, m));
        Canvas c = canvas(8, 8); fill(c.dc, 0, 0, 4, 8, RED); A("DeleteDC", c.dc);
        w32(v[1] + 16, c.bmp); return 1u;
    });
    Canvas c = canvas(32, 32); fill(c.dc, 0, 0, 32, 32, BLUE);
    CHECK(A("DrawIconEx", c.dc, 4, 4, 0x40004, 16, 16, 0, 0, 3));
    EQ(c.at(5, 5), 0xff0000); EQ(c.at(15, 5), 0xff); EQ(c.at(3, 3), 0xff);
    CHECK(A("DrawIcon", c.dc, 0, 0, 0x40004)); EQ(c.at(15, 31), 0xff0000);
    CHECK(A("DrawStateA", c.dc, 0, 0, 0x40004, 0, 0, 0, 8, 8, 3 | 0x20)); EQ(c.at(2, 2), 0x808080);
    A("AlphaBlend", c.dc, 0, 0, 1, 1, c.dc, 20, 20, 1, 1, 0x00ff0000); EQ(c.at(0, 0), c.at(20, 20));
}

static void t_desktop() {
    tick(); EQ(presents, 0); CHECK(!gdi_desktop_active());
    u32 dc = A("GetDC", 0x104); tick(); EQ(presents, 0);
    u32 o = buf(); A("GetDCOrgEx", dc, o); EQ(r32(o), 100); EQ(r32(o + 4), 50);
    fill(dc, -10, -10, 500, 500, RED);
    tick(); EQ(presents, 1); CHECK(gdi_desktop_active());
    EQ(frame[50 * 640 + 100], 0xffff0000); EQ(frame[50 * 640 + 99] & 0xffffff, 0); EQ(frame[150 * 640 + 100] & 0xffffff, 0);
    tick(0); EQ(presents, 1);
    fill(dc, 0, 0, 5, 5, BLUE); tick(1000); EQ(presents, 1); tick(); EQ(presents, 2);
    A("ReleaseDC", 0x104, dc);
    u32 ps = buf(64); dc = A("BeginPaint", 0x104, ps); EQ(r32(ps), dc); EQ(r32(ps + 16), 200); CHECK(!sent.empty() && sent.back() == 0x14);
    A("EndPaint", 0x104, ps);
    // DirectDraw takes over, then lets go.
    fdd = 1; g_frames++; dc = A("GetDC", 0x100); fill(dc, 0, 0, 10, 10, GREEN); tick(); EQ(presents, 2); CHECK(!gdi_desktop_active());
    fdd = 0; tick(); EQ(presents, 3);
    fglide = true; fill(dc, 0, 0, 10, 10, RED); tick(); gdi_present(); EQ(presents, 3);
    fglide = false; tick(); EQ(presents, 4);
    A("ReleaseDC", 0x100, dc);
}

static void sample(const std::string& out) {
    Canvas c = canvas(640, 480); u32 dc = c.dc;
    fill(dc, 0, 0, 640, 480, A("GetSysColor", 15));
    A("DrawEdge", dc, RC(4, 4, 636, 476), 5, 15);
    A("DrawCaption", 0x100, dc, RC(8, 8, 632, 28), 0x21);
    A("SelectObject", dc, A("CreatePen", 0, 3, RGB(200, 0, 0))); A("SelectObject", dc, A("CreateSolidBrush", RGB(255, 220, 0)));
    A("Rectangle", dc, 20, 40, 100, 100); A("Ellipse", dc, 110, 40, 190, 100); A("RoundRect", dc, 200, 40, 280, 100, 20, 20);
    A("Pie", dc, 290, 40, 350, 100, 350, 70, 320, 40); A("Chord", dc, 360, 40, 420, 100, 360, 80, 420, 80); A("Arc", dc, 430, 40, 490, 100, 490, 70, 430, 70);
    A("SelectObject", dc, A("GetStockObject", 7)); A("SelectObject", dc, A("CreateSolidBrush", RGB(0, 120, 255)));
    A("Polygon", dc, ints({560, 40, 578, 100, 530, 62, 590, 62, 542, 100}), 5);
    for (int i = 0; i < 6; i++) A("FillRect", dc, RC(20 + i * 50, 115, 60 + i * 50, 155), A("CreateHatchBrush", i, RGB(0, 0, 128)));
    for (int i = 0; i < 5; i++) { A("SelectObject", dc, A("CreatePen", i, 1, 0)); A("MoveToEx", dc, 330, 115 + i * 9, 0); A("LineTo", dc, 600, 115 + i * 9); }
    A("SelectObject", dc, A("CreatePen", 0, 6, RGB(0, 150, 0))); A("PolyBezier", dc, ints({330, 200, 400, 140, 500, 240, 600, 170}), 4);
    // Controls.
    A("DrawFrameControl", dc, RC(20, 170, 100, 194), 4, 0x10); A("DrawFrameControl", dc, RC(110, 170, 190, 194), 4, 0x210);
    A("DrawFrameControl", dc, RC(200, 175, 213, 188), 4, 0x400); A("DrawFrameControl", dc, RC(220, 175, 233, 188), 4, 0);
    A("DrawFrameControl", dc, RC(240, 175, 253, 188), 4, 0x404); A("DrawFrameControl", dc, RC(260, 175, 273, 188), 4, 0x408);
    for (int i = 0; i < 5; i++) { A("DrawFrameControl", dc, RC(20 + i * 20, 205, 36 + i * 20, 219), 1, i); A("DrawFrameControl", dc, RC(130 + i * 20, 203, 146 + i * 20, 219), 3, i == 4 ? 5 : i | (i == 3 ? 0x100 : 0)); }
    A("DrawFrameControl", dc, RC(240, 203, 256, 219), 3, 8);
    A("DrawEdge", dc, RC(20, 230, 300, 320), 0xa, 15); fill(dc, 22, 232, 298, 318, WHITE);
    A("DrawEdge", dc, RC(20, 330, 300, 460), 6, 15);
    A("SetBkMode", dc, 1);
    A("SelectObject", dc, A("GetStockObject", 17));
    A("DrawTextA", dc, S("&Button"), -1, RC(20, 170, 100, 194), 0x25); A("DrawFocusRect", dc, RC(24, 174, 96, 190));
    A("DrawStateA", dc, 0, 0, S("Disabled"), 0, 260, 205, 0, 0, 0x21);
    A("DrawTextA", dc, S("The quick brown fox jumps over the lazy dog. This paragraph is word wrapped by DrawText inside a sunken edit frame."), -1, RC(26, 236, 294, 316), 0x10);
    A("SelectObject", dc, A("GetStockObject", 13)); A("TextOutA", dc, 30, 340, S("System font"), 11);
    A("SelectObject", dc, A("GetStockObject", 16)); A("TextOutA", dc, 30, 360, S("Fixedsys 0123"), 13);
    A("SelectObject", dc, font(-14, 400, "Times New Roman", 0, 1)); A("TextOutA", dc, 30, 380, S("Times New Roman italic"), 22);
    A("SelectObject", dc, font(-14, 700, "Courier New")); A("TextOutA", dc, 30, 400, S("Courier New bold"), 16);
    A("SelectObject", dc, font(-28, 700, "Arial")); A("SetTextColor", dc, RGB(128, 0, 0)); A("TextOutA", dc, 30, 420, S("Arial Bold 28"), 13);
    A("SelectObject", dc, font(-20, 400, "Comic Sans MS", 300)); A("SetTextColor", dc, 0); A("TextOutA", dc, 340, 420, S("Rotated text"), 12);
    // Sprite with AND/XOR masking over a gradient.
    for (int i = 0; i < 100; i++) fill(dc, 500 + i, 240, 501 + i, 340, RGB(i * 2, 100, 255 - i * 2));
    Canvas sp = canvas(32, 32); u32 mk = A("CreateCompatibleDC", 0); A("SelectObject", mk, A("CreateBitmap", 32, 32, 1, 1, 0));
    A("SelectObject", sp.dc, A("CreateSolidBrush", RGB(255, 0, 255))); A("Ellipse", sp.dc, 2, 2, 30, 30);
    A("SetBkColor", sp.dc, 0); A("BitBlt", mk, 0, 0, 32, 32, sp.dc, 0, 0, SRCCOPY);
    A("SetTextColor", dc, 0); A("SetBkColor", dc, WHITE);
    A("BitBlt", dc, 510, 250, 32, 32, mk, 0, 0, 0x8800c6); A("BitBlt", dc, 510, 250, 32, 32, sp.dc, 0, 0, 0xee0086);
    EQ(c.at(526, 266), 0xff00ff); EQ(c.at(510, 250), c.at(510, 245));
    A("StretchBlt", dc, 520, 290, 64, 48, sp.dc, 0, 0, 32, 32, SRCCOPY);
    save_png(out + "/gdi.png", (const u32*)(MEM + c.bits), 640, 480);
}

static void t_pal8() {
    g_bpp = 8;
    u32 dc = A("GetDC", 0x100), o = buf(1024);
    EQ(A("GetDeviceCaps", dc, 12), 8); CHECK(A("GetDeviceCaps", dc, 38) & 0x100); EQ(A("GetDeviceCaps", dc, 104), 256);
    EQ(A("GetSystemPaletteEntries", dc, 0, 256, o), 256); EQ(r32(o + 4), 0x80); EQ(r32(o + 1020), WHITE);
    u32 lp = buf(4 + 1024); w16(lp, 0x300); w16(lp + 2, 256);
    for (int i = 0; i < 256; i++) w32(lp + 4 + 4 * i, RGB(i, 255 - i, i / 2) | 1 << 24);
    u32 pal = A("CreatePalette", lp);
    EQ(A("SelectPalette", dc, pal, 0), A("GetStockObject", 15)); CHECK(A("RealizePalette", dc) > 200);
    EQ(A("GetNearestPaletteIndex", pal, RGB(100, 155, 50)), 100);
    // DIB_PAL_COLORS with reversed indices.
    u32 h = bmi(4, 1, 8), bits = buf(4); for (int i = 0; i < 256; i++) w16(h + 40 + 2 * i, 255 - i);
    for (int i = 0; i < 4; i++) w8(bits + i, i * 10);
    A("SetDIBitsToDevice", dc, 0, 0, 4, 1, 0, 0, 0, 1, bits, h, 1);
    EQ(pix(dc, 1, 0), RGB(245, 10, 122));
    // RGB DIB through a compatible bitmap.
    for (int i = 0; i < 256; i++) w32(h + 40 + 4 * i, gdi::swap_rb(r32(lp + 4 + 4 * i)));
    u32 m = A("CreateCompatibleDC", dc); A("SelectPalette", m, pal, 0);
    A("SelectObject", m, A("CreateDIBitmap", dc, h, 4, bits, h, 0)); A("BitBlt", dc, 0, 1, 4, 1, m, 0, 0, SRCCOPY);
    tick(); EQ(frame[640 + 2], 0xff000000 | 20 << 16 | 235 << 8 | 10);
    int before = presents;
    u32 e = ints({(int)RGB(1, 2, 3)}); CHECK(A("AnimatePalette", pal, 20, 1, e));
    tick(); EQ(presents, before + 1); EQ(frame[640 + 2], 0xff010203);
    w32(e, RGB(9, 8, 7) | 1 << 24); EQ(A("SetPaletteEntries", pal, 20, 1, e), 1); A("RealizePalette", dc);
    tick(); EQ(frame[640 + 2], 0xff090807);
    fill(dc, 10, 10, 20, 20, 0x01000000 | 50); EQ(pix(dc, 12, 12), RGB(50, 205, 25));
    // Small palette goes after the static colors.
    w16(lp + 2, 2); w32(lp + 4, RGB(10, 20, 30)); w32(lp + 8, RGB(40, 50, 60) | 1 << 24);
    u32 p2 = A("CreatePalette", lp); A("SelectPalette", dc, p2, 0); A("RealizePalette", dc);
    A("GetSystemPaletteEntries", dc, 10, 2, o); EQ(r32(o), RGB(10, 20, 30)); EQ(r32(o + 4), RGB(40, 50, 60));
}

int main(int argc, char** argv) {
    MEM = (u8*)mmap(nullptr, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    cfg.root = argv[1]; std::string out = argv[2], mode = argv[3];
    if (mode == "main") {
        g_bpp = 32;
        t_objects(); t_dib(); t_blt(); t_draw(); t_text(); t_surface(); t_icon(); t_desktop(); sample(out);
    } else if (mode == "pal8") t_pal8();
    else {
        // An unknown presenter that counts frames keeps the screen.
        g_game.gfx = "opengl";
        u32 dc = A("GetDC", 0x100); fill(dc, 0, 0, 10, 10, RED);
        tick(); EQ(presents, 0);
        g_frames++; tick(3000000); EQ(presents, 0);
        fill(dc, 0, 0, 10, 10, BLUE); tick(3000000); EQ(presents, 0);
    }
    if (fails) { fprintf(stderr, "%d failures in %s\n", fails, mode.c_str()); return 1; }
    return 0;
}

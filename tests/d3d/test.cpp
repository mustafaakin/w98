// Standalone Direct3D tests: drives src/ddraw.cpp and src/d3d through their COM vtables and checks pixels.
#include "core.h"
#include "games.h"
#include "slots.h"
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>

static int g_checks, g_fails;
#define CHECK(x) do { g_checks++; if (!(x)) { g_fails++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define REQUIRE(x) do { g_checks++; if (!(x)) { fprintf(stderr, "%s:%d: REQUIRE failed: %s\n", __FILE__, __LINE__, #x); _exit(1); } } while (0)

// ---------------- runtime stubs ----------------
u8* MEM; Config cfg; bool g_verbose; Thread* cur; GameDef g_game;
int g_screen_w = 640, g_screen_h = 480, g_bpp = 16; u64 g_frames;
static u64 clock_us = 10000000;
u64 now_us() { return clock_us += 20000; }
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
void fatal(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); _exit(2); }
void sched_sleep(u32) {}
void rt_yield() {}
void set_screen(int w, int h) { g_screen_w = w; g_screen_h = h; }
static u32 heap = 0x100000;
u32 galloc(u32 n) { u32 p = heap; heap += (n + 15) & ~15u; REQUIRE(heap < 0x30000000); return p; }
void gfree(u32) {}
u32 gstrdup(const std::string& s) { u32 p = galloc(s.size() + 1); memcpy(MEM + p, s.c_str(), s.size() + 1); return p; }
void gstrcpy(u32 d, const std::string& s, u32 cap) { if (d && cap) { u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0; } }
struct Api { std::string name; int n; ApiFn fn; };
static std::vector<Api>& apis() { static std::vector<Api> v; return v; }
u32 api_thunk(const char* name, int n, ApiFn fn) { apis().push_back({name, n, fn}); return TRAP_BASE + 4 * (apis().size() - 1); }
void api_def(const char*, const char* name, int n, ApiFn fn) { api_thunk(name, n, fn); }
u32 com_vtable(const char* i, std::initializer_list<ComMethod> m) {
    u32 v = galloc(4 * m.size()), k = 0;
    for (auto& e : m) w32(v + 4 * k++, api_thunk((std::string(i) + "::" + e.name).c_str(), e.nargs + 1, e.fn ? e.fn : [](const Args&) -> u32 { return 0x80004001; }));
    return v;
}
u32 com_new(u32 vt, u32 id) { u32 o = galloc(16); w32(o, vt); w32(o + 4, id); return o; }
std::string guid_str(u32 p) {
    char b[64];
    snprintf(b, sizeof b, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", r32(p), r16(p + 4), r16(p + 6), r8(p + 8), r8(p + 9), r8(p + 10), r8(p + 11), r8(p + 12), r8(p + 13), r8(p + 14), r8(p + 15));
    return b;
}
static std::map<std::string, std::function<u32(u32, u32)>> classes;
void com_register(const std::string& c, std::function<u32(u32, u32)> f) { classes[c] = f; }
static u32 dc_bits; static int dc_pitch;
u32 gdi_surface_dc(u32 bits, int, int, int pitch, int, u32, u32, u32, const u32*) { dc_bits = bits; dc_pitch = pitch; return 0x1234; }
void gdi_release_dc(u32) {}

static u32 SP = 0x90000;
static u32 invoke(u32 fn, const std::vector<u32>& args, bool strict = true) {
    Api& a = apis()[(fn - TRAP_BASE) / 4];
    if (strict && int(args.size()) != a.n) fatal("%s takes %d args, got %zu", a.name.c_str(), a.n, args.size());
    SP -= 128; for (size_t i = 0; i < args.size(); i++) w32(SP + 4 * i, args[i]);
    u32 r = a.fn(Args{nullptr, SP}); SP += 128; return r;
}
u32 guest_call(u32 fn, std::initializer_list<u32> args) { if (fn < TRAP_BASE) return 0; return invoke(fn, args, false); }
static u32 api(const char* n, std::vector<u32> args) {
    for (size_t i = 0; i < apis().size(); i++) if (apis()[i].name == n) return invoke(TRAP_BASE + 4 * i, args);
    fatal("no export %s", n);
}

// ---------------- helpers ----------------
struct I {
    u32 o = 0; const char* t = "";
    u32 operator()(const char* m, std::vector<u32> args = {}) const {
        for (auto& s : slots) if (!strcmp(s.iface, t) && !strcmp(s.name, m)) {
            u32 fn = r32(r32(o) + 4 * s.idx);
            Api& a = apis()[(fn - TRAP_BASE) / 4];
            if (a.name.substr(a.name.find("::") + 2) != m || a.n != s.n + 1) fatal("%s::%s slot %d is %s/%d", t, m, s.idx, a.name.c_str(), a.n);
            args.insert(args.begin(), o); return invoke(fn, args);
        }
        fatal("no slot %s::%s", t, m);
    }
    void ok(const char* m, std::vector<u32> args = {}) const { u32 r = (*this)(m, args); g_checks++; if (r) { g_fails++; fprintf(stderr, "%s::%s = %x\n", t, m, r); } }
};
static u32 U(float f) { u32 u; memcpy(&u, &f, 4); return u; }
template <class T> static u32 put(const T& v) { u32 a = galloc(sizeof v); memcpy(MEM + a, &v, sizeof v); return a; }
template <class T> static u32 putv(const std::vector<T>& v) { u32 a = galloc(v.size() * sizeof(T)); memcpy(MEM + a, v.data(), v.size() * sizeof(T)); return a; }
static u32 G(u32 a) { return put<u32[4]>({a, 0, 0, 0}); }
static u32 outp;
static I get(const char* t) { I i{r32(outp), t}; REQUIRE(i.o); w32(outp, 0); return i; }
static I qi(I o, u32 g, const char* t) { o.ok("QueryInterface", {G(g), outp}); return get(t); }
static u32 rect(int l, int t, int r, int b) { return put<int[4]>({l, t, r, b}); }

struct PF { u32 size, flags, cc, bits, r, g, b, a; };
const PF P565{32, 0x40, 0, 16, 0xf800, 0x7e0, 0x1f, 0}, P1555{32, 0x41, 0, 16, 0x7c00, 0x3e0, 0x1f, 0x8000},
    P4444{32, 0x41, 0, 16, 0xf00, 0xf0, 0xf, 0xf000}, P8888{32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000},
    PX888{32, 0x40, 0, 32, 0xff0000, 0xff00, 0xff, 0}, P8{32, 0x60, 0, 8, 0, 0, 0, 0},
    Z16{32, 0x400, 0, 16, 0, 0xffff, 0, 0}, Z24S8{32, 0x4400, 0, 32, 8, 0xffffff, 0xff000000, 0};
static PF dxt(int n) { return {32, 4, u32('D' | 'X' << 8 | 'T' << 16 | ('0' + n) << 24), 0, 0, 0, 0, 0}; }

static int dsz = 124; static const char* ST = "IDirectDrawSurface7";
static I surf(I dd, int w, int h, u32 caps, const PF* pf = nullptr, int mips = 0, int back = 0) {
    u32 d = galloc(124); w32(d, dsz); u32 fl = 1;
    if (w) { fl |= 6; w32(d + 8, h); w32(d + 12, w); }
    if (back) { fl |= 0x20; w32(d + 20, back); }
    if (mips) { fl |= 0x20000; w32(d + 24, mips); }
    if (pf) { fl |= 0x1000; wr(d + 72, *pf); }
    w32(d + 4, fl); w32(d + 104, caps);
    REQUIRE(dd("CreateSurface", {d, outp, 0}) == 0);
    return get(ST);
}
struct Lk { u32 p; int pitch, w, h; u32 flags; };
static Lk lock(I s, u32 fl = 0) {
    u32 d = galloc(124); w32(d, dsz); s.ok("Lock", {0, d, fl, 0});
    return {r32(d + 36), (int)r32(d + 16), (int)r32(d + 12), (int)r32(d + 8), r32(d + 4)};
}
static void unlock(I s) { s.ok("Unlock", {0}); }
static void fillc(I s, u32 c, u32 r = 0, u32 fl = 0x400) { u32 fx = galloc(100); w32(fx, 100); w32(fx + 80, c); s.ok("Blt", {r, 0, 0, fl, fx}); }

static I rt;
static u32 px(int x, int y) { Lk l = lock(rt, 0x10); u32 v = r32(l.p + y * l.pitch + x * 4) & 0xffffff; unlock(rt); return v; }
static bool near_(u32 a, u32 b, int tol = 6) { for (int s = 0; s < 24; s += 8) if (abs(int(a >> s & 255) - int(b >> s & 255)) > tol) return false; return true; }
#define PX(x, y, c) do { u32 v_ = px(x, y); g_checks++; if (!near_(v_, c)) { g_fails++; fprintf(stderr, "%s:%d: px(%d,%d)=%06x want %06x\n", __FILE__, __LINE__, x, y, v_, u32(c)); } } while (0)

struct TL { float x, y, z, w; u32 c, s; float u, v; };
struct LV { float x, y, z; u32 c; float u, v; };
struct NV { float x, y, z, nx, ny, nz; };
static std::vector<TL> quad(float x0, float y0, float x1, float y1, u32 c, float z = 0.5f, float rhw = 1) {
    return {{x0, y0, z, rhw, c, 0, 0, 0}, {x1, y0, z, rhw, c, 0, 1, 0}, {x0, y1, z, rhw, c, 0, 0, 1}, {x1, y1, z, rhw, c, 0, 1, 1}};
}
static std::vector<LV> lquad(float x0, float y0, float x1, float y1, float z, u32 c) {
    return {{x0, y1, z, c, 0, 0}, {x1, y1, z, c, 1, 0}, {x0, y0, z, c, 0, 1}, {x1, y0, z, c, 1, 1}};
}
struct M4 { float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; };
static M4 persp(float n, float f) { M4 m; m.m[10] = f / (f - n); m.m[11] = 1; m.m[14] = -n * f / (f - n); m.m[15] = 0; return m; }
static M4 trans(float x, float y, float z) { M4 m; m.m[12] = x; m.m[13] = y; m.m[14] = z; return m; }

static I dev;
static void rs(u32 k, u32 v) { dev.ok("SetRenderState", {k, v}); }
static void ts(u32 s, u32 k, u32 v) { dev.ok("SetTextureStageState", {s, k, v}); }
static void clr(u32 c = 0) { dev.ok("Clear", {0, 0, 7, c, U(1), 0}); }
static void dq(std::vector<TL> q) { dev.ok("DrawPrimitive", {5, 0x1c4, putv(q), 4, 0}); }
static void lq(std::vector<LV> q) { dev.ok("DrawPrimitive", {5, 0x142, putv(q), 4, 0}); }
static void xf(u32 k, M4 m) { dev.ok("SetTransform", {k, put(m)}); }
static I dd;
static I tex32(int w, int h, std::function<u32(int, int)> f, const PF& pf = P8888) {
    I t = surf(dd, w, h, 0x1000, &pf); Lk l = lock(t);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        if (pf.bits == 32) w32(l.p + y * l.pitch + x * 4, f(x, y));
        else if (pf.bits == 16) w16(l.p + y * l.pitch + x * 2, f(x, y));
        else w8(l.p + y * l.pitch + x, f(x, y));
    }
    unlock(t); return t;
}
static void stex(u32 s, I t) { dev.ok("SetTexture", {s, t.o}); }
static void reset_ts() {
    stex(0, {}); stex(1, {});
    ts(0, 1, 4); ts(0, 2, 2); ts(0, 3, 1); ts(0, 4, 2); ts(0, 5, 2); ts(0, 6, 1); ts(0, 11, 0); ts(0, 24, 0); ts(0, 18, 1); ts(0, 12, 1);
    ts(1, 1, 1); ts(1, 4, 1); ts(1, 11, 1);
}
static void blend(bool on) { rs(27, on); rs(19, 5); rs(20, 6); }

static int nfmt, ndev; static bool hal;
static u32 cb_fmt, cb_dev7;

// ---------------- DirectDraw 7 ----------------
static void test_dd7() {
    REQUIRE(api("DirectDrawCreateEx", {0, outp, G(0x15e65ec0), 0}) == 0);
    dd = get("IDirectDraw7");
    u32 id = galloc(1100); memset(MEM + id, 0xcc, 1100);
    dd.ok("GetDeviceIdentifier", {id, 0});
    CHECK(strlen(gstr(id)) && strlen(gstr(id + 512)) && r32(id + 1032) && r32(id + 1072) == 0xcccccccc);
    REQUIRE(classes.count("d7b70ee0-4340-11cf-b063-0020afc2cd35"));
    CHECK(classes["d7b70ee0-4340-11cf-b063-0020afc2cd35"](G(0x9c59509a), outp) == 0);
    get("IDirectDraw4").ok("Initialize", {0});

    I s = surf(dd, 64, 32, 0x1000 | 0x400000 | 8, &P565);
    u32 d = galloc(124); w32(d, 124); s.ok("GetSurfaceDesc", {d});
    CHECK(r32(d + 24) == 7 && (r32(d + 4) & 0x20000));
    u32 caps = put<u32[4]>({0x401000, 0x10000, 0, 0});
    s.ok("GetAttachedSurface", {caps, outp}); I m = get(ST);
    m.ok("GetSurfaceDesc", {d}); CHECK(r32(d + 12) == 32 && r32(d + 8) == 16 && r32(d + 24) == 6);
    m.ok("GetCaps", {caps}); CHECK(r32(caps + 4) & 0x10000);
    m("Release");

    PF f1 = dxt(1); I z = surf(dd, 64, 64, 0x1000, &f1); Lk l = lock(z); CHECK((l.flags & 0x80000) && l.pitch == 2048); unlock(z);

    u32 u0, u1; s.ok("GetUniquenessValue", {outp}); u0 = r32(outp);
    lock(s); unlock(s); s.ok("GetUniquenessValue", {outp}); u1 = r32(outp); CHECK(u0 != u1);
    s.ok("ChangeUniquenessValue"); s.ok("GetUniquenessValue", {outp}); CHECK(r32(outp) != u1);

    u32 tag = G(0x12345678), buf = galloc(16), n = put<u32>(2);
    s.ok("SetPrivateData", {tag, put<u32>(0xdeadbeef), 4, 0});
    CHECK(s("GetPrivateData", {tag, buf, n}) == 0x887602b2 && r32(n) == 4);
    s.ok("GetPrivateData", {tag, buf, n}); CHECK(r32(buf) == 0xdeadbeef);
    s.ok("FreePrivateData", {tag}); CHECK(s("GetPrivateData", {tag, buf, n}) == 0x887600ff);
    s.ok("SetPriority", {5}); s.ok("GetPriority", {outp}); CHECK(r32(outp) == 5);
    s.ok("SetLOD", {1}); s.ok("GetLOD", {outp}); CHECK(r32(outp) == 1);
    s.ok("GetDC", {outp}); u32 dc = r32(outp); dd.ok("GetSurfaceFromDC", {dc, outp}); CHECK(r32(outp) == s.o); s("Release"); s.ok("ReleaseDC", {dc});
    w32(outp, 0);
    CHECK(s("Release") == 0);
}

// ---------------- Direct3D 7 ----------------
static void test_d3d7() {
    dd.ok("SetDisplayMode", {256, 256, 32, 0, 0});
    I front = surf(dd, 0, 0, 0x200 | 0x2000 | 0x18, nullptr, 0, 1);
    front.ok("GetAttachedSurface", {put<u32[4]>({4, 0, 0, 0}), outp}); rt = get(ST);
    I z = surf(dd, 256, 256, 0x20000, &Z24S8); rt.ok("AddAttachedSurface", {z.o});
    I d3 = qi(dd, 0xf5049e77, "IDirect3D7");
    d3.ok("EnumDevices", {cb_dev7, 0}); CHECK(ndev >= 2 && hal);
    nfmt = 0; d3.ok("EnumZBufferFormats", {G(0x84E63dE0), cb_fmt, 0}); CHECK(nfmt >= 1);
    d3.ok("CreateDevice", {G(0xf5049e78), rt.o, outp}); dev = get("IDirect3DDevice7");
    u32 caps = galloc(256); dev.ok("GetCaps", {caps}); CHECK(r32(caps) & 0x90000);
    nfmt = 0; dev.ok("EnumTextureFormats", {cb_fmt, 0}); CHECK(nfmt >= 8);
    rs(137, 0);
    dev.ok("BeginScene");

    // clear and pretransformed geometry
    clr(0x102030); PX(5, 5, 0x102030);
    dev.ok("Clear", {1, rect(10, 10, 20, 20), 1, 0xff0000, U(1), 0}); PX(15, 15, 0xff0000); PX(25, 15, 0x102030);
    clr(); dq(quad(32, 32, 96, 64, 0xff00ff00));
    PX(33, 33, 0x00ff00); PX(94, 62, 0x00ff00); PX(30, 40, 0); PX(98, 40, 0); PX(50, 66, 0);

    // A vertex behind the eye (negative rhw) must not smear across the screen.
    clr(); rs(22, 1);
    dev.ok("DrawPrimitive", {4, 0x1c4, putv<TL>({{100, 100, .5f, 1, ~0u, 0, 0, 0}, {150, 100, .5f, 1, ~0u, 0, 0, 0}, {125, 150, 1.5f, -1, ~0u, 0, 0, 0}}), 3, 0});
    rs(22, 3); PX(125, 140, 0);

    // culling
    clr(); auto q = quad(0, 0, 64, 64, 0xffffffff); std::swap(q[1], q[2]);
    dq(q); PX(20, 20, 0);
    rs(22, 2); dq(q); PX(20, 20, 0xffffff);
    rs(22, 3);

    // depth
    clr(); dq(quad(0, 0, 128, 128, 0xffff0000, 0.3f)); dq(quad(64, 0, 192, 128, 0xff0000ff, 0.6f));
    PX(100, 50, 0xff0000); PX(150, 50, 0x0000ff);
    rs(14, 0); dq(quad(0, 0, 128, 128, 0xff00ff00, 0.1f)); rs(14, 1); dq(quad(0, 0, 128, 128, 0xffffffff, 0.2f)); PX(10, 10, 0xffffff);
    { Lk l = lock(z); float zz = (r32(l.p + 10 * l.pitch + 40) & 0xffffff) / float(0xffffff); unlock(z); CHECK(fabsf(zz - 0.2f) < 0.01f); }
    fillc(z, 0, 0, 0x2000000); dq(quad(0, 0, 128, 128, 0xff000000, 0.1f)); PX(10, 10, 0xffffff);
    fillc(z, 0xffffff, 0, 0x2000000);

    // blending and alpha test
    clr(0x0000ff); blend(true); dq(quad(0, 0, 64, 64, 0x80ff0000)); blend(false); PX(10, 10, 0x80007f);
    rs(15, 1); rs(25, 5); rs(24, 100); dq(quad(0, 0, 64, 64, 0x4000ff00)); PX(10, 10, 0x80007f);
    dq(quad(0, 0, 64, 64, 0xc000ff00)); PX(10, 10, 0x00ff00); rs(15, 0);

    // specular, flat shading
    clr(); q = quad(0, 0, 64, 64, 0xff400000); for (auto& v : q) v.s = 0x004000; rs(29, 1); dq(q); rs(29, 0); PX(10, 10, 0x404000);
    clr(); q = quad(0, 0, 64, 64, 0xffff0000); q[1].c = q[2].c = q[3].c = 0xff0000ff; rs(9, 1); dq(q); rs(9, 3); PX(10, 10, 0xff0000);

    // stencil
    clr(); rs(52, 1); rs(56, 8); rs(55, 3); rs(57, 7); dq(quad(0, 0, 64, 64, 0xff000000));
    rs(56, 3); rs(55, 1); dq(quad(0, 0, 128, 128, 0xffffffff)); rs(52, 0); PX(10, 10, 0xffffff); PX(100, 100, 0);

    // lines and wireframe
    clr(); dev.ok("DrawPrimitive", {2, 0x1c4, putv<TL>({{10, 100, .5f, 1, ~0u, 0, 0, 0}, {200, 100, .5f, 1, ~0u, 0, 0, 0}}), 2, 0}); PX(100, 100, 0xffffff);
    clr(); rs(8, 2); dq(quad(20, 20, 120, 120, ~0u)); rs(8, 3); PX(40, 90, 0);

    // textures
    clr();
    I t1 = tex32(2, 2, [](int x, int y) { return y ? (x ? 0xff0000ff : 0xffffffff) : (x ? 0xff00ff00 : 0xffff0000); });
    stex(0, t1); dq(quad(0, 0, 64, 64, ~0u));
    PX(16, 16, 0xff0000); PX(48, 16, 0x00ff00); PX(16, 48, 0xffffff); PX(48, 48, 0x0000ff);
    { Lk l = lock(t1); w32(l.p, 0xffffff00); unlock(t1); } dq(quad(0, 0, 64, 64, ~0u)); PX(16, 16, 0xffff00);
    auto one = [&](I t, u32 want, int line) {
        clr(); stex(0, t); dq(quad(0, 0, 64, 64, ~0u)); u32 v = px(32, 32); g_checks++;
        if (!near_(v, want, 10)) { g_fails++; fprintf(stderr, "line %d: tex %06x want %06x\n", line, v, want); }
    };
    one(tex32(32, 32, [](int, int) { return 0xf800; }, P565), 0xff0000, __LINE__);
    one(tex32(32, 32, [](int, int) { return 0x83e0; }, P1555), 0x00ff00, __LINE__);
    one(tex32(32, 32, [](int, int) { return 0xf00f; }, P4444), 0x0000ff, __LINE__);
    blend(true); one(tex32(32, 32, [](int, int) { return 0x8fff; }, P4444), 0x888888, __LINE__);
    one(tex32(32, 32, [](int, int) { return 0x7fff; }, P1555), 0x000000, __LINE__); blend(false);
    {
        I t = tex32(16, 16, [](int, int) { return 3; }, P8); u32 e = galloc(1024); w32(e + 12, 0x0000ff);
        dd.ok("CreatePalette", {4 | 0x40, e, outp, 0}); I p = get("IDirectDrawPalette"); t.ok("SetPalette", {p.o});
        one(t, 0xff0000, __LINE__);
        p.ok("SetEntries", {0, 3, 1, put<u32>(0x00ff00)}); one(t, 0x00ff00, __LINE__);
    }
    for (int n = 1; n <= 5; n++) {
        PF f = dxt(n); I t = surf(dd, 8, 8, 0x1000, &f); Lk l = lock(t);
        int bs = n == 1 ? 8 : 16;
        for (int i = 0; i < 4; i++) {
            u32 b = l.p + i * bs;
            if (n == 2 || n == 3) memset(MEM + b, 0xff, 8);
            if (n >= 4) { w8(b, 255); w8(b + 1, 0); }
            if (n > 1) b += 8;
            w16(b, 0xf800); w16(b + 2, 0x001f); w32(b + 4, 0);
        }
        unlock(t); blend(true); one(t, 0xff0000, __LINE__); blend(false);
    }
    // color key
    {
        I t = tex32(2, 1, [](int x, int) { return x ? 0x07e0 : 0xf81f; }, P565);
        t.ok("SetColorKey", {8, put<u32[2]>({0xf81f, 0xf81f})});
        clr(0x0000ff); stex(0, t); rs(41, 1); dq(quad(0, 0, 64, 64, ~0u)); PX(10, 10, 0x0000ff); PX(50, 10, 0x00ff00);
        rs(41, 0); dq(quad(0, 0, 64, 64, ~0u)); PX(10, 10, 0xff00ff);
    }
    // mipmaps
    {
        I t = surf(dd, 64, 64, 0x1000 | 0x400000 | 8, &P8888, 7), m = t; int i = 0;
        for (;;) {
            fillc(m, i == 0 ? 0xffff0000 : 0xff00ff00); i++;
            if (m("GetAttachedSurface", {put<u32[4]>({0x401000, 0, 0, 0}), outp})) break;
            m = get(ST);
        }
        CHECK(i == 7);
        clr(); stex(0, t); ts(0, 18, 2); dq(quad(0, 0, 8, 8, ~0u)); PX(4, 4, 0x00ff00);
        ts(0, 18, 1); dq(quad(0, 0, 8, 8, ~0u)); PX(4, 4, 0xff0000);
    }
    // stage ops
    {
        I a = tex32(4, 4, [](int, int) { return 0x80408020; }), b = tex32(4, 4, [](int, int) { return 0xff202020; });
        stex(0, a); stex(1, b);
        struct { u32 op, want; } ops[] = {{2, 0x408020}, {3, 0x808080}, {4, 0x204010}, {5, 0x408020}, {6, 0x80ff40}, {7, 0xc0ffa0},
            {8, 0x408020}, {10, 0x000000}, {11, 0xa0c090}, {13, 0x608050}, {14, 0x408020}};
        rs(60, 0xff000000);
        for (auto& o : ops) { clr(); ts(0, 1, o.op); dq(quad(0, 0, 64, 64, 0xff808080)); u32 v = px(20, 20); g_checks++; if (!near_(v, o.want, 8)) { g_fails++; fprintf(stderr, "op %d: %06x want %06x\n", o.op, v, o.want); } }
        ts(0, 1, 2); ts(1, 1, 7); ts(1, 11, 0); clr(); dq(quad(0, 0, 64, 64, ~0u)); PX(20, 20, 0x60a040);
        ts(1, 1, 4); clr(); dq(quad(0, 0, 64, 64, ~0u)); PX(20, 20, 0x081004);
        ts(1, 1, 2); ts(1, 2, 3 | 0x10); rs(60, 0xff00ffff); clr(); dq(quad(0, 0, 64, 64, ~0u)); PX(20, 20, 0xff0000);
        ts(1, 2, 2); reset_ts();
    }

    // transforms and viewport
    clr(); xf(1, trans(0.5f, 0, 0)); lq(lquad(-0.25f, -0.25f, 0.25f, 0.25f, 0.5f, 0xffff0000)); PX(192, 128, 0xff0000); PX(128, 128, 0);
    clr(); dev.ok("MultiplyTransform", {1, put(trans(-0.5f, 0.5f, 0))}); lq(lquad(-0.25f, -0.25f, 0.25f, 0.25f, 0.5f, 0xffff0000)); PX(128, 64, 0xff0000);
    xf(1, M4{});
    clr(); dev.ok("SetViewport", {put<u32[6]>({128, 128, 128, 128, U(0), U(1)})});
    lq(lquad(-2, -2, 2, 2, 0.5f, 0xff00ff00)); PX(200, 200, 0x00ff00); PX(100, 200, 0);
    dev.ok("SetViewport", {put<u32[6]>({0, 0, 256, 256, U(0), U(1)})});

    // indexed, strip, fan
    clr();
    auto lqv = lquad(-1, -1, 1, 1, 0.5f, 0xff0000ff);
    dev.ok("DrawIndexedPrimitive", {4, 0x142, putv(lqv), 4, put<u16[6]>({0, 1, 2, 2, 1, 3}), 6, 0}); PX(10, 10, 0xff); PX(240, 240, 0xff);
    clr(); dev.ok("DrawPrimitive", {6, 0x142, putv<LV>({lqv[0], lqv[1], lqv[3], lqv[2]}), 4, 0}); PX(10, 10, 0xff); PX(240, 240, 0xff);
    // strided
    clr();
    { u32 pos = put<float[12]>({-1, 1, .5f, 1, 1, .5f, -1, -1, .5f, 1, -1, .5f}), c = put<u32[4]>({0xffffff00, 0xffffff00, 0xffffff00, 0xffffff00});
      u32 sd = galloc(96); w32(sd, pos); w32(sd + 4, 12); w32(sd + 16, c); w32(sd + 20, 4);
      dev.ok("DrawPrimitiveStrided", {5, 0x42, sd, 4, 0}); PX(128, 128, 0xffff00);
      clr(); dev.ok("DrawIndexedPrimitiveStrided", {4, 0x42, sd, 4, put<u16[3]>({0, 1, 2}), 3, 0}); PX(10, 10, 0xffff00); }
    // vertex buffers
    {
        d3.ok("CreateVertexBuffer", {put<u32[4]>({16, 0, 0x142, 5}), outp, 0}); I vb = get("IDirect3DVertexBuffer7");
        u32 sz = galloc(4); vb.ok("Lock", {0, outp, sz}); CHECK(r32(sz) == 120);
        memcpy(MEM + r32(outp) + 24, lqv.data(), 96); vb.ok("Unlock");
        clr(); dev.ok("DrawPrimitiveVB", {5, vb.o, 1, 4, 0}); PX(128, 128, 0xff);
        clr(); dev.ok("DrawIndexedPrimitiveVB", {4, vb.o, 1, 4, put<u16[3]>({0, 1, 2}), 3, 0}); PX(10, 10, 0xff);
        d3.ok("CreateVertexBuffer", {put<u32[4]>({16, 0, 0x1c4, 4}), outp, 0}); I vb2 = get("IDirect3DVertexBuffer7");
        vb2.ok("ProcessVertices", {1, 0, 4, vb.o, 1, dev.o, 0});
        vb2.ok("Lock", {0, outp, 0}); TL v = rd<TL>(r32(outp) + 32); vb2.ok("Unlock");
        CHECK(fabsf(v.x - 256) < .01f && fabsf(v.y) < .01f && v.c == 0xff0000ff && v.u == 1);
        clr(); dev.ok("DrawPrimitiveVB", {5, vb2.o, 0, 4, 0}); PX(128, 128, 0xff);
    }

    // lighting
    {
        struct { float d[4], a[4], s[4], e[4], p; } mat{{1, 0.5f, 0, 1}, {1, 1, 1, 1}, {0, 0, 0, 0}, {0, 0, 0, 0}, 0};
        dev.ok("SetMaterial", {put(mat)});
        struct L7 { u32 t; float d[4], s[4], a[4], pos[3], dir[3], range, fall, a0, a1, a2, th, ph; } L{3, {1, 1, 1, 1}, {}, {}, {}, {0, 0, 1}, 100, 1, 1, 0, 0, 0.5f, 1};
        dev.ok("SetLight", {0, put(L)}); dev.ok("LightEnable", {0, 1}); rs(137, 1);
        auto nq = putv<NV>({{-1, 1, .5f, 0, 0, -1}, {1, 1, .5f, 0, 0, -1}, {-1, -1, .5f, 0, 0, -1}, {1, -1, .5f, 0, 0, -1}});
        clr(); dev.ok("DrawPrimitive", {5, 0x12, nq, 4, 0}); PX(128, 128, 0xff8000);
        rs(139, 0x000040); clr(); dev.ok("DrawPrimitive", {5, 0x12, nq, 4, 0}); PX(128, 128, 0xff8040); rs(139, 0);
        L.t = 1; L.pos[2] = -1.5f; L.a0 = 0; L.a1 = 1; dev.ok("SetLight", {0, put(L)});
        auto big = putv<NV>({{-0.1f, 0.1f, .5f, 0, 0, -1}, {0.1f, 0.1f, .5f, 0, 0, -1}, {-0.1f, -0.1f, .5f, 0, 0, -1}, {0.1f, -0.1f, .5f, 0, 0, -1}});
        clr(); dev.ok("DrawPrimitive", {5, 0x12, big, 4, 0}); PX(128, 128, 0x7f4000);
        L.t = 2; L.a0 = 1; L.a1 = 0; dev.ok("SetLight", {0, put(L)});
        clr(); dev.ok("DrawPrimitive", {5, 0x12, big, 4, 0}); PX(128, 128, 0xff8000);
        dev.ok("LightEnable", {0, 0}); clr(0xffffff); dev.ok("DrawPrimitive", {5, 0x12, nq, 4, 0}); PX(128, 128, 0);
        rs(137, 0);
    }

    // fog
    xf(3, persp(1, 101));
    rs(28, 1); rs(34, 0x0000ff); rs(36, U(0)); rs(37, U(20));
    rs(140, 3); clr(); lq(lquad(-5, -5, 5, 5, 10, 0xffff0000)); PX(128, 128, 0x800080);
    rs(140, 0); rs(35, 3); clr(); lq(lquad(-5, -5, 5, 5, 10, 0xffff0000)); PX(128, 128, 0x800080);
    clr(); dq(quad(0, 0, 64, 64, 0xffff0000, 0.5f, 0.1f)); PX(10, 10, 0x800080);
    rs(35, 1); rs(38, U(0.0693f)); clr(); lq(lquad(-5, -5, 5, 5, 10, 0xffff0000)); PX(128, 128, 0x800080);
    rs(35, 0); q = quad(0, 0, 64, 64, 0xffff0000); for (auto& v : q) v.s = 0x40000000; clr(); dq(q); PX(10, 10, 0x4000bf);
    rs(28, 0);
    // w-buffer
    rs(7, 2); clr(); dq(quad(0, 0, 64, 64, 0xffff0000, 0.5f, 0.5f)); dq(quad(0, 0, 64, 64, 0xff00ff00, 0.4f, 0.1f)); PX(10, 10, 0xff0000); rs(7, 1);
    // sphere visibility
    { u32 r = galloc(8); dev.ok("ComputeSphereVisibility", {put<float[6]>({0, 0, 10, 100, 0, 10}), put<float[2]>({1, 1}), 2, 0, r}); CHECK(r32(r) == 0 && (r32(r + 4) & 0x2002) == 0x2002); }
    xf(3, M4{});

    // texture transform
    clr(); stex(0, tex32(2, 1, [](int x, int) { return x ? 0xff00ff00 : 0xffff0000; }));
    { M4 m; m.m[8] = 0.5f; xf(16, m); ts(0, 24, 2); lq(lquad(-1, -1, 1, 1, .5f, ~0u)); PX(60, 128, 0x00ff00); PX(200, 128, 0xff0000); }
    reset_ts();

    // user clip plane
    clr(); dev.ok("SetClipPlane", {0, put<float[4]>({1, 0, 0, 0})}); rs(152, 1);
    lq(lquad(-1, -1, 1, 1, .5f, ~0u)); rs(152, 0); PX(200, 128, 0xffffff); PX(50, 128, 0);

    // state blocks
    dev.ok("BeginStateBlock"); rs(22, 1); ts(0, 1, 2); dev.ok("EndStateBlock", {outp}); u32 sb = r32(outp);
    dev.ok("GetRenderState", {22, outp}); CHECK(r32(outp) == 3);
    dev.ok("ApplyStateBlock", {sb}); dev.ok("GetRenderState", {22, outp}); CHECK(r32(outp) == 1);
    dev.ok("GetTextureStageState", {0, 1, outp}); CHECK(r32(outp) == 2);
    rs(22, 2); dev.ok("CaptureStateBlock", {sb}); rs(22, 3); dev.ok("ApplyStateBlock", {sb}); dev.ok("GetRenderState", {22, outp}); CHECK(r32(outp) == 2);
    dev.ok("DeleteStateBlock", {sb}); CHECK(dev("ApplyStateBlock", {sb}) != 0);
    dev.ok("CreateStateBlock", {1, outp}); sb = r32(outp); rs(22, 3); dev.ok("ApplyStateBlock", {sb}); dev.ok("GetRenderState", {22, outp}); CHECK(r32(outp) == 2);
    rs(22, 3); reset_ts(); w32(outp, 0);

    // render to texture
    {
        I t = surf(dd, 64, 64, 0x3000, &P8888);
        dev.ok("SetRenderTarget", {t.o, 0}); dev.ok("SetViewport", {put<u32[6]>({0, 0, 64, 64, U(0), U(1)})});
        dev.ok("Clear", {0, 0, 1, 0xff00ffff, U(1), 0});
        dev.ok("SetRenderTarget", {rt.o, 0}); dev.ok("SetViewport", {put<u32[6]>({0, 0, 256, 256, U(0), U(1)})});
        clr(); stex(0, t); dq(quad(0, 0, 64, 64, ~0u)); PX(20, 20, 0x00ffff); reset_ts();
    }

    // 2D / 3D coherence
    clr(); dq(quad(0, 0, 128, 128, 0xffff0000));
    { Lk l = lock(rt); CHECK((r32(l.p + 5 * l.pitch + 20) & 0xffffff) == 0xff0000); for (int y = 20; y < 30; y++) for (int x = 20; x < 30; x++) w32(l.p + y * l.pitch + x * 4, 0x00ff00); unlock(rt); }
    { I s = surf(dd, 16, 16, 0x40, &PX888); fillc(s, 0x0000ff); fillc(s, 0x123456, rect(0, 0, 8, 16)); s.ok("SetColorKey", {8, put<u32[2]>({0x123456, 0x123456})});
      rt.ok("BltFast", {50, 50, s.o, 0, 1}); rt.ok("Blt", {rect(150, 150, 182, 182), s.o, 0, 0, 0}); }
    { // repeated 2D work followed by a lock, which gets mirrored on the CPU
      I s = surf(dd, 16, 16, 0x40, &PX888); fillc(s, 0x0000ff); fillc(s, 0x123456, rect(0, 0, 8, 16)); s.ok("SetColorKey", {8, put<u32[2]>({0x123456, 0x123456})});
      for (u32 c : {0x404040u, 0x808080u, 0xc0c0c0u}) {
          fillc(rt, c, rect(0, 200, 100, 240));
          rt.ok("BltFast", {0, 200, s.o, 0, 1}); rt.ok("BltFast", {20, 200, s.o, 0, 0}); rt.ok("Blt", {rect(40, 200, 72, 232), s.o, 0, 0, 0});
          PX(2, 205, c); PX(10, 205, 0x0000ff); PX(22, 205, 0x123456); PX(44, 205, 0x123456); PX(68, 205, 0x0000ff); PX(90, 205, c);
      }
      dq(quad(90, 230, 100, 240, 0xffffffff)); PX(95, 235, 0xffffff); PX(10, 205, 0x0000ff); }
    rt.ok("GetDC", {outp}); CHECK((r32(dc_bits + 5 * dc_pitch + 20) & 0xffffff) == 0xff0000);
    for (int y = 80; y < 90; y++) for (int x = 80; x < 90; x++) w32(dc_bits + y * dc_pitch + x * 4, 0xffff00);
    rt.ok("ReleaseDC", {r32(outp)}); w32(outp, 0);
    fillc(rt, 0x00ffff, rect(200, 0, 220, 20));
    dq(quad(100, 100, 120, 120, 0xffffffff));
    dev.ok("EndScene");
    u64 f0 = g_frames; front.ok("Flip", {0, 8}); CHECK(g_frames == f0 + 1);
    std::vector<u32> img; int w, h; REQUIRE(host_capture(img, w, h));
    CHECK(w == 256 * cfg.scale && h == 256 * cfg.scale);
    auto at_ = [&](int x, int y) { return img[(y * cfg.scale + cfg.scale / 2) * w + x * cfg.scale + cfg.scale / 2] & 0xffffff; };
    CHECK(near_(at_(5, 5), 0xff0000)); CHECK(near_(at_(25, 25), 0x00ff00)); CHECK(near_(at_(52, 55), 0xff0000)); CHECK(near_(at_(62, 55), 0x0000ff));
    CHECK(near_(at_(85, 85), 0xffff00)); CHECK(near_(at_(110, 110), 0xffffff)); CHECK(near_(at_(210, 10), 0x00ffff)); CHECK(near_(at_(175, 160), 0x0000ff));
    // second frame after flip
    clr(0x00ff00); front.ok("Flip", {0, 8}); REQUIRE(host_capture(img, w, h)); CHECK(near_(at_(5, 5), 0x00ff00));
    CHECK(dev("Release") == 0);
    rt("Release"); CHECK(front("Release") == 0);
}

// ---------------- legacy interfaces ----------------
static u32 cb_legacy;
static void test_legacy(int v) {
    dsz = v == 3 ? 124 : 108; ST = v == 3 ? "IDirectDrawSurface4" : "IDirectDrawSurface";
    REQUIRE(api("DirectDrawCreate", {0, outp, 0}) == 0);
    I d1 = get("IDirectDraw");
    dd = v == 3 ? qi(d1, 0x9c59509a, "IDirectDraw4") : d1;
    I d3 = v == 1 ? qi(dd, 0x3BBA0080, "IDirect3D") : v == 2 ? qi(dd, 0x6aae1ec1, "IDirect3D2") : qi(dd, 0xbb223240, "IDirect3D3");
    ndev = 0; hal = false; d3.ok("EnumDevices", {cb_legacy, u32(v)}); CHECK(ndev >= 2 && hal);
    u32 fds = galloc(92), fdr = galloc(600); w32(fds, 92); w32(fds + 4, 4); w32(fds + 8, 1); w32(fdr, 20 + 2 * (v == 1 ? 172 : v == 2 ? 204 : 252));
    d3.ok("FindDevice", {fds, fdr}); CHECK(r32(fdr + 4) == 0x84E63dE0 && r32(fdr + 28) == 2);
    rt = surf(dd, 256, 256, 0x2040, &PX888);
    u32 zd = galloc(124); w32(zd, dsz); w32(zd + 8, 256); w32(zd + 12, 256); w32(zd + 104, 0x20000);
    if (v == 3) { w32(zd + 4, 0x1007); wr(zd + 72, Z16); } else { w32(zd + 4, 0x47); w32(zd + 24, 16); }
    dd.ok("CreateSurface", {zd, outp, 0}); I z = get(ST); rt.ok("AddAttachedSurface", {z.o});
    if (v == 1) dev = qi(rt, 0x84E63dE0, "IDirect3DDevice");
    else if (v == 2) { d3.ok("CreateDevice", {G(0x84E63dE0), rt.o, outp}); dev = get("IDirect3DDevice2"); }
    else { d3.ok("CreateDevice", {G(0x84E63dE0), rt.o, outp, 0}); dev = get("IDirect3DDevice3"); }
    u32 c1 = galloc(256), c2 = galloc(256); w32(c1, 252); w32(c2, 252); dev.ok("GetCaps", {c1, c2}); CHECK(r32(c1 + 8) == 2);
    nfmt = 0; dev.ok("EnumTextureFormats", {cb_fmt, 0}); CHECK(nfmt >= 4);
    d3.ok("CreateViewport", {outp, 0}); I vp = get(v == 1 ? "IDirect3DViewport" : v == 2 ? "IDirect3DViewport2" : "IDirect3DViewport3");
    dev.ok("AddViewport", {vp.o});
    if (v == 1) vp.ok("SetViewport", {put<u32[11]>({44, 0, 0, 256, 256, U(128), U(128), U(1), U(1), 0, 0})});
    else { vp.ok("SetViewport2", {put<u32[11]>({44, 0, 0, 256, 256, U(-2), U(2), U(4), U(4), U(0), U(1)})}); dev.ok("SetCurrentViewport", {vp.o}); }
    auto mkmat = [&](float r, float g, float b) {
        d3.ok("CreateMaterial", {outp, 0}); I m = get(v == 1 ? "IDirect3DMaterial" : "IDirect3DMaterial2");
        u32 p = galloc(80); w32(p, 80); wr(p + 4, std::array<float, 4>{r, g, b, 1}); m.ok("SetMaterial", {p});
        m.ok("GetHandle", {dev.o, outp}); u32 h = r32(outp); w32(outp, 0); return h;
    };
    vp.ok("SetBackground", {mkmat(0, 0, 1)});
    u32 red = mkmat(1, 0, 0);
    vp.ok("Clear", {1, rect(0, 0, 256, 256), 3}); PX(5, 5, 0x0000ff);
    d3.ok("CreateLight", {outp, 0}); I li = get("IDirect3DLight");
    u32 L = galloc(80); w32(L, v == 1 ? 76 : 80); w32(L + 4, 3); wr(L + 8, std::array<float, 4>{1, 1, 1, 1}); wr<float>(L + 44, 1); w32(L + 76, 1);
    li.ok("SetLight", {L}); vp.ok("AddLight", {li.o});
    // texture
    I ts_ = tex32(8, 8, [](int, int) { return 0x07e0; }, P565), td = surf(dd, 8, 8, 0x1000, &P565);
    const char* TT = v == 1 ? "IDirect3DTexture" : "IDirect3DTexture2"; u32 tg = v == 1 ? 0x2CDCD9E0 : 0x93281502;
    I a = qi(ts_, tg, TT), b = qi(td, tg, TT); b.ok("Load", {a.o});
    b.ok("GetHandle", {dev.o, outp}); u32 th = r32(outp); w32(outp, 0);
    dev.ok("BeginScene");
    if (v == 1) {
        u32 desc = put<u32[5]>({20, 1, 0, 4096, 0});
        dev.ok("CreateExecuteBuffer", {desc, outp, 0}); I eb = get("IDirect3DExecuteBuffer");
        eb.ok("Lock", {desc}); u32 base = r32(desc + 16);
        float nv[24] = {-1, 1, .5f, 0, 0, -1, 0, 0, 0, 1, .5f, 0, 0, -1, 0, 0, -1, 0, .5f, 0, 0, -1, 0, 0};
        memcpy(MEM + base, nv, 96);
        TL tl[3] = {{128, 128, .5f, 1, ~0u, 0, 0, 0}, {256, 128, .5f, 1, ~0u, 0, 1, 0}, {128, 256, .5f, 1, ~0u, 0, 0, 1}};
        memcpy(MEM + base + 96, tl, 96);
        dev.ok("CreateMatrix", {outp}); u32 mh = r32(outp); w32(outp, 0); dev.ok("SetMatrix", {mh, put(M4{})});
        u32 p = base + 256;
        auto ins = [&](u8 op, u8 sz, u16 n, std::vector<u32> d) { w8(p, op); w8(p + 1, sz); w16(p + 2, n); p += 4; for (u32 x : d) { w32(p, x); p += 4; } };
        ins(6, 8, 1, {1, mh}); ins(7, 8, 1, {1, red}); ins(8, 8, 1, {22, 1});
        ins(9, 16, 2, {0, 0, 3, 0, 2, 3 | 3 << 16, 3, 0});
        ins(3, 8, 1, {0 | 1 << 16, 2});
        ins(8, 8, 1, {1, th});
        ins(3, 8, 1, {3 | 4 << 16, 5});
        ins(11, 0, 0, {});
        eb.ok("Unlock");
        eb.ok("SetExecuteData", {put<u32[12]>({48, 0, 6, 256, p - base - 256})});
        dev.ok("Execute", {eb.o, vp.o, 1});
        PX(10, 10, 0xff0000); PX(140, 140, 0x00ff00); PX(200, 20, 0x0000ff);
    } else {
        u32 fv = v == 2 ? 1 : 0x112, ft = v == 2 ? 3 : 0x1c4;
        dev.ok("SetLightState", {1, red});
        // clip space spans -2..2, so x in 0..1 covers the third quarter.
        struct DV { NV n; float u, v; };
        u32 p = putv<DV>({{{0, 2, .5f, 0, 0, -1}, 0, 0}, {{1, 2, .5f, 0, 0, -1}, 0, 0}, {{0, 0, .5f, 0, 0, -1}, 0, 0}});
        dev.ok("DrawPrimitive", {4, fv, p, 3, 0});
        PX(135, 10, 0xff0000); PX(200, 10, 0x0000ff);
        if (v == 2) rs(1, th); else dev.ok("SetTexture", {0, b.o});
        auto q = quad(0, 128, 64, 192, 0xff808080);
        dev.ok("Begin", {5, ft, 0}); for (auto& t : q) dev.ok("Vertex", {put(t)}); dev.ok("End", {0});
        PX(20, 150, 0x008000);
        rs(21, 1);
        q = quad(64, 128, 128, 192, 0xff808080);
        dev.ok("BeginIndexed", {5, ft, putv(q), 4, 0}); for (u32 i = 0; i < 4; i++) dev.ok("Index", {i}); dev.ok("End", {0});
        PX(80, 150, 0x00ff00);
        if (v == 3) {
            d3.ok("CreateVertexBuffer", {put<u32[4]>({16, 0, 0x1c4, 4}), outp, 0, 0}); I vb = get("IDirect3DVertexBuffer");
            vb.ok("Lock", {0, outp, 0}); q = quad(128, 128, 192, 192, ~0u); memcpy(MEM + r32(outp), q.data(), 128); vb.ok("Unlock");
            dev.ok("DrawIndexedPrimitiveVB", {4, vb.o, put<u16[3]>({0, 1, 2}), 3, 0}); PX(135, 135, 0x00ff00);
            vp.ok("Clear2", {1, rect(0, 0, 256, 256), 1, 0x123456, U(1), 0}); PX(5, 5, 0x123456);
        }
    }
    dev.ok("EndScene");
    dev("Release"); rt("Release");
}

int main(int argc, char** argv) {
    MEM = (u8*)mmap(nullptr, 0x40000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    static Thread th; cur = &th; th.in_api = "test";
    cfg.headless = true; cfg.scale = argc > 1 ? atoi(argv[1]) : 1; cfg.msaa = argc > 2 ? atoi(argv[2]) : 1; cfg.upscale = "off";
    host_init("d3d test", true);
    init_ddraw();
    outp = galloc(16);
    cb_fmt = api_thunk("cb", 2, [](const Args& a) -> u32 { nfmt++; CHECK(r32(a[0]) == 32 || r32(a[0]) == 108); return 1; });
    cb_dev7 = api_thunk("cb7", 4, [](const Args& a) -> u32 { ndev++; if (r32(a[2]) & 0x80000) hal = true; return 1; });
    cb_legacy = api_thunk("cbl", 6, [](const Args& a) -> u32 {
        ndev++; u32 want = a[5] == 1 ? 172 : a[5] == 2 ? 204 : 252; CHECK(r32(a[3]) == want && r32(a[4]) == want);
        if (r32(a[3] + 8)) { hal = true; CHECK(r32(a[0]) == 0x84E63dE0); } else CHECK(r32(a[4] + 8));
        return 1; });
    test_dd7();
    test_d3d7();
    for (int v = 1; v <= 3; v++) test_legacy(v);
    printf("d3d tests (scale %d, msaa %d): %d checks, %d failures\n", cfg.scale, cfg.msaa, g_checks, g_fails);
    return g_fails ? 1 : 0;
}

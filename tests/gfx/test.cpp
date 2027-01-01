// Standalone graphics tests: drives Glide through its registered exports with stubbed runtime services.
#include "rt.h"
#include "host.h"
#include "host/hostint.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <pthread.h>
#include <sstream>
#include <sys/mman.h>
#include <unistd.h>

static int g_checks, g_fails;
#define CHECK(x) do { g_checks++; if (!(x)) { g_fails++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define REQUIRE(x) do { g_checks++; if (!(x)) { fprintf(stderr, "%s:%d: REQUIRE failed: %s\n", __FILE__, __LINE__, #x); _exit(1); } } while (0)

// ---------------- runtime stubs ----------------
u8* MEM;
Config cfg;
bool g_verbose;
int g_screen_w = 640, g_screen_h = 480;
static u64 clock_us = 10000000, slept_ms;
u64 now_us() { return clock_us; }
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
void fatal(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); _exit(2); }
void sched_sleep(u32 ms) { slept_ms += ms; clock_us += ms * 1000; }
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> f) { ticks.push_back(f); }
static void tick(u32 ms = 20) { clock_us += ms * 1000; for (auto& f : ticks) f(); }
void set_screen(int w, int h) { g_screen_w = w; g_screen_h = h; }
static u32 heap = 0x100000;
u32 galloc(u32 n) { u32 p = heap; heap += (n + 15) & ~15u; memset(MEM + p, 0, n); return p; }
void gfree(u32) {}
void gstrcpy(u32 d, const std::string& s, u32 cap) { if (d && cap) { u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0; } }
static std::map<std::string, std::vector<u8>> files;
bool vfs_load(const std::string& p, std::vector<u8>& out) { auto it = files.find(p); if (it == files.end()) return false; out = it->second; return true; }

void gl_game_config() {}
struct Api { ApiFn fn; int n; std::string full; };
static std::map<std::string, Api>& apis3() { static std::map<std::string, Api> m; return m; }
static std::vector<Api> thunks;
u32 api_thunk(const char* name, int n, ApiFn fn) { thunks.push_back({fn, n, name}); return TRAP_BASE + 4 * u32(thunks.size() - 1); }
static std::map<std::string, Api>& apis() { static std::map<std::string, Api> m; return m; }
void api_def(const char* dll, const char* name, int n, ApiFn fn) {
    std::string s = name;
    size_t at = s.find('@');
    bool g3 = !strcmp(dll, "glide3x.dll");
    REQUIRE((g3 || !strcmp(dll, "glide2x.dll")) && s[0] == '_' && at != s.npos);
    REQUIRE(atoi(s.c_str() + at + 1) == n * 4);
    std::string k = s.substr(1, at - 1);
    auto& m = g3 ? apis3() : apis();
    REQUIRE(!m.count(k));
    m[k] = {fn, n, s};
}
static u32 SP = 0x80000;
static u32 call(const char* n, std::initializer_list<u32> args = {}) {
    auto it = apis().find(n);
    if (it == apis().end()) fatal("no export %s", n);
    if (int(args.size()) != it->second.n) fatal("%s takes %d args", n, it->second.n);
    int i = 0;
    for (u32 v : args) w32(SP + 4 * i++, v);
    return it->second.fn(Args{nullptr, SP});
}
static u32 F(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static u32 put(const void* p, u32 n) { u32 a = galloc(n); memcpy(MEM + a, p, n); return a; }

// ---------------- images ----------------
static std::string outdir;
struct Img { std::vector<u32> p; int w = 0, h = 0; u32 at(int x, int y) const { return p[y * w + x] & 0xffffff; } };
static Img img;
static void png(const std::string& name, const Img& m) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef dp = CGDataProviderCreateWithData(nullptr, m.p.data(), m.p.size() * 4, nullptr);
    CGImageRef im = CGImageCreate(m.w, m.h, 8, 32, m.w * 4, cs, (CGBitmapInfo)((uint32_t)kCGBitmapByteOrder32Little | (uint32_t)kCGImageAlphaNoneSkipFirst), dp, nullptr, false, kCGRenderingIntentDefault);
    std::string path = outdir + "/" + name + ".png";
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path.c_str(), path.size(), false);
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    REQUIRE(d);
    CGImageDestinationAddImage(d, im, nullptr);
    CHECK(CGImageDestinationFinalize(d));
    CFRelease(d); CFRelease(url); CGImageRelease(im); CGDataProviderRelease(dp); CGColorSpaceRelease(cs);
}
static void capture() { REQUIRE(host_capture(img.p, img.w, img.h)); }
static void swap() { call("grBufferSwap", {0}); capture(); }
// Sample at native guest coordinates.
static u32 px(float x, float y) { return img.at(int(x * img.w / g_screen_w), int(y * img.h / g_screen_h)); }
static int ch(u32 c, int i) { return c >> (16 - 8 * i) & 255; }
static bool near_(u32 a, u32 b, int tol) { for (int i = 0; i < 3; i++) if (abs(ch(a, i) - ch(b, i)) > tol) return false; return true; }
static void expect(int line, float x, float y, u32 want, int tol) {
    g_checks++;
    u32 got = px(x, y);
    if (!near_(got, want, tol)) { g_fails++; fprintf(stderr, "line %d: pixel(%g,%g) = %06x, want %06x\n", line, x, y, got, want & 0xffffff); }
}
#define PX(x, y, c) expect(__LINE__, x, y, c, 3)
#define PXT(x, y, c, t) expect(__LINE__, x, y, c, t)

// ---------------- glide helpers ----------------
struct V { float x, y, z, r, g, b, ooz, a, oow, s, t, w0, s1, t1, w1; };
static V vtx(float x, float y, u32 c = 0xffffff, float a = 255) {
    V v{}; v.x = x; v.y = y; v.r = ch(c, 0); v.g = ch(c, 1); v.b = ch(c, 2); v.a = a; v.oow = 1; return v;
}
static const u32 VB = 0x90000, SCR = 0xa0000;
static void tri(V a, V b, V c) {
    V v[3] = {a, b, c}; memcpy(MEM + VB, v, sizeof v);
    call("grDrawTriangle", {VB, VB + 60, VB + 120});
}
static void quad(V a, V b, V c, V d) { tri(a, b, c); tri(a, c, d); }
static void rect(float x, float y, float w, float h, u32 c, float a = 255, float z = 0, float oow = 1) {
    V v[4] = {vtx(x, y, c, a), vtx(x + w, y, c, a), vtx(x + w, y + h, c, a), vtx(x, y + h, c, a)};
    for (auto& q : v) { q.ooz = z; q.oow = oow; }
    quad(v[0], v[1], v[2], v[3]);
}
static void trect(float x, float y, float w, float h, float s1 = 256, float t1 = 256, u32 c = 0xffffff) {
    V v[4] = {vtx(x, y, c), vtx(x + w, y, c), vtx(x + w, y + h, c), vtx(x, y + h, c)};
    v[1].s = v[2].s = s1; v[2].t = v[3].t = t1;
    quad(v[0], v[1], v[2], v[3]);
}
static void clear(u32 c = 0, u32 z = 0xffff) { call("grBufferClear", {c, 255, z}); }
static void reset() {
    call("grDisableAllEffects");
    call("grClipWindow", {0, 0, u32(g_screen_w), u32(g_screen_h)});
    call("grColorMask", {1, 0});
    call("grCullMode", {0});
    call("grSstOrigin", {0});
    call("grHints", {0, 0});
    call("grRenderBuffer", {1});
    call("grConstantColorValue", {0xffffffff});
    call("guColorCombineFunction", {2});
    call("guAlphaSource", {1});
    call("grDepthBufferFunction", {1});
    call("grDepthMask", {1});
    call("guTexCombineFunction", {0, 1});
    call("guTexCombineFunction", {1, 0});
    for (u32 t = 0; t < 2; t++) {
        call("grTexFilterMode", {t, 0, 0});
        call("grTexClampMode", {t, 1, 1});
        call("grTexMipMapMode", {t, 0, 0});
        call("grTexLodBiasValue", {t, F(0)});
    }
}
static u16 c565(u32 c) { return (c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 0x1f); }
static u32 tinfo(int sm, int lg, int asp, int fmt, u32 data) {
    u32 i[5] = {u32(sm), u32(lg), u32(asp), u32(fmt), data};
    return put(i, 20);
}
static u32 texaddr;
static u32 tex(int lg, int fmt, const void* d, u32 n, int asp = 3, int sm = -1, u32 tmu = 0, u32 addr = ~0u) {
    if (sm < 0) sm = lg;
    u32 info = tinfo(sm, lg, asp, fmt, put(d, n));
    u32 need = call("grTexTextureMemRequired", {3, info});
    REQUIRE(need > 0);
    if (addr == ~0u) { addr = texaddr; texaddr += need; }
    call("grTexDownloadMipMap", {tmu, addr, 3, info});
    call("grTexSource", {tmu, addr, 3, info});
    return addr;
}
static u32 solid(u32 c, u32 tmu = 0, u32 addr = ~0u) {
    std::vector<u16> d(64, c565(c));
    return tex(5, 10, d.data(), 128, 3, -1, tmu, addr);
}
static void decal() { call("guColorCombineFunction", {4}); }

// ---------------- tests ----------------
static void test_exports() {
    std::istringstream in("_grAADrawLine@8 _grAADrawTriangle@24 _grAlphaBlendFunction@16 _grAlphaCombine@20 _grAlphaTestFunction@4 _grAlphaTestReferenceValue@4 _grBufferClear@12 _grBufferSwap@4 _grChromakeyMode@4 _grChromakeyValue@4 _grClipWindow@16 _grColorCombine@20 _grColorMask@8 _grConstantColorValue@4 _grCullMode@4 _grDepthBiasLevel@4 _grDepthBufferFunction@4 _grDepthBufferMode@4 _grDepthMask@4 _grDisableAllEffects@0 _grDitherMode@4 _grDrawLine@8 _grDrawPoint@4 _grDrawTriangle@12 _grDrawPolygon@12 _grDrawPolygonVertexList@8 _grDrawPlanarPolygonVertexList@8 _guDrawTriangleWithClip@12 _grFogColorValue@4 _grFogMode@4 _grFogTable@4 _grGammaCorrectionValue@4 _grGlideGetVersion@4 _grGlideInit@0 _grGlideShutdown@0 _grHints@8 _grLfbLock@24 _grLfbReadRegion@28 _grLfbUnlock@8 _grLfbWriteRegion@32 _grRenderBuffer@4 _grSstIdle@0 _grSstIsBusy@0 _grSstQueryBoards@4 _grSstQueryHardware@4 _grSstSelect@4 _grSstStatus@0 _grSstVRetraceOn@0 _grSstWinClose@0 _grSstWinOpen@28 _grSstScreenWidth@0 _grSstScreenHeight@0 _grSstControl@4 _grBufferNumPending@0 _grErrorSetCallback@4 _grTexCalcMemRequired@16 _grTexTextureMemRequired@8 _grTexClampMode@12 _grTexCombine@28 _grTexCombineFunction@8 _grTexDownloadMipMap@16 _grTexDownloadMipMapLevel@32 _grTexDownloadTable@12 _grTexFilterMode@12 _grTexLodBiasValue@8 _grTexMaxAddress@4 _grTexMinAddress@4 _grTexMipMapMode@12 _grTexSource@16 _guFogGenerateExp@8 _guFogGenerateExp2@8 _guFogGenerateLinear@12 _guColorCombineFunction@4 _guAlphaSource@4 _guTexCombineFunction@8");
    std::string s;
    while (in >> s) {
        auto it = apis().find(s.substr(1, s.find('@') - 1));
        if (it == apis().end() || it->second.full != s) fprintf(stderr, "missing %s\n", s.c_str());
        CHECK(it != apis().end() && it->second.full == s);
    }
    printf("%zu exports registered\n", apis().size());
}

static void open_win(u32 res = 7, u32 origin = 0) {
    REQUIRE(call("grSstWinOpen", {0, res, 0, 0, origin, 2, 1}));
    texaddr = 0;
    reset();
}

static void test_device() {
    call("grGlideInit");
    call("grGlideGetVersion", {SCR});
    CHECK(!strncmp(gstr(SCR), "2.", 2));
    CHECK(call("grSstQueryBoards", {SCR}) && r32(SCR) == 1);
    CHECK(call("grSstQueryHardware", {SCR}) && r32(SCR) == 1 && r32(SCR + 8) == 4 && r32(SCR + 16) == 2);
    call("grSstSelect", {0});
    open_win(3);
    CHECK(g_screen_w == 512 && g_screen_h == 384 && call("grSstScreenWidth") == 512);
    call("grSstWinClose");
    open_win();
    CHECK(g_screen_w == 640 && g_screen_h == 480 && call("grSstScreenHeight") == 480);
    clear(0x336699);
    swap();
    CHECK(img.w == 1920 && img.h == 1440);
    PX(320, 240, 0x336699);
    // pacing
    slept_ms = 0;
    u64 t0 = clock_us;
    call("grBufferSwap", {1});
    for (int i = 0; i < 30; i++) { clock_us += 3000; call("grBufferSwap", {1}); }
    CHECK(slept_ms > 300 && clock_us - t0 > 480000 && clock_us - t0 < 530000);
    slept_ms = 0;
    call("grBufferSwap", {0}); call("grBufferSwap", {0});
    CHECK(slept_ms == 0);
    CHECK(call("grBufferNumPending") == 0 && call("grSstIsBusy") == 0);
}

// Floor plane: world y = 1 below the eye, w from 1 to 9.
static void test_perspective() {
    reset(); clear(0x101830);
    std::vector<u16> d;
    for (int l = 0; l <= 8; l++) {
        int n = 256 >> l;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                int cx = (x * 256 / n) / 64, cy = (y * 256 / n) / 64;
                u32 c = (cx + cy) & 1 ? 0xffffff : 0xff0000;
                if (l >= 6) c = 0xff8080;
                d.push_back(c565(c));
            }
    }
    tex(0, 10, d.data(), d.size() * 2, 3, 8);
    decal();
    call("grTexClampMode", {0, 0, 0});
    auto P = [](float X, float W) {
        V v = vtx(320 + 300 * X / W, 60 + 400 / W);
        v.oow = 1 / W; v.s = (X + 4) * 128 / W; v.t = (W - 1) * 128 / W;
        return v;
    };
    quad(P(-4, 9), P(4, 9), P(4, 1), P(-4, 1));
    swap();
    int ok = 0, n = 0;
    for (float W = 1.25f; W < 5; W += 0.5f)
        for (float X = -1.75f; X < 2; X += 0.5f) {
            float sx = 320 + 300 * X / W, sy = 60 + 400 / W;
            if (sx < 2 || sx > 638 || sy > 478) continue;
            int cx = int((X + 4) * 2), cy = int((W - 1) * 2);
            n++; ok += near_(px(sx, sy), (cx + cy) & 1 ? 0xffffff : 0xff0000, 8);
        }
    CHECK(n > 30 && ok == n);
    PX(10, 20, 0x101830);
    png("perspective", img);

    // filtered + mipmapped version for inspection
    clear(0x101830);
    call("grTexFilterMode", {0, 1, 1});
    call("grTexMipMapMode", {0, 1, 0});
    quad(P(-4, 9), P(4, 9), P(4, 1), P(-4, 1));
    swap();
    png("perspective_mip", img);

    // mip selection
    clear();
    u32 mm = call("guTexCreateColorMipMap");
    u32 info = tinfo(8, 0, 3, 10, mm);
    call("grTexDownloadMipMap", {0, 0x200000, 3, info});
    call("grTexSource", {0, 0x200000, 3, info});
    call("grTexFilterMode", {0, 0, 0});
    call("grTexClampMode", {0, 0, 0});
    float sc = float(img.w) / 640;
    trect(0, 0, 100, 100, 50 * sc, 50 * sc);  // magnified
    call("grTexLodBiasValue", {0, F(1.5f)});
    trect(100, 0, 100, 100, 100 * sc, 100 * sc);
    call("grTexLodBiasValue", {0, F(2.5f)});
    trect(200, 0, 100, 100, 100 * sc, 100 * sc);
    swap();
    PX(50, 50, 0xff0000); PX(150, 50, 0x00ff00); PX(250, 50, 0x0000ff);
}

static u32 mixc(u32 a, u32 b, float f) {
    u32 o = 0;
    for (int i = 0; i < 3; i++) o = o << 8 | u32(lroundf(ch(a, i) * f + ch(b, i) * (1 - f)));
    return o;
}
static u32 blendc(u32 s, u32 d, int sf, int df, float a) {
    u32 o = 0;
    for (int i = 0; i < 3; i++) {
        float S = ch(s, i) / 255.f, D = ch(d, i) / 255.f;
        auto f = [&](int k, float other) -> float {
            switch (k) { case 0: return 0; case 1: return a; case 2: return other; case 3: return 1; case 4: return 1;
                         case 5: return 1 - a; case 6: return 1 - other; case 7: return 0; }
            return 0;
        };
        float v = std::min(1.f, S * f(sf, D) + D * f(df, S));
        o = o << 8 | u32(lroundf(v * 255));
    }
    return o;
}

static void test_blend() {
    reset();
    const u32 D = 0x406080, S = 0xc08040;
    clear(D);
    for (int s = 0; s < 8; s++)
        for (int d = 0; d < 8; d++) {
            call("grAlphaBlendFunction", {u32(s), u32(d), 4, 0});
            rect(s * 60 + 4, d * 60 + 4, 52, 52, S, 102);
        }
    // gradient strip
    call("grAlphaBlendFunction", {1, 5, 4, 0});
    quad(vtx(500, 20, 0xff0000, 0), vtx(620, 20, 0x00ff00, 0), vtx(620, 460, 0x00ff00, 255), vtx(500, 460, 0xff0000, 255));
    swap();
    for (int s = 0; s < 8; s++)
        for (int d = 0; d < 8; d++) PXT(s * 60 + 30, d * 60 + 30, blendc(S, D, s, d, 0.4f), 4);
    PXT(560, 240, mixc(0x808000, D, 0.5f), 5);
    png("blend", img);

    // pre-fog colour blend and alpha saturation
    reset(); clear(D);
    call("grFogMode", {1}); call("grFogColorValue", {0});
    call("grAlphaBlendFunction", {4, 15, 4, 0});
    rect(0, 0, 100, 100, 0x808080, 255);  // fully fogged -> black + D*0.5
    call("grFogMode", {0});
    call("grAlphaBlendFunction", {15, 4, 4, 0});
    rect(100, 0, 100, 100, S, 128);  // dst alpha 1 -> src factor 0
    swap();
    PX(50, 50, 0x203040); PX(150, 50, D);

    // alpha buffer
    reset();
    call("grColorMask", {1, 1});
    call("grBufferClear", {D, 0, 0xffff});
    call("grAlphaBlendFunction", {3, 7, 0, 4});
    rect(0, 0, 100, 100, S);
    call("grAlphaBlendFunction", {4, 0, 4, 0});
    rect(100, 0, 100, 100, D, 255);
    call("grAlphaBlendFunction", {3, 7, 0, 4});
    rect(100, 0, 100, 100, S);
    swap();
    PX(50, 50, D); PX(150, 50, S);
    reset();
}

static float fogw(int i) { return float(pow(2.0, 3.0 + (i >> 2))) / (8 - (i & 3)); }
static void test_fog() {
    reset(); clear();
    call("guFogGenerateLinear", {SCR, F(2), F(64)});
    u8 tab[64]; memcpy(tab, MEM + SCR, 64);
    CHECK(tab[0] == 0 && tab[4] == 0 && tab[24] == 255 && tab[63] == 255);
    CHECK(abs(tab[20] - int((32 - 2) / 62.f * 255)) <= 1);
    call("grFogTable", {SCR});
    call("grFogColorValue", {0x8090c0});
    call("grFogMode", {2});
    for (int i = 0; i < 16; i++) rect(i * 40, 0, 40, 200, 0xc04020, 255, 0, 1 / fogw(i + 2 + i / 2));
    // perspective strip
    V a = vtx(0, 220, 0x20c040), b = vtx(640, 220, 0x20c040), c = vtx(640, 400, 0x20c040), d = vtx(0, 400, 0x20c040);
    a.oow = d.oow = 1; b.oow = c.oow = 1 / 64.f;
    quad(a, b, c, d);
    call("grFogMode", {1});
    rect(0, 420, 100, 50, 0xc04020, 128);
    call("grFogMode", {3});
    rect(100, 420, 100, 50, 0xc04020, 255, 0x8000);
    swap();
    for (int i = 0; i < 16; i++) PXT(i * 40 + 20, 100, mixc(0x8090c0, 0xc04020, tab[i + 2 + i / 2] / 255.f), 4);
    // fog follows the perspective-correct w
    PX(320, 300, 0x20c040);
    {
        float x = 630.5f, w = 1 / (1 + (1 / 64.f - 1) * x / 640);
        float wf = (floorf(log2f(w)) + 2 - 2 / (w / exp2f(floorf(log2f(w))))) * 4;
        int i = int(wf);
        float f = (tab[i] + (tab[i + 1] - tab[i]) * (wf - i)) / 255;
        PXT(x, 300, mixc(0x8090c0, 0x20c040, f), 8);
    }
    PXT(50, 440, mixc(0x8090c0, 0xc04020, 128 / 255.f), 4);
    PXT(150, 440, mixc(0x8090c0, 0xc04020, 128 / 255.f), 4);
    png("fog", img);
    call("guFogGenerateExp", {SCR, F(0.01f)});
    CHECK(r8(SCR) < 10 && r8(SCR + 63) == 255 && r8(SCR + 30) > r8(SCR + 20));
    call("guFogGenerateExp2", {SCR, F(0.01f)});
    CHECK(r8(SCR) < 5 && r8(SCR + 63) >= 254);
}

static void test_depth() {
    reset();
    call("grDepthBufferMode", {1});
    clear(0x202020);
    // intersecting planes
    V a = vtx(40, 40, 0xff4040), b = vtx(300, 40, 0xff4040), c = vtx(300, 300, 0xff4040), d = vtx(40, 300, 0xff4040);
    a.ooz = d.ooz = 10000; b.ooz = c.ooz = 50000;
    quad(a, b, c, d);
    rect(80, 80, 180, 180, 0x4040ff, 255, 30000);
    // near drawn before far
    rect(340, 40, 100, 100, 0x00ff00, 255, 1000);
    rect(390, 90, 100, 100, 0xffff00, 255, 2000);
    // bias pulls a coplanar decal forward
    call("grDepthBiasLevel", {u32(-10)});
    rect(350, 50, 20, 20, 0xffffff, 255, 1000);
    call("grDepthBiasLevel", {0});
    rect(350, 100, 20, 20, 0xffffff, 255, 1000);  // LESS fails
    call("grDepthBufferFunction", {2});
    rect(380, 50, 20, 20, 0xff00ff, 255, 1000);
    call("grDepthBufferFunction", {1});
    call("grDepthMask", {0});
    rect(520, 40, 80, 80, 0x00ffff, 255, 1000);
    call("grDepthMask", {1});
    rect(540, 60, 40, 40, 0xff8000, 255, 5000);
    // depth readback
    CHECK(call("grLfbReadRegion", {2, 350, 120, 1, 1, 2, SCR}));
    CHECK(abs(int(r16(SCR)) - 1000) <= 1);
    swap();
    PX(120, 170, 0xff4040); PX(220, 170, 0x4040ff);
    PX(410, 120, 0x00ff00); PX(470, 170, 0xffff00);
    PX(360, 60, 0xffffff); PX(360, 110, 0x00ff00); PX(390, 60, 0xff00ff);
    PX(560, 80, 0xff8000);
    png("depth", img);

    // W buffer
    call("grDepthBufferMode", {2});
    clear();
    rect(0, 0, 200, 200, 0xff0000, 255, 60000, 1 / 4.f);
    rect(100, 100, 200, 200, 0x00ff00, 255, 100, 1 / 8.f);
    rect(150, 150, 50, 50, 0x0000ff, 255, 60000, 1 / 2.f);
    CHECK(call("grLfbReadRegion", {2, 10, 10, 1, 1, 2, SCR}));
    CHECK(abs(int(r16(SCR)) - 8192) <= 2);
    // depth-only clear inside a clip window
    call("grClipWindow", {0, 0, 50, 50});
    call("grColorMask", {0, 0});
    clear(0x123456);
    call("grColorMask", {1, 0});
    rect(0, 0, 100, 100, 0xffffff, 255, 0, 1 / 100.f);
    swap();
    PX(120, 120, 0xff0000); PX(250, 250, 0x00ff00); PX(175, 175, 0x0000ff);
    PX(25, 25, 0xffffff); PX(75, 75, 0xff0000);
    reset();
}

static void test_chroma() {
    reset(); clear(0x204080);
    std::vector<u16> d(64 * 64);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float r = hypotf(x - 31.5f, y - 31.5f);
            d[y * 64 + x] = r < 24 && r > 10 ? c565(0x00ff00) : c565(0xff00ff);
        }
    tex(2, 10, d.data(), d.size() * 2);
    decal();
    trect(20, 20, 180, 180);
    call("grChromakeyValue", {0xff00ff});
    call("grChromakeyMode", {1});
    trect(220, 20, 180, 180);
    call("grTexFilterMode", {0, 1, 1});
    trect(420, 20, 180, 180);
    call("guColorCombineFunction", {6});
    trect(20, 240, 180, 180, 256, 256, 0x808080);
    call("grChromakeyMode", {0});
    // alpha test
    std::vector<u16> e(64 * 64);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) e[y * 64 + x] = (x / 4) << 12 | 0xff0;
    tex(2, 12, e.data(), e.size() * 2);
    decal();
    call("guAlphaSource", {2});
    call("grAlphaTestFunction", {4});
    call("grAlphaTestReferenceValue", {128});
    trect(220, 240, 180, 180);
    call("grAlphaTestFunction", {1});
    trect(420, 240, 180, 180);
    swap();
    PX(25, 25, 0xff00ff); PX(110, 110, 0xff00ff);
    PX(225, 25, 0x204080); PX(310, 110, 0x204080); PX(310 + 48, 110, 0x00ff00);
    PX(425, 25, 0x204080); PX(510 + 48, 110, 0x00ff00);
    PX(25, 245, 0x204080); PX(110 + 48, 330, 0x008000);
    PX(240, 300, 0x204080); PX(380, 300, 0xffff00);
    PX(440, 300, 0xffff00); PX(580, 300, 0x204080);
    // no magenta fringe on the filtered sprite
    int fringe = 0;
    for (int y = 20 * 3; y < 200 * 3; y++)
        for (int x = 420 * 3; x < 600 * 3; x++) if (ch(img.at(x, y), 0) > 0x30) fringe++;
    CHECK(fringe == 0);
    png("chromakey", img);
    reset();
}

struct Lk { u32 p, stride; };
static Lk lock(u32 type, u32 buf, u32 mode = 0, u32 origin = 0, u32 pipe = 0) {
    w32(SCR, 20);
    REQUIRE(call("grLfbLock", {type, buf, mode, origin, pipe, SCR}));
    return {r32(SCR + 4), r32(SCR + 8)};
}
static void test_lfb() {
    reset(); clear(0x102030);
    // a gradient with sub-565 detail and a diagonal edge
    quad(vtx(0, 0, 0x400000), vtx(640, 0, 0x480000), vtx(640, 480, 0x480040), vtx(0, 480, 0x400040));
    tri(vtx(100, 100, 0x00ff00), vtx(400, 130, 0x00ff00), vtx(130, 400, 0x00ff00));
    swap();
    Img ref = img;
    call("grRenderBuffer", {0});
    Lk l = lock(1, 0, 0xff);
    CHECK(l.stride >= 1280 && r32(SCR + 12) == 0);
    CHECK(r16(l.p + 200 * l.stride + 150 * 2) == 0x07e0);
    for (int y = 150; y < 250; y++)
        for (int x = 150; x < 500; x++)
            if ((x / 10 + y / 10) & 1) w16(l.p + y * l.stride + x * 2, 0xffff);
    call("grLfbUnlock", {1, 0});
    tick();
    capture();
    PX(165, 155, 0xffffff); PX(155, 155, 0x00ff00);
    // everything outside the written pixels is untouched at full resolution
    int bad = 0, sc = img.w / 640;
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {
            int gx = x / sc, gy = y / sc;
            bool wr = gx >= 150 && gx < 500 && gy >= 150 && gy < 250 && ((gx / 10 + gy / 10) & 1);
            if (wr ? img.at(x, y) != 0xffffff : img.at(x, y) != ref.at(x, y)) bad++;
        }
    CHECK(bad == 0);
    // 3D drawn after the write covers it; a later write covers that
    rect(200, 180, 200, 40, 0x0000ff);
    std::vector<u32> blk(50 * 50, 0x00ff8000);
    CHECK(call("grLfbWriteRegion", {0, 300, 170, 4, 50, 50, 200, put(blk.data(), 10000)}));
    // write while the lock is still held becomes visible on tick
    l = lock(1, 0, 5, 1);
    for (int y = 0; y < 20; y++) for (int x = 0; x < 40; x++) w32(l.p + y * l.stride + x * 4, 0xff00ffff);
    tick();
    capture();
    PX(250, 200, 0x0000ff); PX(320, 200, 0xff8000); PX(10, 470, 0x00ffff);
    call("grLfbUnlock", {1, 0});
    // pipelined write with blending
    call("grAlphaBlendFunction", {1, 5, 4, 0});
    l = lock(1, 0, 5, 0, 1);
    for (int y = 300; y < 360; y++) for (int x = 400; x < 600; x++) w32(l.p + y * l.stride + x * 4, 0x80ffffff);
    call("grLfbUnlock", {1, 0});
    tick();
    capture();
    PXT(500, 330, mixc(0xffffff, ref.at(500 * sc, 330 * sc), 0.5f), 4);
    png("lfb", img);

    // reads
    CHECK(call("grLfbReadRegion", {0, 250, 200, 1, 1, 2, SCR}) && r16(SCR) == 0x001f);
    l = lock(0, 0);
    CHECK(r16(l.p + 200 * l.stride + 250 * 2) == 0x001f);
    call("grLfbUnlock", {0, 0});
    // RLE
    std::vector<u16> src(16, 0xf800);
    u32 s = put(src.data(), 32), o = galloc(64);
    CHECK(call("guEncodeRLE16", {o, s, 4, 4}) == 4);
    CHECK(call("grLfbWriteRegion", {0, 600, 10, 0x80, 4, 4, 0, o}));
    tick(); capture();
    PX(602, 12, 0xff0000);
    // repeated locks see intervening writes
    l = lock(1, 0); w16(l.p, 0x001f); call("grLfbUnlock", {1, 0});
    l = lock(0, 0); CHECK(r16(l.p) == 0x001f); call("grLfbUnlock", {0, 0});
    w16(SCR + 64, 0x07e0);
    call("grLfbWriteRegion", {0, 0, 0, 0, 1, 1, 2, SCR + 64});
    l = lock(1, 0); CHECK(r16(l.p) == 0x07e0); call("grLfbUnlock", {1, 0});
    l = lock(0, 0); Lk l2 = lock(1, 0);
    CHECK(l.p == l2.p);
    w16(l2.p, 0xf800);
    call("grLfbUnlock", {1, 0}); call("grLfbUnlock", {0, 0});
    l = lock(1, 0); CHECK(r16(l.p) == 0xf800); call("grLfbUnlock", {1, 0});
    // back buffer writes appear after swap
    reset(); clear();
    l = lock(1, 1);
    w16(l.p + 5 * l.stride + 10, 0xf800);
    call("grLfbUnlock", {1, 1});
    swap();
    PX(5.5f, 5.5f, 0xff0000); PX(6.5f, 5.5f, 0);
}

static void test_formats() {
    reset(); clear();
    decal();
    call("guAlphaSource", {2});
    call("grAlphaBlendFunction", {1, 0, 4, 0});  // output = rgb * a
    u32 pal[256] = {};
    pal[7] = 0x4080c0;
    call("grTexDownloadTable", {0, 2, put(pal, 1024)});
    u8 ncc[112] = {};
    ncc[3] = 100;
    s16 iv[3] = {50, -20, 0}, qv[3] = {0, 10, -50};
    memcpy(ncc + 16 + 6, iv, 6); memcpy(ncc + 40 + 12, qv, 6);
    call("grTexDownloadTable", {0, 0, put(ncc, 112)});
    struct { int f; u32 v, want; } T[] = {
        {0, 0xe3, 0xff00ff}, {1, 0x36, 150 << 16 | 90 << 8 | 50}, {2, 0x80, 0x404040}, {3, 0x80, 0x808080},
        {4, 0xf8, 0x888888}, {5, 7, 0x4080c0}, {8, 0xff1c, 0x00ff00}, {9, 0xff36, 150 << 16 | 90 << 8 | 50},
        {10, 0x07e0, 0x00ff00}, {11, 0xfc00, 0xff0000}, {11, 0x7c00, 0}, {12, 0x8fff, 0x888888},
        {13, 0xff60, 0x606060}, {14, 0xff07, 0x4080c0},
    };
    int i = 0;
    u32 p8 = 0;
    for (auto& t : T) {
        std::vector<u8> d;
        for (int k = 0; k < 64; k++) { d.push_back(t.v); if (t.f >= 8) d.push_back(t.v >> 8); }
        u32 a = tex(5, t.f, d.data(), d.size());
        if (t.f == 5) p8 = a;
        trect(i * 40, 0, 40, 40);
        i++;
    }
    // palette change after download, within the same frame
    call("grTexSource", {0, p8, 3, tinfo(5, 5, 3, 5, 0)});
    pal[7] = 0xff0000;
    call("grTexDownloadTable", {0, 2, put(pal, 1024)});
    trect(0, 50, 40, 40);
    // reuse of the same address
    u32 a = solid(0x00ff00);
    trect(50, 50, 40, 40);
    solid(0x0000ff, 0, a);
    trect(100, 50, 40, 40);
    // partial level download
    std::vector<u16> row(8 * 4, 0xffff);
    call("grTexDownloadMipMapLevelPartial", {0, a, 5, 5, 3, 10, 3, put(row.data(), 64), 4, 7});
    trect(150, 50, 40, 40);
    // aspect 2:1 (16x8) and 1:2 (8x16)
    std::vector<u16> w(128), h(128);
    for (int k = 0; k < 128; k++) { w[k] = k >= 64 ? 0xf800 : 0x001f; h[k] = (k & 7) >= 4 ? 0xf800 : 0x001f; }
    tex(4, 10, w.data(), 256, 2); trect(200, 50, 80, 40, 256, 128);
    tex(4, 10, h.data(), 256, 4); trect(300, 50, 40, 80, 128, 256);
    // wrap vs clamp
    call("grTexClampMode", {0, 0, 0}); trect(350, 50, 80, 40, 256, 256);
    call("grTexClampMode", {0, 1, 1}); trect(450, 50, 80, 40, 256, 256);
    // per-level download
    std::vector<u16> lv(256, 0xffe0);
    call("grTexDownloadMipMapLevel", {0, 0x100000, 4, 4, 3, 10, 3, put(lv.data(), 512)});
    call("grTexSource", {0, 0x100000, 3, tinfo(4, 4, 3, 10, 0)});
    trect(550, 50, 40, 40);
    swap();
    i = 0;
    for (auto& t : T) PX(i++ * 40 + 20, 20, t.want);
    PX(20, 70, 0xff0000); PX(70, 70, 0x00ff00); PX(120, 70, 0x0000ff);
    PX(170, 60, 0x0000ff); PX(170, 80, 0xffffff);
    PX(240, 60, 0x0000ff); PX(240, 80, 0xff0000);
    PX(310, 90, 0x0000ff); PX(330, 90, 0xff0000);
    PX(400, 70, 0x0000ff); PX(500, 70, 0xff0000);
    PX(570, 70, 0xffff00);
    CHECK(call("grTexCalcMemRequired", {8, 0, 3, 10}) == 0x2aab0);
    CHECK(call("grTexMinAddress", {0}) == 0 && call("grTexMaxAddress", {0}) >= 0x3ffff0);
}

static void test_combine() {
    reset(); clear();
    // two TMUs: multiply
    solid(0x808080, 1); solid(0xff8000, 0);
    call("guTexCombineFunction", {1, 1});
    call("guTexCombineFunction", {0, 4});
    decal();
    trect(0, 0, 40, 40);
    call("grTexCombineFunction", {0, 3});
    trect(40, 0, 40, 40);
    call("grTexCombineFunction", {0, 2});  // passthrough uses tmuvtx[1]
    {
        V v[4] = {vtx(80, 0), vtx(120, 0), vtx(120, 40), vtx(80, 40)};
        quad(v[0], v[1], v[2], v[3]);
    }
    call("guTexCombineFunction", {0, 1});
    call("guTexCombineFunction", {1, 0});
    solid(0x808080);
    call("guColorCombineFunction", {6}); trect(120, 0, 40, 40, 256, 256, 0xff8000);
    call("guColorCombineFunction", {11}); trect(160, 0, 40, 40, 256, 256, 0x402000);
    call("guColorCombineFunction", {12}); trect(200, 0, 40, 40, 256, 256, 0x402000);
    call("grConstantColorValue", {0x80123456});
    call("guColorCombineFunction", {1}); rect(240, 0, 40, 40, 0);
    call("guAlphaSource", {0});
    call("grColorCombine", {7, 3, 0, 2, 0});  // blend(iter, const, const alpha)
    rect(280, 0, 40, 40, 0xffffff);
    call("grColorCombine", {1, 0, 0, 0, 1}); rect(320, 0, 40, 40, 0x102030);
    call("guColorCombineFunction", {3});
    call("grConstantColorValue4", {F(255), F(10), F(20), F(30)});
    rect(360, 0, 40, 40, 0xffffff);
    call("guColorCombineFunction", {16}); rect(400, 0, 40, 40, 0);
    swap();
    PXT(20, 20, 0x844000, 6); PXT(60, 20, 0xffff84, 6); PXT(100, 20, 0x848284, 4);
    PXT(140, 20, 0x844000, 6); PXT(180, 20, 0xc4a284, 6); PXT(220, 20, 0x446284, 6);
    PX(260, 20, 0x123456); PXT(300, 20, mixc(0x123456, 0xffffff, 128 / 255.f), 3);
    PX(340, 20, 0xefdfcf); PX(380, 20, 0x0a141e); PX(420, 20, 0xffffff);
}

static void test_misc() {
    reset(); clear();
    // snapping bias
    const float B = 786432;
    rect(B + 10, B + 10, 40, 40, 0xff0000);
    // culling: clockwise on screen has positive area
    call("grCullMode", {1});
    tri(vtx(60, 10, 0x00ff00), vtx(100, 10, 0x00ff00), vtx(60, 50, 0x00ff00));
    tri(vtx(110, 10, 0x00ff00), vtx(110, 50, 0x00ff00), vtx(150, 10, 0x00ff00));
    call("grCullMode", {2});
    tri(vtx(160, 10, 0x00ff00), vtx(200, 10, 0x00ff00), vtx(160, 50, 0x00ff00));
    tri(vtx(210, 10, 0x00ff00), vtx(210, 50, 0x00ff00), vtx(250, 10, 0x00ff00));
    call("grCullMode", {0});
    // polygons
    V q[4] = {vtx(260, 10, 0x0000ff), vtx(300, 10, 0x0000ff), vtx(300, 50, 0x0000ff), vtx(260, 50, 0x0000ff)};
    call("grDrawPolygonVertexList", {4, put(q, sizeof q)});
    for (auto& v : q) v.x += 50;
    u32 il[4] = {0, 1, 2, 3};
    call("grDrawPolygon", {4, put(il, 16), put(q, sizeof q)});
    // clip + colour mask
    call("grClipWindow", {20, 100, 60, 140});
    rect(0, 80, 100, 100, 0xffff00);
    call("grClipWindow", {100, 100, 140, 140});
    clear(0x00ffff);
    call("grClipWindow", {0, 0, 640, 480});
    call("grColorMask", {0, 0});
    rect(200, 100, 40, 40, 0xffffff);
    call("grColorMask", {1, 0});
    // lower-left origin
    call("grSstOrigin", {1});
    rect(300, 0, 40, 40, 0xff00ff);
    call("grClipWindow", {400, 0, 440, 20});
    rect(380, 0, 100, 100, 0xffffff);
    call("grSstOrigin", {0});
    call("grClipWindow", {0, 0, 640, 480});
    // lines and points
    V l[2] = {vtx(20, 200.5f), vtx(120, 200.5f)};
    u32 lp = put(l, sizeof l);
    call("grDrawLine", {lp, lp + 60});
    V p = vtx(150, 250);
    call("grDrawPoint", {put(&p, 60)});
    // saved state
    call("grGlideGetState", {SCR});
    call("guColorCombineFunction", {0});
    call("grGlideSetState", {SCR});
    rect(200, 200, 40, 40, 0x123456);
    swap();
    PX(30, 30, 0xff0000);
    PX(70, 20, 0x00ff00); PX(120, 20, 0); PX(170, 20, 0); PX(220, 20, 0x00ff00);
    PX(290, 45, 0x0000ff); PX(340, 45, 0x0000ff);
    PX(40, 120, 0xffff00); PX(10, 120, 0); PX(120, 120, 0x00ffff); PX(150, 120, 0); PX(220, 120, 0);
    PX(320, 460, 0xff00ff); PX(305, 20, 0);
    PX(420, 470, 0xffffff); PX(420, 450, 0);
    PX(70, 200.5f, 0xffffff); PX(150.5f, 250.5f, 0xffffff);
    PX(220, 220, 0x123456);
    // gamma
    call("grGammaCorrectionValue", {F(2)});
    clear(0x404040); swap();
    PX(100, 100, 0x808080);
    call("grGammaCorrectionValue", {F(1)});
    // gu texture manager and .3df
    call("guTexMemReset");
    u32 id = call("guTexAllocateMemory", {0, 3, 8, 8, 10, 0, 5, 5, 3, 1, 1, 0, 0, F(0), 0});
    std::vector<u16> d(64, 0x07e0);
    call("guTexDownloadMipMap", {id, put(d.data(), 128), 0});
    call("guTexSource", {id});
    CHECK(call("guTexGetCurrentMipMap", {0}) == id);
    decal(); clear(); trect(0, 0, 40, 40); swap();
    PX(20, 20, 0x00ff00);
    std::string h = "3df v1.1\nrgb565\nlod range: 2 2\naspect ratio: 1 1\n";
    std::vector<u8> f(h.begin(), h.end());
    for (int i = 0; i < 4; i++) { f.push_back(0xf8); f.push_back(0); }
    files["t.3df"] = f;
    u32 nm = put("t.3df", 6), inf = galloc(1056), dat = galloc(8);
    CHECK(call("gu3dfGetInfo", {nm, inf}) && r32(inf) == 2 && r32(inf + 1052) == 8);
    w32(inf + 1048, dat);
    CHECK(call("gu3dfLoad", {nm, inf}) && r16(dat) == 0xf800);
}

static double ms_now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void test_perf() {
    reset();
    call("grDepthBufferMode", {1});
    call("guColorCombineFunction", {6});
    u32 ad[8];
    for (int i = 0; i < 8; i++) ad[i] = solid(0x204060 + i * 0x101010);
    u32 info = tinfo(5, 5, 3, 10, 0);
    V v[3] = {vtx(0, 0), vtx(8, 0), vtx(0, 8)};
    v[1].s = 256; v[2].t = 256;
    memcpy(MEM + VB, v, sizeof v);
    double t0 = 0;
    for (int f = 0; f < 40; f++) {
        if (f == 5) t0 = ms_now();
        clear();
        for (int i = 0; i < 5000; i++) {
            if (i % 10 == 0) call("grTexSource", {0, ad[i / 10 % 8], 3, info});
            float x = i % 78 * 8, y = i / 78 * 7;
            wr<float>(VB, x); wr<float>(VB + 4, y); wr<float>(VB + 60, x + 8); wr<float>(VB + 64, y);
            wr<float>(VB + 120, x); wr<float>(VB + 124, y + 7);
            call("grDrawTriangle", {VB, VB + 60, VB + 120});
        }
        call("grBufferSwap", {0});
    }
    capture();
    printf("5000 tris/frame at %dx%d: %.2f ms/frame\n", img.w, img.h, (ms_now() - t0) / 35);
}

static Img pattern() {
    Img m; m.w = 320; m.h = 240; m.p.resize(m.w * m.h);
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) {
            u32 c = 0x203050 + ((x / 4) << 8 & 0x7f00);
            if (hypotf(x - 100, y - 120) < 60) c = 0xe0a020;
            if (hypotf(x - 100, y - 120) < 30) c = 0x802010;
            if (x > 180 && (x + y * 2) / 12 % 2) c = 0xf0f0f0;
            if (y < 40 && (x / 3 + y / 3) % 2) c = 0x101010;
            m.p[y * m.w + x] = 0xff000000 | c;
        }
    return m;
}
static double diff(const Img& a, const Img& b) {
    double s = 0;
    for (size_t i = 0; i < a.p.size(); i++) for (int c = 0; c < 3; c++) s += abs(ch(a.p[i], c) - ch(b.p[i], c));
    return s / (a.p.size() * 3);
}
static Img up(const char* mode, int w, int h) {
    hgfx::set_upscale(mode);
    Img o; o.w = w; o.h = h;
    REQUIRE(hgfx::render_offscreen(w, h, o.p));
    return o;
}
static void test_upscale(bool nofx) {
    Img m = pattern();
    host_present(m.p.data(), m.w, m.h);
    capture();
    CHECK(img.w == 320 && img.h == 240 && img.p == m.p);
    Img off = up("off", 640, 480);
    bool exact = true;
    for (int y = 0; y < 480; y += 7) for (int x = 0; x < 640; x += 5) exact &= off.at(x, y) == m.at(x / 2, y / 2);
    CHECK(exact);
    Img lb = up("off", 1000, 480);  // letterbox
    CHECK(lb.at(100, 240) == 0 && lb.at(180, 0) == m.at(0, 0));
    if (nofx) {
        Img e = up("auto", 1280, 960);
        double d = diff(e, up("off", 1280, 960));
        CHECK(d > 0.3 && d < 30);
        png("up_edge", e);
        return;
    }
    png("up_src", m);
    png("up_off", off);
    Img sh = up("sharp", 640, 480), au = up("auto", 640, 480);
    png("up_sharp", sh); png("up_auto", au);
    CHECK(diff(sh, off) < 10);
    double da = diff(au, off);
    CHECK(da > 0.3 && da < 30);
    Img dn = up("auto", 160, 120);
    CHECK(near_(dn.at(50, 60), 0x802010, 4));
    if (getenv("W98_SKIP_AI")) { printf("ai upscaler: skipped\n"); return; }
    REQUIRE(hgfx::ai_available());
    Img ai = up("ai", 640, 480);
    png("up_ai", ai);
    double dn_ = diff(ai, off);
    printf("mean diff vs nearest: auto %.2f, ai %.2f, ai-auto %.2f\n", da, dn_, diff(ai, au));
    CHECK(dn_ > 0.3 && dn_ < 30 && diff(ai, au) > 0.1);
    CHECK(near_(ai.at(200, 240), 0x802010, 6));
    // timing at 640x480
    std::vector<u32> big(640 * 480);
    for (int y = 0; y < 480; y++) for (int x = 0; x < 640; x++) big[y * 640 + x] = 0xff000000 | m.at(x / 2, y / 2);
    host_present(big.data(), 640, 480);
    for (const char* mode : {"auto", "ai"}) {
        up(mode, 1280, 960);
        double t0 = ms_now();
        for (int i = 0; i < 10; i++) up(mode, 1280, 960);
        printf("upscale %s 640x480->1280x960 incl. readback: %.1f ms\n", mode, (ms_now() - t0) / 10);
    }
}

extern "C" void hgfx_call_on_stack(void (*fn)(void*), void* ctx, void* sp);
static void test_host() {
    int vk, dik;
    CHECK(hgfx::map_key(0x00, vk, dik) && vk == 'A' && dik == 0x1e);
    CHECK(hgfx::map_key(0x22, vk, dik) && vk == 'I' && dik == 0x17);
    CHECK(hgfx::map_key(0x7e, vk, dik) && vk == 0x26 && dik == 0xc8);
    CHECK(!hgfx::map_key(0x7f, vk, dik));
    std::vector<HostEvent> ev;
    host_poll(ev);
    CHECK(ev.empty() && !host_pad().on);
    host_audio_start([](s16*, int) {});
    // Run API calls from a foreign stack, as the runtime's fibers do.
    size_t n = 1 << 20;
    u8* st = (u8*)mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    static bool hopped;
    hgfx_call_on_stack([](void*) {
        hgfx::main_stack([] {
            char c;
            uintptr_t top = uintptr_t(pthread_get_stackaddr_np(pthread_self())), p = uintptr_t(&c);
            hopped = p <= top && p > top - pthread_get_stacksize_np(pthread_self());
        });
        u32 pix[4] = {0xff112233, 0, 0, 0};
        host_present(pix, 2, 2);
        capture();
    }, nullptr, st + n - 64);
    CHECK(hopped && img.w == 2 && img.at(0, 0) == 0x112233);
}

#include "glide3_test.inc"

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    cfg.root = argv[1]; outdir = argv[2];
    cfg.headless = strcmp(argv[3], "window") != 0;
    MEM = (u8*)mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    host_init("gfx test", cfg.headless);
    if (!cfg.headless) {  // optional smoke test of the real window
        int w, h; host_display_size(w, h);
        printf("display %dx%d\n", w, h);
        CHECK(w > 0 && h > 0);
        host_set_status("smoke test");
        host_audio_start([](s16*, int) {});
        init_glide();
        open_win();
        test_perspective();
        std::vector<HostEvent> ev;
        for (int i = 0; i < 60; i++) {
            clear(i * 4 << 8); call("grBufferSwap", {1});
            host_poll(ev); host_pad(); usleep(16000);
        }
        printf("%zu events\n", ev.size());
        call("grGlideShutdown");
    }
    else if (!strcmp(argv[3], "nofx")) test_upscale(true);
    else {
        test_host();
        init_glide();
        test_exports();
        test_device();
        test_perspective();
        test_blend();
        test_fog();
        test_depth();
        test_chroma();
        test_lfb();
        test_formats();
        test_combine();
        test_misc();
        test_perf();
        // 1x without MSAA
        call("grSstWinClose");
        cfg.scale = 1; cfg.msaa = 1;
        open_win();
        test_blend();
        CHECK(img.w == 640);
        test_depth();
        test_lfb();
        test_misc();
        // regenerate the high-resolution outputs overwritten above
        cfg.scale = 0; cfg.msaa = 4;
        open_win();
        test_blend(); test_depth(); test_lfb();
        call("grGlideShutdown");
        test_upscale(false);
        test_glide3();
    }
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

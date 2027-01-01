// Fixed-function OpenGL 1.x on Metal: shared internals.
#pragma once
#include "rt.h"
#include "host.h"
#include "glenum.h"
#include "glhooks.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ogl {

constexpr int NUNIT = 4, NLIGHT = 8, NCLIP = 6, MAXTEX = 2048, NLEVEL = 12;

struct V4 { float x = 0, y = 0, z = 0, w = 0; float& operator[](int i) { return (&x)[i]; } float operator[](int i) const { return (&x)[i]; } };
struct Mat { float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; };
inline V4 xf(const Mat& a, V4 v) {
    const float* m = a.m;
    return {m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12] * v.w, m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13] * v.w,
            m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] * v.w, m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15] * v.w};
}
inline float dot3(V4 a, V4 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float dot4(V4 a, V4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline V4 norm3(V4 v) { float l = sqrtf(dot3(v, v)); return l > 0 ? V4{v.x / l, v.y / l, v.z / l, v.w} : v; }
inline float sat(float v) { return v > 0 ? (v < 1 ? v : 1.f) : 0.f; }
inline u32 b8(float v) { return u32(sat(v) * 255.f + .5f); }
inline u32 pack(V4 c) { return b8(c.x) | b8(c.y) << 8 | b8(c.z) << 16 | b8(c.w) << 24; }  // RGBA bytes
inline V4 unpack(u32 c) { return {(c & 255) / 255.f, (c >> 8 & 255) / 255.f, (c >> 16 & 255) / 255.f, (c >> 24) / 255.f}; }
inline bool gok(u32 p) { return p >= 0x10000; }
inline double dbl(const Args& a, int i) { return rd<double>(a.sp + 4 * i); }

// ---- GPU-facing ----
struct GVtx {
    float x, y, z, w;
    u32 col, spec;
    float fog, clip;
    float t[NUNIT][3];  // s, t, q
};
static_assert(sizeof(GVtx) == 80);
struct alignas(16) GUnit {
    u32 mode, base, crgb, ca;   // mode 0 = off
    u32 srgb, sa, orgb, oa;     // three 8-bit fields each
    float scale[4];             // rgb, alpha, lod bias
    float env[4];
};
struct alignas(16) GState {
    u32 flags, atest, fogmode, pad;
    float aref, fstart, fend, fdens;
    float fogcol[4];
    GUnit u[NUNIT];
};
enum : u32 { GF_SPEC = 1 };
struct DrawKey {
    void* tex[NUNIT] = {};
    u32 smp[NUNIT] = {};
    u64 pipe = 0;
    u64 depth = 0;
    u32 sref = 0, cull = 0;
    int sc[4] = {};
    float vp[6] = {};
    float bias[2] = {};
    float bcol[4] = {};
    bool operator==(const DrawKey& o) const { return !memcmp(this, &o, sizeof *this); }
};

// ---- glrender.mm ----
bool r_open(int w, int h);
void r_close();
bool r_is_open();
void r_size(int& w, int& h, float& sx, float& sy);
u32 r_state(const GState& s);
GVtx* r_verts(const DrawKey& k, u32 st, int n);
void r_clear(u32 mask, const float* rgba, float z, u32 stencil);  // 1 color 2 depth 4 stencil
void r_flush(bool wait);
void r_present(float gamma);
void* r_tex(int w, int h, int levels, const u32* const* data);
void r_tex_free(void* t);
void r_read(u32* rgba);    // native res, bottom-up, RGBA bytes
void r_read_depth(float* z);
extern u32 r_epoch;        // bumped whenever recorded state indices become invalid

// ---- state ----
enum Base { B_ALPHA, B_LUM, B_LUMA, B_INT, B_RGB, B_RGBA };
struct Level { int w = 0, h = 0; std::vector<u32> px; std::vector<u8> idx; std::vector<u8> comp; u32 cfmt = 0; };
struct Palette { std::vector<u32> c; u32 fmt = GL_RGBA; u32 gen = 0; };
struct Tex {
    u32 target = 0, ifmt = 1;
    Base base = B_RGBA;
    bool paletted = false, genmip = false, dirty = true;
    Level lv[NLEVEL];
    Palette pal; u32 palgen = 0;
    u32 minf = GL_NEAREST_MIPMAP_LINEAR, magf = GL_LINEAR, ws = GL_REPEAT, wt = GL_REPEAT;
    int base_lv = 0, max_lv = 1000;
    float aniso = 1, prio = 1, lodbias = 0, minlod = -1000, maxlod = 1000;
    V4 border;
    void* gpu = nullptr;
    int nlv = 0;
    ~Tex();
};
struct Env {
    u32 mode = GL_MODULATE;
    V4 color;
    u32 crgb = GL_MODULATE, ca = GL_MODULATE;
    u32 srgb[3] = {GL_TEXTURE, GL_PREVIOUS, GL_CONSTANT}, sa[3] = {GL_TEXTURE, GL_PREVIOUS, GL_CONSTANT};
    u32 orgb[3] = {GL_SRC_COLOR, GL_SRC_COLOR, GL_SRC_ALPHA}, oa[3] = {GL_SRC_ALPHA, GL_SRC_ALPHA, GL_SRC_ALPHA};
    float srgb_s = 1, sa_s = 1, lodbias = 0;
};
struct Unit {
    bool t1 = false, t2 = false;
    u32 b1 = 0, b2 = 0;
    Env env;
    bool gen[4] = {};
    u32 gmode[4] = {GL_EYE_LINEAR, GL_EYE_LINEAR, GL_EYE_LINEAR, GL_EYE_LINEAR};
    V4 oplane[4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {}, {}};
    V4 eplane[4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {}, {}};
};
struct Light {
    bool on = false;
    V4 amb{0, 0, 0, 1}, dif{0, 0, 0, 1}, spec{0, 0, 0, 1}, pos{0, 0, 1, 0}, dir{0, 0, -1, 0};
    float sexp = 0, cut = 180, att[3] = {1, 0, 0};
};
struct Material { V4 amb{.2f, .2f, .2f, 1}, dif{.8f, .8f, .8f, 1}, spec{0, 0, 0, 1}, emi{0, 0, 0, 1}; float shin = 0; };

// Everything glPushAttrib can save.
struct State {
    // current
    V4 color{1, 1, 1, 1}, spec{0, 0, 0, 1}, normal{0, 0, 1, 0};
    V4 tc[NUNIT] = {{0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}};
    float fogc = 0;
    V4 rpos{0, 0, 0, 1}, rcol{1, 1, 1, 1};
    bool rvalid = true;
    // enables and fragment ops
    bool blend = false, atest = false, dtest = false, stest = false, scissor = false, cull = false, fog = false;
    bool dither = true, logic = false, poff = false, poff_l = false, poff_p = false, csum = false, sharedpal = false;
    bool smooth[3] = {}, stipple[2] = {};
    u32 bsrc = GL_ONE, bdst = GL_ZERO, absrc = GL_ONE, abdst = GL_ZERO, beq = GL_FUNC_ADD;
    V4 bcol;
    u32 afunc = GL_ALWAYS; float aref = 0;
    u32 dfunc = GL_LESS; bool dmask = true; float dclear = 1, dn = 0, df = 1;
    V4 cclear; u32 cmask = 15;
    u32 sfunc = GL_ALWAYS, sref = 0, smask = ~0u, swmask = ~0u, sfail = GL_KEEP, szfail = GL_KEEP, szpass = GL_KEEP; u32 sclear = 0;
    int vp[4] = {0, 0, 640, 480}, sc[4] = {0, 0, 640, 480};
    u32 cullf = GL_BACK, front = GL_CCW, pmode[2] = {GL_FILL, GL_FILL}, shade = GL_SMOOTH, logicop = GL_COPY;
    u32 drawbuf = GL_BACK, readbuf = GL_BACK;
    float pfactor = 0, punits = 0, psize = 1, lwidth = 1, zoom[2] = {1, 1};
    u32 fogmode = GL_EXP, fogsrc = GL_FRAGMENT_DEPTH; float fdens = 1, fstart = 0, fend = 1; V4 fogcol;
    // transform
    u32 mmode = GL_MODELVIEW;
    bool normalize = false, rescale = false;
    bool clipon[NCLIP] = {}; V4 clip[NCLIP];
    // lighting
    bool lighting = false, cmat = false, lviewer = false, twoside = false, sepspec = false;
    u32 cmface = GL_FRONT_AND_BACK, cmmode = GL_AMBIENT_AND_DIFFUSE;
    V4 lamb{.2f, .2f, .2f, 1};
    Light light[NLIGHT];
    Material mat[2];
    // textures
    int unit = 0;
    Unit u[NUNIT];
    u32 listbase = 0;
    State() { light[0].dif = light[0].spec = {1, 1, 1, 1}; }
};
struct Store { int align = 4, rowlen = 0, skipr = 0, skipp = 0; bool swap = false, lsb = false; };
struct Array { bool on = false; int size = 4; u32 type = GL_FLOAT; int stride = 0; u32 ptr = 0; };
struct Client {
    Array va, na{false, 3}, ca, sa{false, 3}, fa{false, 1}, ta[NUNIT];
    int unit = 0, lock0 = 0, lockn = 0;
    Store pack, unpack;
};
struct Stack { std::vector<Mat> v{Mat{}}; size_t max = 32; Mat& top() { return v.back(); } };

typedef std::function<void()> Op;
struct List { std::vector<Op> ops; };
struct Shared {
    std::unordered_map<u32, std::unique_ptr<Tex>> tex;
    Tex def[2];
    u32 next = 1;
    std::map<u32, std::shared_ptr<List>> lists;
    Palette pal;
};
struct Saved { u32 mask; State s; };
struct SavedC { u32 mask; Client c; };

struct Ctx {
    u32 handle = 0, dc = 0;
    bool sized = false;
    std::shared_ptr<Shared> sh = std::make_shared<Shared>();
    State s;
    Client c;
    std::vector<Saved> astack;
    std::vector<SavedC> cstack;
    Stack mv, pr, tm[NUNIT];
    u32 err = 0;
    std::map<u32, bool> caps;
    // primitive assembly
    bool inside = false;
    u32 prim = 0;
    struct PV { GVtx g; u32 bcol, bspec; float cd[NCLIP]; };
    std::vector<PV> pv;
    // derived
    bool dirty = true, mdirty = true;
    u32 epoch = 0, gst = 0;
    DrawKey key;
    GState gs{};
    Mat mvp;
    float nm[9] = {};
    bool tm_id[NUNIT] = {}, use[NUNIT] = {}, anyclip = false, needeye = false, neednorm = false;
    // display lists
    u32 compiling = 0; bool exec = true;
    std::shared_ptr<List> clist;
    int depth = 0;
    Ctx() { pr.max = 8; for (auto& t : tm) t.max = 10; }
};
extern Ctx* C;
inline void err(u32 e) { if (!C->err) C->err = e; }
inline void dirty() { C->dirty = true; }
inline void mdirty() { C->mdirty = true; }

// ---- registration ----
void def(const char* name, int n, ApiFn fn, bool ext = false);
u32 find_proc(const std::string& n);
void def_stubs();

// ---- display lists ----
inline bool rec() { return C->compiling != 0; }
template <class F> inline void op(F&& f) {
    if (C->compiling) { C->clist->ops.emplace_back(f); if (!C->exec) return; }
    f();
}

// ---- glstate.cpp ----
Mat inverse(const Mat& m);
void mat_mul(const Mat& b);
Mat& cur_mat();
void set_cap(u32 cap, bool on);
bool get_cap(u32 cap);
void track_color();
void fit_framebuffer(int w, int h);

// ---- gldraw.cpp ----
void begin(u32 mode);
void end();
void vertex(float x, float y, float z, float w);
void set_color(V4 c);
void prepare();
void raster_pos(V4 p);
void draw_image(int w, int h, const u32* px);  // bottom-up RGBA at the raster position
void clear(u32 mask);
void read_color(std::vector<u32>& out);
void read_depth(std::vector<float>& out);

// ---- gltex.cpp ----
Tex* bound(int unit, u32 target);
Tex* active_tex(int unit);
void* tex_gpu(Tex* t);
u32 tex_sampler(Tex* t);
int pix_size(u32 fmt, u32 type);
bool unpack_img(int w, int h, u32 fmt, u32 type, const u8* src, const Store& st, std::vector<u32>& out, std::vector<u8>* idx = nullptr);
void pack_img(int w, int h, u32 fmt, u32 type, const u32* src, u8* dst, const Store& st);
size_t img_bytes(int w, int h, u32 fmt, u32 type, const Store& st);

// ---- argument decoding ----
template <class T> T ldv(u32 p) { return rd<T>(p); }
inline float nrm(s8 v) { return std::max(-1.f, v / 127.f); }
inline float nrm(u8 v) { return v / 255.f; }
inline float nrm(s16 v) { return std::max(-1.f, v / 32767.f); }
inline float nrm(u16 v) { return v / 65535.f; }
inline float nrm(s32 v) { return float(v / 2147483647.0); }
inline float nrm(u32 v) { return float(v / 4294967295.0); }
inline float nrm(float v) { return v; }
inline float nrm(double v) { return float(v); }
inline s32 to_int(float v) { return s32(std::clamp(double(v), -1.0, 1.0) * 2147483647.0); }

}  // namespace ogl

#define GLF(name, n) \
    static u32 f_##name(const Args& a); \
    static struct R_##name { R_##name() { ogl::def(#name, n, f_##name); } } r_##name; \
    static u32 f_##name([[maybe_unused]] const Args& a)
#define GLX(name, n) \
    static u32 f_##name(const Args& a); \
    static struct R_##name { R_##name() { ogl::def(#name, n, f_##name, true); } } r_##name; \
    static u32 f_##name([[maybe_unused]] const Args& a)

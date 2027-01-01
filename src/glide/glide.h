// Glide 2.x on Metal: shared internals.
#pragma once
#include "rt.h"
#include "host.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace gl {

// ---- API constants ----
enum { CF_ZERO, CF_LOCAL, CF_LOCAL_ALPHA, CF_SCALE_OTHER, CF_SCALE_OTHER_ADD_LOCAL, CF_SCALE_OTHER_ADD_LOCAL_ALPHA,
       CF_SCALE_OTHER_MINUS_LOCAL, CF_BLEND, CF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA, CF_BLEND_LOCAL, CF_SML_ADD_LA = 0x10 };
enum { FAC_ZERO, FAC_LOCAL, FAC_OTHER_ALPHA, FAC_LOCAL_ALPHA, FAC_TEX_ALPHA, FAC_TEX_RGB, FAC_ONE = 8 };
enum { LOC_ITER, LOC_CONST, LOC_DEPTH };
enum { OTH_ITER, OTH_TEX, OTH_CONST };
enum { CMP_NEVER, CMP_LESS, CMP_EQUAL, CMP_LEQUAL, CMP_GREATER, CMP_NOTEQUAL, CMP_GEQUAL, CMP_ALWAYS };
enum { BL_ZERO, BL_SRC_ALPHA, BL_COLOR, BL_DST_ALPHA, BL_ONE, BL_OMSA, BL_OMCOLOR, BL_OMDA, BL_SAT = 15 };
enum { BUF_FRONT, BUF_BACK, BUF_AUX };
enum { TF_332, TF_YIQ, TF_A8, TF_I8, TF_AI44, TF_P8, TF_8332 = 8, TF_AYIQ, TF_565, TF_1555, TF_4444, TF_AI88, TF_AP88 };
enum { LM_565, LM_555, LM_1555, LM_888 = 4, LM_8888, LM_565D = 12, LM_555D, LM_1555D, LM_ZA16, LM_ANY = 0xff };

constexpr u32 TEXMEM = 4 << 20;
constexpr int NTMU = 2;

struct GrVertex {
    float x, y, z, r, g, b, ooz, a, oow;
    struct { float sow, tow, oow; } tmu[2];
};
static_assert(sizeof(GrVertex) == 60);
struct GrTexInfo { s32 small_lod, large_lod, aspect, format; u32 data; };

// Hardware-style combine unit description.
enum : u32 { CB_ZERO = 1, CB_SUB = 2, CB_ADDC = 4, CB_ADDA = 8, CB_INV = 16 };
struct Comb { u32 bits = 0, fac = 0; };
Comb make_comb(u32 fn, u32 fac, bool inv);
inline bool comb_uses_other(Comb c) { return !(c.bits & CB_ZERO); }
inline bool comb_uses_local(Comb c) { return (c.bits & (CB_SUB | CB_ADDC | CB_ADDA)) || (c.fac & 7) == FAC_LOCAL || (c.fac & 7) == FAC_LOCAL_ALPHA; }

struct TmuState {
    Comb cc, ac;
    u32 addr = 0, evenodd = 3;
    GrTexInfo info{8, 8, 3, 0, 0};
    bool valid = false;
    u8 clamp_s = 1, clamp_t = 1, minf = 0, magf = 0, mip = 0, lodblend = 0, ncc = 0;
    float lodbias = 0;
    float det_bias = 0, det_scale = 1, det_max = 1;
    u32 mmid = 0xffffffff;
    bool tkey_on = false;  // TEXCHROMA extension
    u32 tkey0 = 0, tkey1 = 0;
};

struct State {
    Comb cc, ac;
    u8 c_loc = 0, c_oth = 0, a_loc = 1, a_oth = 2;
    bool itrgb_override = false, delta0 = false;
    u8 bsrc = BL_ONE, bdst = BL_ZERO, asrc = BL_ONE, adst = BL_ZERO;
    u8 atest = CMP_ALWAYS, aref = 0;
    bool ckey_on = false;
    u32 ckey = 0, ccol = 0xffffffff, fogcol = 0;
    float d0[4] = {0, 0, 0, 0};  // r g b a
    int clip[4] = {0, 0, 640, 480};
    bool mask_rgb = true, mask_a = false, mask_z = false;
    u8 cull = 0, zmode = 0, zfunc = CMP_LESS, dither = 2, origin = 0, rbuf = BUF_BACK;
    s16 zbias = 0;
    u32 fogmode = 0, hints = 0;
    u8 lfb_alpha = 255, lfb_fmt = 0;
    bool lfb_swz = false, lfb_swap = false;
    u16 lfb_depth = 0;
    TmuState tmu[NTMU];
    bool crange = false;  // CHROMARANGE extension: keys [ckey, ckey2]
    u32 ckey2 = 0;
};

// ---- GPU-facing ----
struct Vtx {
    float x, y, z, oow;
    float r, g, b, a;
    float s0, t0, w0, s1, t1, w1;
    u32 st, pad;
};
enum : u32 {
    F_TEX = 1, F_TMU0 = 2, F_TMU1 = 4, F_CKEY = 8, F_CKEY_TEXEL = 16, F_ITRGB = 32, F_LFB = 64,
    F_RAW = 256, F_FOGMULT = 1024, F_FOGADD = 2048, F_ZQUANT = 4096, F_ZCMPBIAS = 8192, F_CRANGE = 16384,
};
struct alignas(16) GTmu {
    u32 cc, cf, ac, af;
    float lodmin, lodmax, lodbias, split;  // split: 0 none, 1 even, 2 odd
    float det_bias, det_scale, det_max;
    u32 filt;  // 1 min linear, 2 mag linear, 4 clamp s, 8 clamp t, 16 mip, 32 trilinear
    float us, vs, pad0, pad1;  // glide s,t -> normalized
};
struct alignas(16) GState {
    u32 flags, cc, cf, ac;
    u32 af, sel, atest, aref;  // sel: c_loc | c_oth<<2 | a_loc<<4 | a_oth<<6
    u32 zmode, fogmode, fogofs, lfbofs;
    float zbias, scale;
    u32 ckey2, pad2;
    float ccol[4], ckey[4], fogcol[4];
    int lfb[4];  // x, y, w, h in native pixels
    GTmu tmu[2];
};
static_assert(sizeof(GTmu) == 64 && sizeof(GState) == 256);
struct DrawKey {
    void* tex[2] = {};
    u32 pipe = 0;   // blend + mask + variant
    u32 depth = 0;  // func | write<<3
    u32 target = 0;
    int sc[4] = {};  // x, y, w, h in internal pixels
    u32 pad0 = 0;
    bool operator==(const DrawKey& o) const { return !memcmp(this, &o, sizeof *this); }
};

struct Ctx {
    bool open = false;
    int w = 640, h = 480;
    int iw = 640, ih = 480;
    float sx = 1, sy = 1;
    int msaa = 1;
    u32 cfmt = 0;
    int ncol = 2, naux = 1;
    int front = 0;  // physical index of front buffer
    float gamma = 1;
    State s;
    bool dirty = true;
    u8 fog[64] = {};
    bool fog_dirty = true;
    u32 fog_ofs = 0;
    u32 errcb = 0;
    u32 tris_in = 0, tris_out = 0;
    u64 swaps = 0, last_swap = 0, last_present = 0;
    bool front_dirty = false;
    bool active = true;
    // current draw
    DrawKey key;
    u32 st = 0;
    bool need_tex = false, use0 = false, use1 = false;
    bool need_z = false, need_w = false, need_rgb = false, need_a = false;
    int st1 = 0;  // vertex tmu slot feeding TMU1
};
extern Ctx G;

inline u32 swizzle(u32 c, u32 fmt) {
    switch (fmt) {
    case 1: return (c & 0xff00ff00) | (c & 0xff) << 16 | (c >> 16 & 0xff);
    case 2: return c >> 8 | c << 24;
    case 3: return c << 24 | (c >> 8 & 0xff) << 16 | (c >> 16 & 0xff) << 8 | c >> 24;
    }
    return c;
}
inline u32 col(u32 c) { return swizzle(c, G.cfmt); }
inline void unpack(u32 c, float* o) {
    o[0] = (c >> 16 & 255) / 255.f; o[1] = (c >> 8 & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f;
}
inline int phys(int b) { return b == BUF_FRONT || G.ncol == 1 ? G.front : G.front ^ 1; }
inline bool gok(u32 p) { return p >= 0x10000; }

static_assert(sizeof(DrawKey) == 48);

// ---- render.mm ----
bool r_open(int w, int h);
void r_close();
u32 r_state(const GState& s);
u32 r_fog(const u8* t);
u32 r_lfb(const u32* px, int n);  // pairs: argb, depth | 0x10000 if written
Vtx* r_verts(const DrawKey& k, int n);
void r_clear_full(int target, const float* rgba, bool color, bool depth, float z);
void r_flush(bool wait);
void r_present(int target, float gamma);
void* r_tex(int w, int h, int levels, const u32* const* data);
void r_tex_free(void* t);
void r_read(int target, u32* out);       // native-res ARGB
void r_read_depth(u16* out);             // native-res depth
u32 pipe_key(u8 src, u8 dst, u8 asrc, u8 adst, u32 mask, bool zout);  // mask: 1 rgb, 2 alpha

// ---- tex.cpp ----
void tex_reset();
bool tex_valid(int small_lod, int large, int aspect, int fmt);
void tex_dims(int lod, int aspect, int& w, int& h);
u32 tex_host_size(int lod, int aspect, int fmt);
u32 tex_mem_required(int small_lod, int large, int aspect, int fmt, u32 eo);
u32 tex_base(u32 start, int large, int aspect, int fmt, u32 eo);
void tex_download_level(int tmu, u32 start, int lod, int large, int aspect, int fmt, u32 eo, const u8* data, int r0, int r1);
void tex_download(int tmu, u32 start, u32 eo, const GrTexInfo& i, const u8* data);
void tex_table(int type, const u8* data, int start, int end);  // 3 = ARGB palette with alpha
void* tex_get(int tmu, const TmuState& t);

// ---- glide.cpp ----
void prepare();
void lfb_draw(int target, int x, int y, int w, int h, const u32* px, bool pipe, bool depth, bool flip);
void touch(int target);
void front_touched(bool now);
void scissor(int* sc);
void draw_tri(const GrVertex& a, const GrVertex& b, const GrVertex& c, bool cull = true);
void load_vtx(u32 p, GrVertex& v);
void tex_combine(int tmu, u32 cf, u32 cfac, u32 af, u32 afac, bool ci, bool ai);
void set_blend(u32 s, u32 d, u32 as, u32 ad);
void color_combine(u32 fn, u32 fac, u32 loc, u32 oth, bool inv);
void alpha_combine(u32 fn, u32 fac, u32 loc, u32 oth, bool inv);
void draw_poly(int n, u32 ilist, u32 vlist);
void tex_source(int tmu, u32 addr, u32 eo, const GrTexInfo& i);
void gu_reset();
void draw_point(const GrVertex& p);
void draw_line(const GrVertex& a, const GrVertex& b);
bool open_win(u32 res, u32 fmt, u32 origin, int ncol, int naux);
void close_win();
void idle();
bool res_size(u32 res, int& w, int& h);
ApiFn glide2_fn(const char* name);  // decorated export name
void glide2_def(const char* name, int n, ApiFn fn);

// ---- lfb.cpp ----
void lfb_open();
void lfb_close();
void lfb_invalidate(int target);  // 2 = depth
void lfb_sync();
bool lfb_locked();
bool lfb_lock(u32 type, u32 buf, u32 mode, u32 origin, bool pipe, u32 info);
bool lfb_unlock(u32 type, u32 buf);
bool lfb_write(u32 buf, u32 x, u32 y, u32 fmt, u32 w, u32 h, s32 stride, u32 data, bool pipe = false);
bool lfb_read(u32 buf, u32 x, u32 y, u32 w, u32 h, s32 stride, u32 data);

}  // namespace gl

#define GLAPI(name, n, bytes) \
    static u32 gl_##name(const Args& a); \
    static u32 api_##name(const Args& a); \
    static struct Reg_##name { Reg_##name() { gl::glide2_def("_" #name "@" #bytes, n, api_##name); } } reg_##name; \
    static u32 api_##name([[maybe_unused]] const Args& a) { \
        if (g_verbose) { \
            if (n >= 3) logf("glide: " #name "(%x, %x, %x)", a[0], a[1], a[2]); \
            else if (n == 2) logf("glide: " #name "(%x, %x)", a[0], a[1]); \
            else if (n == 1) logf("glide: " #name "(%x)", a[0]); \
            else logf("glide: " #name "()"); \
        } \
        return gl_##name(a); \
    } \
    static u32 gl_##name([[maybe_unused]] const Args& a)

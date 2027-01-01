// Direct3D device state and object model.
#pragma once
#include "sync.h"
#include <array>
#include <bitset>

namespace d3d {
using namespace dd;

inline float F(u32 u) { float f; memcpy(&f, &u, 4); return f; }
inline u32 U(float f) { u32 u; memcpy(&u, &f, 4); return u; }
inline void wf(u32 a, float f) { wr<float>(a, f); }

enum RS {
    TEXHANDLE = 1, TEXADDR = 3, TEXPERSP = 4, WRAPU = 5, WRAPV = 6, ZENABLE = 7, FILLMODE = 8, SHADEMODE = 9,
    ZWRITE = 14, ATEST = 15, LASTPIXEL = 16, TEXMAG = 17, TEXMIN = 18, SRCBLEND = 19, DSTBLEND = 20, TEXBLEND = 21,
    CULLMODE = 22, ZFUNC = 23, AREF = 24, AFUNC = 25, DITHER = 26, ABLEND = 27, FOGENABLE = 28, SPECULAR = 29,
    FOGCOLOR = 34, FOGTABLE = 35, FOGSTART = 36, FOGEND = 37, FOGDENS = 38, CKEY = 41, BORDER = 43, TEXADDRU = 44,
    TEXADDRV = 45, LODBIAS = 46, ZBIAS = 47, RANGEFOG = 48, ANISO = 49, STENCIL = 52, SFAIL = 53, SZFAIL = 54,
    SPASS = 55, SFUNC = 56, SREF = 57, SMASK = 58, SWMASK = 59, TFACTOR = 60, WRAP0 = 128, CLIPPING = 136,
    LIGHTING = 137, EXTENTS = 138, AMBIENT = 139, FOGVERT = 140, COLORVERTEX = 141, LOCALVIEWER = 142,
    NORMALIZE = 143, CKEYBLEND = 144, DIFFSRC = 145, SPECSRC = 146, AMBSRC = 147, EMISSRC = 148, VBLEND = 151,
    CLIPPLANE = 152,
};
enum TSS {
    COP = 1, CA1, CA2, AOP, AA1, AA2, TCI = 11, ADDR, ADDRU, ADDRV, BORDERC, MAGF, MINF, MIPF, MIPBIAS, MAXMIP, MAXANISO,
    TTFF = 24,
};

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float len(V3 a) { return sqrtf(dot(a, a)); }
inline V3 norm(V3 a) { float l = len(a); return l > 1e-20f ? a * (1 / l) : V3{}; }
struct V4 { float x = 0, y = 0, z = 0, w = 0; };
struct C4 { float r = 0, g = 0, b = 0, a = 0; };
inline C4 col(u32 c) { return {(c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f, (c >> 24) / 255.f}; }
inline u32 c8(float f) { return f >= 1 ? 255 : f > 0 ? u32(f * 255 + 0.5f) : 0; }
inline u32 pack(C4 c) { return c8(c.a) << 24 | c8(c.r) << 16 | c8(c.g) << 8 | c8(c.b); }

// Row-major, row-vector convention: v' = v * M.
struct Mat {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float operator()(int r, int c) const { return m[r * 4 + c]; }
    float& operator()(int r, int c) { return m[r * 4 + c]; }
};
Mat mul(const Mat& a, const Mat& b);
inline V4 xf(const Mat& m, V4 v) {
    const float* a = m.m;
    return {v.x * a[0] + v.y * a[4] + v.z * a[8] + v.w * a[12], v.x * a[1] + v.y * a[5] + v.z * a[9] + v.w * a[13],
            v.x * a[2] + v.y * a[6] + v.z * a[10] + v.w * a[14], v.x * a[3] + v.y * a[7] + v.z * a[11] + v.w * a[15]};
}
inline V4 xf(const Mat& m, V3 v) { return xf(m, V4{v.x, v.y, v.z, 1}); }
inline V3 xf3(const Mat& m, V3 v) { V4 r = xf(m, v); return {r.x, r.y, r.z}; }
inline V3 xd(const Mat& m, V3 v) {
    const float* a = m.m;
    return {v.x * a[0] + v.y * a[4] + v.z * a[8], v.x * a[1] + v.y * a[5] + v.z * a[9], v.x * a[2] + v.y * a[6] + v.z * a[10]};
}

struct Material { C4 diff, amb, spec, emis; float power = 0; };
struct Light {
    u32 type = 0; C4 diff, spec, amb; V3 pos, dir;
    float range = 0, falloff = 0, a0 = 0, a1 = 0, a2 = 0, theta = 0, phi = 0;
};
static_assert(sizeof(Material) == 68 && sizeof(Light) == 104);
struct LightSlot { Light l; bool on = false; bool legacy = false; };
struct Viewport { u32 x = 0, y = 0, w = 0, h = 0; float zn = 0, zf = 1; };

struct State {
    u32 rs[256] = {};
    u32 ts[8][32] = {};
    Surf* tex[8] = {};
    Mat xf[24];
    Viewport vp;
    Material mat;
    std::map<u32, LightSlot> lights;
    V4 clip[32];
};
struct Block {
    State s;
    std::bitset<256> rs;
    std::bitset<256> ts;
    std::bitset<8> tex;
    std::bitset<24> xf;
    std::bitset<32> clip;
    bool vp = false, mat = false;
    std::map<u32, int> lights;  // 1 data, 2 enable
};

struct Obj { u32 id = 0, obj = 0; int ref = 1; bool dead = false; };
struct Dev;
struct LightObj : Obj { u32 raw[20] = {}; Light l; u32 flags = 1; bool legacy = false; struct VpObj* vp = nullptr; };
struct MatObj : Obj { u32 obj1 = 0; u32 raw[20] = {}; Material m; u32 texh = 0; };
struct VpObj : Obj {
    Dev* dev = nullptr;
    int kind = 0;            // 1 = D3DVIEWPORT, 2 = D3DVIEWPORT2
    u32 raw[11] = {};
    u32 bg = 0; Surf* bgz = nullptr;
    std::vector<LightObj*> lights;
};
struct VBuf : Obj { u32 caps = 0, fvf = 0, n = 0, stride = 0, mem = 0; };

// One processed vertex: clip space in the viewport's [-1,1] range.
struct PV {
    V4 c;
    u32 col = 0, spec = 0;
    float fog = 1;
    float tc[gpu::STAGES][3] = {};
    float cd[6] = {};        // user clip distances
    float rhw = 1;
};
struct EBuf : Obj { u32 caps = 0, size = 0, mem = 0; bool owned = true; u32 data[12] = {}; std::vector<PV> pv; std::vector<u8> scr; };

struct Src {
    u32 fvf = 0;
    const u8* pos = nullptr; u32 ps = 0;
    const u8* nrm = nullptr; u32 ns = 0;
    const u8* dif = nullptr; u32 ds = 0;
    const u8* spc = nullptr; u32 ss = 0;
    const u8* tc[8] = {}; u32 ts[8] = {};
    int tdim[8] = {};
    int ntc = 0, nblend = 0;
    bool rhw = false;
};
u32 fvf_size(u32 fvf);
u32 fvf_of(int ver, u32 t);
bool src_fvf(Src& s, u32 fvf, const u8* p);
bool src_strided(Src& s, u32 fvf, u32 p);

struct Dev : Obj {
    int ver = 7, kind = 0;   // kind: 0 HAL, 1 RGB, 2 TnL, 3 ramp
    u32 objs[8] = {};
    Surf* rt = nullptr;
    State s;
    Mat clipm;               // legacy viewport clip-space remap
    bool legacy_blend = false;
    u32 ls[9] = {};
    float lfog[3] = {0, 1, 1};
    VpObj* vp = nullptr;
    std::vector<VpObj*> vps;
    bool in_scene = false;
    // Begin/End
    bool begun = false, bidx = false; u32 bprim = 0, bfvf = 0, bflags = 0, bstride = 0;
    std::vector<u8> bverts; std::vector<u16> bindices;
    // state blocks
    std::unique_ptr<Block> rec;
    std::vector<std::unique_ptr<Block>> blocks = std::vector<std::unique_ptr<Block>>(1);
    u32 clipst[8] = {3, 0};
    std::bitset<256> lock;   // D3DSTATE_OVERRIDE
    u32 math[4] = {};        // bound v1 matrix handles
    u32 stats[5] = {};
};

extern std::vector<Dev*> devs;
extern std::vector<LightObj*> lights;
extern std::vector<MatObj*> mats;
extern std::vector<VpObj*> viewports;
extern std::vector<VBuf*> vbufs;
extern std::vector<EBuf*> ebufs;
extern std::vector<Surf*> texhandles;
extern std::vector<Mat> matrices;

template <class T> T* at(std::vector<T*>& v, u32 i) { return i && i < v.size() ? v[i] : nullptr; }

void dev_init(Dev* d);
u32 set_rs(Dev* d, u32 k, u32 v);
u32 get_rs(Dev* d, u32 k);
void set_ts(Dev* d, u32 st, u32 k, u32 v);
void set_tex(Dev* d, u32 st, Surf* s);
u32 set_ls(Dev* d, u32 k, u32 v);
u32 get_ls(Dev* d, u32 k);
void set_xf(Dev* d, u32 k, const Mat& m);
void vp_activate(Dev* d, VpObj* v);
void vp_map(VpObj* v, Viewport& vp, Mat& clip);
Mat wvp(Dev* d);

u32 draw(Dev* d, u32 prim, const Src& s, u32 nv, const u16* idx, u32 ni, u32 flags);
void draw_pv(Dev* d, u32 prim, const PV* v, u32 nv, const u16* idx, u32 ni, bool rhw);
void process(Dev* d, const Src& s, u32 first, u32 n, PV* out, bool light);
void to_screen(Dev* d, const PV& v, float* o);
u32 clip_code(const V4& c);
void clear(Dev* d, const Viewport& vp, u32 n, u32 rects, u32 flags, u32 color, float z, u32 stencil);
void process_vb(Dev* d, VBuf* dst, u32 di, u32 n, const Src& s, u32 si, u32 op, u32 flags);
u32 tex_load(Surf* d, Surf* s);
u32 tex_handle(Surf* s);
bool dumping();
u32 execute(Dev* d, EBuf* e, VpObj* v);
void set_matrix(Dev* d, u32 h, const Mat& m);

}  // namespace d3d

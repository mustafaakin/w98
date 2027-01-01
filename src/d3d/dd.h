// Shared state between DirectDraw (src/ddraw.cpp) and Direct3D (src/d3d).
#pragma once
#include "core.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

extern int g_bpp;
extern u64 g_frames;

namespace dd {

constexpr u32 DDERR(u32 n) { return 0x88760000 | n; }
constexpr u32 E_NOIFACE = 0x80004002, E_INVAL = 0x80070057, E_UNSUP = 0x80004001;
constexpr u32 FOURCC(char a, char b, char c, char d) { return u32(u8(a)) | u32(u8(b)) << 8 | u32(u8(c)) << 16 | u32(u8(d)) << 24; }

struct Pal { u32 obj = 0, caps = 0; int ref = 1; u32 e[256] = {}; u8 a[256] = {}; u32 gen = 1; };
struct Clip { u32 obj = 0, hwnd = 0; int ref = 1; };
struct Key { bool on = false; u32 lo = 0, hi = 0; bool hit(u32 v) const { return v >= lo && v <= hi; } };
struct Rc { int l, t, r, b; int w() const { return r - l; } int h() const { return b - t; } };
struct Priv { std::vector<u8> data; u32 flags = 0; u32 gen = 0; };

struct Gpu;      // GPU copy of a render target or depth buffer (sync.cpp)
struct TexCache; // uploaded texture (sync.cpp)

struct Surf {
    u32 id = 0, obj = 0, caps = 0, mem = 0;
    int w = 0, h = 0, bpp = 16, pitch = 0, ref = 1, ver = 1;
    u32 rm = 0, gm = 0, bm = 0, am = 0, pfflags = 0;
    bool primary = false, owned = true, dead = false;
    Key skey, dkey;
    Pal* pal = nullptr; Clip* clip = nullptr;
    std::vector<Surf*> chain;  // on the front buffer: back buffers (or mip levels on a mip root)
    std::vector<Surf*> attached;
    int Bpp() const { return (bpp + 7) / 8; }

    // 3D / DX6+ extensions
    u32 caps2 = 0, fourcc = 0, stage = 0, prio = 0, lod = 0, dc = 0;
    int dxt = 0;            // 1..5 for DXTn
    bool zbuf = false;
    int zbits = 0;          // declared z depth
    bool mip = false;       // part of a mip chain
    Surf* root = nullptr;   // mip root (self for the root)
    Surf* next = nullptr;   // next mip level
    int mips = 1;           // levels from here down
    u32 gen = 1;            // uniqueness / content generation
    u32 lockfl = 0;
    bool locked = false;
    std::vector<Surf*> explicit_att;
    std::map<std::string, Priv> priv;
    Gpu* gpu = nullptr;
    TexCache* tex = nullptr;
    u32 texobj[2] = {}, texh = 0;
    void* dev1 = nullptr;   // IDirect3DDevice v1 aggregated with this surface
    int bytes() const { return dxt ? pitch * ((h + 3) / 4) : pitch * h; }
};

// ---- provided by ddraw.cpp ----
extern Surf* primary;
Surf* surf_of(u32 obj);     // accepts surface and texture interfaces; null if invalid
u32 surf_addref(Surf* s);
u32 surf_release(Surf* s);
u32 surf_qi(Surf* s, u32 iid, u32 out);
u32 dd_qi(u32 iid, u32 out, int from);
u32 dd_addref();
u32 dd_release();
u32 dd_coop();
void surf_touch(Surf* s);   // CPU contents changed
void surf_touch_primary(Surf* s);  // schedule presentation
void surf_blit(Surf* d, Rc dr, Surf* s, Rc sr);
void surf_copy_pal(Surf* d, Surf* s);
Surf* surf_zbuf(Surf* s);   // attached depth buffer
u32 make_vtable(const char* iface, const std::vector<ComMethod>& m);
u32 com_obj(u32 vt, u32 id, u32 ver, u32 tag);
constexpr u32 TAG_SURF = 0x53555246, TAG_TEX = 0x54455831;

// ---- fmt.cpp ----
inline u32 getpx(const u8* p, int b) {
    switch (b) { case 1: return *p; case 2: { u16 v; memcpy(&v, p, 2); return v; } case 3: return p[0] | p[1] << 8 | p[2] << 16; default: { u32 v; memcpy(&v, p, 4); return v; } }
}
inline void putpx(u8* p, int b, u32 v) { memcpy(p, &v, b); }
int dxt_of(u32 fourcc);
bool has_alpha(const Surf* s);
Pal* pal_of(const Surf* s);
// Decode rect r of s into tightly packed 0xAARRGGBB. With key, matching texels get alpha 0.
void decode(const Surf* s, Rc r, u32* out, const Key* key = nullptr);
// Encode tightly packed 0xAARRGGBB into rect r of s.
void encode(Surf* s, Rc r, const u32* in);
u32 decode1(const Surf* s, u32 v);

// ---- sync.cpp ----
void cpu_read(Surf* s);          // make guest memory current
void cpu_wrote(Surf* s);         // guest memory changed
bool gpu_fill(Surf* d, Rc r, u32 c);
bool gpu_blit(Surf* d, Rc dr, Surf* s, Rc sr, const Key& sk, const Key& dk, u32 fx);
bool gpu_present(Surf* s, const u8* gamma);
void gpu_drop(Surf* s);

// ---- com.cpp ----
u32 d3d_qi(u32 iid, u32 out);              // IDirect3D from IDirectDraw; 1 if not a d3d iid
u32 d3d_surf_qi(Surf* s, u32 iid, u32 out); // textures and v1 devices; 1 if not a d3d iid
void d3d_surf_free(Surf* s);

}  // namespace dd

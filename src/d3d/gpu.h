// Metal backend interface for Direct3D. Implemented in gpu.mm.
#pragma once
#include "cpu.h"

namespace gpu {

constexpr int STAGES = 4;

// Clip-space vertex covering the whole render target.
struct Vtx {
    float x, y, z, w;
    u32 col, spec;      // 0xAARRGGBB
    float fog;          // fog factor (vertex fog) or distance (table fog)
    u32 st;             // state index from state()
    float tc[STAGES][3];
};

struct Stage { u32 cop, ca1, ca2, aop, aa1, aa2, flags, pad; float bias, minlod, pad2[2]; };
enum { SF_TEX = 1, SF_PROJ = 2, SF_KEY = 4, SF_KEYA = 8 };

struct FState {
    float factor[4], fogc[4];
    float fstart, fend, fdens, wscale;
    u32 nst, flags, afunc, aref;
    u32 fogmode, pad[3];
    Stage s[STAGES];
};
enum { FF_SPEC = 1, FF_FOG = 2, FF_OPAQUE = 4 };

struct Key {
    void* tex[STAGES];
    u32 samp[STAGES];
    u32 blend;          // 0 = off, else src | dst << 8 (D3DBLEND)
    u32 depth;          // cmp | write << 4 | stencil << 5
    u32 stencil;        // fail | zfail << 4 | pass << 8 | func << 12 | mask << 16 | wmask << 24
    u32 sref;
    int sc[4];          // guest pixels x, y, w, h
    u8 cull;            // D3DCULL
    u8 wire, wbuf, zbias;
};

// sampler packing
inline u32 sampler(u32 mag, u32 min, u32 mip, u32 au, u32 av, u32 aniso, u32 border) {
    return mag | min << 1 | mip << 2 | au << 4 | av << 7 | aniso << 10 | border << 15;
}

struct Target;

bool init();
Target* target(int w, int h, bool depth, bool scaled);
void target_free(Target* t);
void target_size(Target* t, int& w, int& h);

void* tex(int w, int h, int levels, const u32* const* data);
void tex_free(void* t);
void* target_tex(Target* t);   // sampleable view of a color target (resolves pending work)

void bind(Target* color, Target* depth);
void reserve(int n);   // may flush; call before state()
u32 state(const FState& s);
Vtx* verts(const Key& k, int n);  // triangle list
void fill(Target* t, int x, int y, int w, int h, u32 argb);
void clear_depth(Target* d, int x, int y, int w, int h, float z);
void clear(int x, int y, int w, int h, u32 flags, u32 argb, float z, u32 stencil);

// Draw guest-resolution pixels into a rect of the bound color target.
// mode 0: copy rgba; 1: copy opaque where alpha != 0.
void upload(Target* t, int x, int y, int w, int h, const u32* px, int mode);
void upload_depth(Target* d, const float* z);
void copy(Target* dst, const int* dr, Target* src, const int* sr, bool mirrorx, bool mirrory);
void read(Target* t, u32* out);
const u32* read_ptr(Target* t);  // valid until the next readback
void read_depth(Target* d, float* out);
void present(Target* t, const u8* gamma);
void flush(bool wait);

}  // namespace gpu

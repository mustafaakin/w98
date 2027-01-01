// COM interfaces for IDirect3D 1/2/3/7 and friends.
#include "d3d.h"
#include "vtables.h"
#include "games.h"

namespace d3d {

std::vector<Dev*> devs{nullptr};
std::vector<LightObj*> lights{nullptr};
std::vector<MatObj*> mats{nullptr};
std::vector<VpObj*> viewports{nullptr};
std::vector<VBuf*> vbufs{nullptr};
std::vector<EBuf*> ebufs{nullptr};
std::vector<Surf*> texhandles{nullptr};

namespace {

struct Guid { u32 a; u16 b, c; u8 d[8]; };
const Guid G_RGB = {0xA4665C60, 0x2673, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
const Guid G_RAMP = {0xF2086B20, 0x259F, 0x11CF, {0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
const Guid G_HAL = {0x84E63dE0, 0x46AA, 0x11CF, {0x81, 0x6F, 0x00, 0x00, 0xC0, 0x20, 0x15, 0x6E}};
const Guid G_TNL = {0xf5049e78, 0x4861, 0x11d2, {0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8}};
const Guid* kinds[4] = {&G_HAL, &G_RGB, &G_TNL, &G_RAMP};
int kind_of(u32 g) {
    switch (g) {
    case 0x84E63dE0: return 0;
    case 0xA4665C60: case 0x881949a1: case 0x50936643: return 1;
    case 0xf5049e78: return 2;
    case 0xF2086B20: return 3;
    }
    return -1;
}
bool is_hw(int k) { return k == 0 || k == 2; }

u32 vt3d[8], obj3d[8], vtdev[8], vtvp, vtlight, vtmat1, vtmat, vttex[2], vtvb[2], vteb;

u32 ok(const Args&) { return 0; }
int ver(const Args& a) { return r32(a[0] + 8); }
template <class T> T* mk(std::vector<T*>& v, u32 vt, u32 vr = 0) {
    T* o = new T; o->id = u32(v.size()); v.push_back(o); o->obj = com_obj(vt, o->id, vr, 0x44334421); return o;
}
template <class T> T* O(std::vector<T*>& v, u32 o) { return o ? at(v, com_id(o)) : nullptr; }
template <class T> T* O(std::vector<T*>& v, const Args& a) { return v[com_id(a[0])]; }
u32 out(u32 p, u32 v) { if (!p) return E_INVAL; w32(p, v); return 0; }

using Impl = std::map<std::string, ApiFn>;
template <size_t N> u32 build(const char* name, const VtEnt (&t)[N], const Impl& m) {
    std::vector<ComMethod> v;
    for (auto& e : t) { auto it = m.find(e.name); v.push_back({e.name, e.n, it == m.end() ? nullptr : it->second}); }
    return make_vtable(name, v);
}
#define M(name, ...) m[name] = [](const Args& a) -> u32 __VA_ARGS__

// ---------------- caps ----------------
struct PrimCaps { u32 size, misc, raster, zcmp, src, dst, acmp, shade, tex, filter, blend, addr, sw, sh; };
struct Desc7 {
    u32 dev; PrimCaps line, tri;
    u32 rbits, zbits, minw, minh, maxw, maxh, rep, aspect, aniso;
    float gl, gt, gr, gb, ext;
    u32 stencil, fvf, texop; u16 stages, texs;
    u32 lights; float maxw_; Guid guid; u16 clips, blends; u32 vtx, res[4];
};
static_assert(sizeof(Desc7) == 236);
struct Desc1 {
    u32 size, flags, model, dev, tsize, tcaps, clipping, lsize, lcaps, lmodel, nlights;
    PrimCaps line, tri;
    u32 rbits, zbits, maxbuf, maxv, minw, minh, maxw, maxh, sminw, smaxw, sminh, smaxh, rep, aspect, aniso;
    float gl, gt, gr, gb, ext;
    u32 stencil, fvf, texop; u16 stages, texs;
};
static_assert(sizeof(Desc1) == 252);

Desc7 caps7(int kind) {
    Desc7 c{};
    c.dev = 0x1 | 0x10 | 0x20 | 0x40 | 0x80 | 0x200 | 0x400 | 0x800 | 0x1000 | 0x2000 | 0x20000;
    if (is_hw(kind)) c.dev |= 0x8000 | 0x80000; else c.dev |= 0x100;
    if (kind == 2) c.dev |= 0x10000;
    PrimCaps p{56, 0x72, 0x1 | 0x10 | 0x20 | 0x80 | 0x100 | 0x1000 | 0x2000 | 0x4000 | 0x10000 | 0x20000 | 0x40000 | 0x100000 | 0x200000,
               0xff, 0x1fff, 0x1fff, 0xff, 0xc528a, 0x1 | 0x2 | 0x4 | 0x8 | 0x80 | 0x100 | 0x400, 0x0703073f, 0xff, 0x17, 32, 32};
    c.line = c.tri = p;
    c.rbits = 0x400 | 0x100; c.zbits = 0x400 | 0x200 | 0x100;
    c.minw = c.minh = 1; c.maxw = c.maxh = g_game.num_opt("d3d_maxtex", 2048);
    c.rep = 8192; c.aspect = c.maxw; c.aniso = 16;
    c.gl = c.gt = -8192; c.gr = c.gb = 8192;
    c.stencil = 0xff; c.fvf = 8 | 0x80000; c.texop = 0x9fffff;
    c.stages = c.texs = gpu::STAGES;
    c.lights = 8; c.maxw_ = 1e10f; c.guid = *kinds[kind]; c.clips = 6; c.blends = 4; c.vtx = 0x3f;
    return c;
}
Desc1 caps1(int kind, u32 size) {
    Desc7 s = caps7(kind); Desc1 c{};
    c.size = size; c.flags = 0x7ff; c.model = kind == 3 ? 1 : 2;
    c.dev = s.dev & ~0x18000u;
    c.tsize = 8; c.tcaps = 1; c.clipping = 1;
    c.lsize = 16; c.lcaps = 0xf; c.lmodel = kind == 3 ? 2 : 1; c.nlights = 8;
    s.line.tex &= ~0x500u;
    if (size < 252) s.line.filter &= 0x3f;
    c.line = c.tri = s.line;
    c.rbits = s.rbits; c.zbits = s.zbits; c.maxbuf = 0; c.maxv = size == 172 ? 768 : 65535;  // Moto Racer caps its execute buffer at 64K and drops frames that exceed it
    c.minw = c.minh = 1; c.maxw = s.maxw; c.maxh = s.maxh;
    c.sminw = c.sminh = 1; c.smaxw = c.smaxh = 32;
    c.rep = s.rep; c.aspect = s.aspect; c.aniso = s.aniso;
    c.gl = s.gl; c.gt = s.gt; c.gr = s.gr; c.gb = s.gb;
    c.stencil = s.stencil; c.fvf = s.fvf; c.texop = s.texop; c.stages = s.stages; c.texs = s.texs;
    return c;
}
u32 desc_size(int v) { return v == 1 ? 172 : v == 2 ? 204 : 252; }
// Fill the HAL/HEL pair the way the runtime reports them.
void caps_pair(int kind, u32 size, Desc1& hal, Desc1& hel) {
    if (is_hw(kind)) {
        hal = caps1(kind, size); hel = caps1(1, size); hel.model = 0;
        hel.line.tex &= ~7u; hel.tri.tex &= ~7u;
    } else {
        hal = Desc1{}; hal.size = size; hal.tsize = 8; hal.lsize = 16; hal.line.size = hal.tri.size = 56;
        hel = caps1(kind, size);
    }
}

struct PF { u32 size, flags, fourcc, bits, r, g, b, a; };
const PF texfmts[] = {
    {32, 0x40, 0, 16, 0xf800, 0x7e0, 0x1f, 0},
    {32, 0x40, 0, 16, 0x7c00, 0x3e0, 0x1f, 0},
    {32, 0x41, 0, 16, 0x7c00, 0x3e0, 0x1f, 0x8000},
    {32, 0x41, 0, 16, 0xf00, 0xf0, 0xf, 0xf000},
    {32, 0x40, 0, 32, 0xff0000, 0xff00, 0xff, 0},
    {32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000},
    {32, 0x60, 0, 8, 0, 0, 0, 0},
    {32, 4, FOURCC('D', 'X', 'T', '1'), 0, 0, 0, 0, 0},
    {32, 4, FOURCC('D', 'X', 'T', '2'), 0, 0, 0, 0, 0},
    {32, 4, FOURCC('D', 'X', 'T', '3'), 0, 0, 0, 0, 0},
    {32, 4, FOURCC('D', 'X', 'T', '4'), 0, 0, 0, 0, 0},
    {32, 4, FOURCC('D', 'X', 'T', '5'), 0, 0, 0, 0, 0},
};
const PF zfmts[] = {
    {32, 0x400, 0, 16, 0, 0xffff, 0, 0},
    {32, 0x400, 0, 32, 0, 0xffffff, 0, 0},
    {32, 0x4400, 0, 32, 8, 0xffffff, 0xff000000, 0},
};

u32 get3d(int v) {
    if (!obj3d[v]) obj3d[v] = com_obj(vt3d[v], v, v, 0x44334420);
    return obj3d[v];
}

// ---------------- device lifetime ----------------
u32 dev_obj(Dev* d, int v) {
    if (!d->objs[v]) d->objs[v] = com_obj(vtdev[v], d->id, v, 0x44334421);
    return d->objs[v];
}
Dev* D(const Args& a) { return devs[com_id(a[0])]; }

// Direct3D switches the x87 unit to single precision, round-to-nearest, all exceptions masked.
void fpu_setup() {
    if ((dd_coop() & 0x1000) || !cur) return;
    static u32 stub;
    if (!stub) {
        stub = galloc(16);
        const u8 code[] = {0xd9, 0x2d, 0, 0, 0, 0, 0xc3};  // fldcw [abs32]; ret
        memcpy(gptr(stub), code, sizeof code); w32(stub + 2, stub + 8); w16(stub + 8, 0x7f);
    }
    guest_call(stub, {});
}

u32 create_dev(int v, u32 guid, u32 surf, u32 o) {
    Surf* s = surf_of(surf);
    if (!s || !o || !guid) return E_INVAL;
    int k = kind_of(r32(guid));
    if (k < 0) { logf("d3d: unknown device %s, using HAL", guid_str(guid).c_str()); k = 0; }
    if (!gpu::init()) return DDERR(706);
    Dev* d = new Dev; d->id = u32(devs.size()); devs.push_back(d);
    d->ver = v; d->kind = k; d->rt = s;
    if (v == 1) s->dev1 = d; else surf_addref(s);
    dev_init(d);
    fpu_setup();
    logf("d3d: device v%d kind %d on %dx%dx%d%s", v, k, s->w, s->h, s->bpp, surf_zbuf(s) ? " +z" : "");
    w32(o, d->obj = dev_obj(d, v));
    return 0;
}
void dev_destroy(Dev* d) {
    gpu::flush(false);
    for (auto* v : d->vps) v->dev = nullptr;
    d->vps.clear(); d->vp = nullptr;
    if (d->ver != 1 && d->rt) surf_release(d->rt);
    d->dead = true;
    d->blocks.clear();
}

// ---------------- state blocks ----------------
void blk_apply(Dev* d, Block& b) {
    for (int i = 0; i < 256; i++) if (b.rs[i]) set_rs(d, i, b.s.rs[i]);
    for (int i = 0; i < 256; i++) if (b.ts[i] && i % 32 != ADDR) d->s.ts[i / 32][i % 32] = b.s.ts[i / 32][i % 32];
    for (int i = 0; i < 8; i++) { if (b.tex[i]) d->s.tex[i] = b.s.tex[i]; if (b.ts[i * 32 + ADDR]) d->s.ts[i][ADDR] = b.s.ts[i][ADDR]; }
    for (int i = 0; i < 24; i++) if (b.xf[i]) d->s.xf[i] = b.s.xf[i];
    for (int i = 0; i < 32; i++) if (b.clip[i]) d->s.clip[i] = b.s.clip[i];
    if (b.vp) d->s.vp = b.s.vp;
    if (b.mat) d->s.mat = b.s.mat;
    for (auto& [i, f] : b.lights) {
        auto& l = d->s.lights[i];
        if (f & 1) l.l = b.s.lights[i].l;
        if (f & 2) l.on = b.s.lights[i].on;
    }
}
void blk_capture(Dev* d, Block& b) {
    b.s = d->s;
}
bool vtx_state(int i) {
    switch (i) {
    case CULLMODE: case FOGCOLOR: case FOGTABLE: case FOGSTART: case FOGEND: case FOGDENS: case RANGEFOG: case AMBIENT:
    case COLORVERTEX: case FOGVERT: case CLIPPING: case LIGHTING: case LOCALVIEWER: case EXTENTS: case NORMALIZE:
    case DIFFSRC: case AMBSRC: case SPECSRC: case EMISSRC: case VBLEND: case CLIPPLANE: case SHADEMODE: case SPECULAR: return true;
    }
    return false;
}
u32 blk_add(Dev* d, std::unique_ptr<Block> b) { d->blocks.push_back(std::move(b)); return u32(d->blocks.size() - 1); }
Block* blk(Dev* d, u32 h) { return h && h < d->blocks.size() ? d->blocks[h].get() : nullptr; }
Light def_light() { Light l; l.type = 3; l.diff = {1, 1, 1, 0}; l.dir = {0, 0, 1}; return l; }

// ---------------- drawing helpers ----------------
u32 dp(const Args& a, u32 prim, u32 fvf, const u8* p, u32 n, u32 idx, u32 ni, u32 fl) {
    if (!n || (idx && !ni)) return 0;
    Src s;
    if (!src_fvf(s, fvf, p)) return p ? DDERR(ver(a) <= 2 ? 737 : 2048) : E_INVAL;
    return draw(D(a), prim, s, n, idx ? (const u16*)gptr(idx) : nullptr, ni, fl);
}
const u8* gp(u32 a) { return a ? MEM + a : nullptr; }

u32 spheres(Dev* d, int v, u32 c, u32 r, u32 n, u32 o) {
    if (v < 7 && d->vp) vp_activate(d, d->vp);
    Mat m = wvp(d);
    V4 pl[6];
    for (int i = 0; i < 6; i++) {
        float q[4];
        for (int j = 0; j < 4; j++) {
            float x = m(j, 0), y = m(j, 1), z = m(j, 2), w = m(j, 3);
            q[j] = i == 0 ? w + x : i == 1 ? w - x : i == 2 ? w - y : i == 3 ? w + y : i == 4 ? z : w - z;
        }
        float l = len({q[0], q[1], q[2]}); if (l > 0) for (float& f : q) f /= l;
        pl[i] = {q[0], q[1], q[2], q[3]};
    }
    for (u32 i = 0; i < n; i++) {
        V3 p = rd<V3>(c + 12 * i); float rad = rf(r + 4 * i); u32 res = 0; bool in = false, outside = false;
        for (int j = 0; j < 6; j++) {
            float dist = pl[j].x * p.x + pl[j].y * p.y + pl[j].z * p.z + pl[j].w;
            int k = dist < -rad ? 2 : dist < rad ? 1 : 0;
            if (!k) continue;
            if (k == 2) outside = true; else in = true;
            if (v == 7) res |= (k == 2 ? 0x1001u : 1u) << j; else res |= u32(k) << (2 + 2 * j);
        }
        if (v != 7) res |= outside ? 2 : in ? 1 : 0;
        w32(o + 4 * i, res);
    }
    return 0;
}

template <class T> T* next_of(std::vector<T*>& l, T* ref, u32 fl) {
    if (l.empty()) return nullptr;
    if (fl == 2) return l.front();
    if (fl == 4) return l.back();
    auto it = std::find(l.begin(), l.end(), ref);
    return it != l.end() && it + 1 != l.end() ? *(it + 1) : nullptr;
}

u32 tex_iface(Surf* s, int v) {
    if (!s->texobj[v - 1]) s->texobj[v - 1] = com_obj(vttex[v - 1], s->id, v, TAG_TEX);
    return s->texobj[v - 1];
}

void build_dev(int v) {
    Impl m;
    M("QueryInterface", {
        Dev* d = D(a); u32 g = r32(a[1]);
        if (d->ver == 1) {
            if (g == 0x64108800) { surf_addref(d->rt); return out(a[2], d->obj); }
            return surf_qi(d->rt, a[1], a[2]);
        }
        int w = g == 0 ? ver(a) : g == 0x64108800 ? 1 : g == 0x93281501 ? 2 : g == 0xb0ab3b60 ? 3 : g == 0xf5049e79 ? 7 : 0;
        if (!w || (w == 7) != (d->ver == 7)) { w32(a[2], 0); return E_NOIFACE; }
        d->ref++; return out(a[2], dev_obj(d, w));
    });
    M("AddRef", { Dev* d = D(a); return d->ver == 1 ? surf_addref(d->rt) : u32(++d->ref); });
    M("Release", {
        Dev* d = D(a);
        if (d->ver == 1) return surf_release(d->rt);
        if (d->ref > 0 && !--d->ref) dev_destroy(d);
        return d->ref;
    });
    m["Initialize"] = ok;
    if (v == 7) M("GetCaps", { if (!a[1]) return E_INVAL; wr(a[1], caps7(D(a)->kind)); return 0; });
    else M("GetCaps", {
        Dev* d = D(a); Desc1 hal, hel; caps_pair(d->kind, desc_size(ver(a)), hal, hel);
        if (is_hw(d->kind)) hel.model = 2;
        for (int i = 1; i <= 2; i++) if (a[i]) {
            u32 sz = r32(a[i]); if (sz != 172 && sz != 204 && sz != 252) sz = desc_size(ver(a));
            Desc1& c = i == 1 ? hal : hel; c.size = sz; memcpy(gptr(a[i]), &c, sz);
        }
        return 0;
    });
    M("EnumTextureFormats", {
        if (!a[1]) return E_INVAL;
        int vv = ver(a); u32 p = galloc(128);
        int n = vv <= 2 ? 7 : int(std::size(texfmts));
        for (int i = 0; i < n; i++) {
            if (vv <= 2) { memset(gptr(p), 0, 108); w32(p, 108); w32(p + 4, 0x1001); wr(p + 72, texfmts[i]); w32(p + 104, 0x1000); }
            else wr(p, texfmts[i]);
            if (!guest_call(a[1], {p, a[2]})) break;
        }
        gfree(p); return 0;
    });
    M("BeginScene", { D(a)->in_scene = true; fpu_setup(); return 0; });
    M("EndScene", { D(a)->in_scene = false; return 0; });
    M("GetDirect3D", { dd_addref(); return out(a[1], get3d(ver(a))); });
    M("GetStats", { if (!a[1]) return E_INVAL; memcpy(gptr(a[1] + 4), D(a)->stats, 20); return 0; });
    M("SwapTextureHandles", {
        Surf *x = surf_of(a[1]), *y = surf_of(a[2]);
        if (!x || !y || !x->texh || !y->texh) return E_INVAL;
        std::swap(x->texh, y->texh); texhandles[x->texh] = x; texhandles[y->texh] = y;
        Surf*& t = D(a)->s.tex[0]; if (t == x) t = y; else if (t == y) t = x;
        return 0;
    });
    // v1
    M("CreateExecuteBuffer", {
        u32 p = a[1]; if (!p) return E_INVAL;
        EBuf* e = mk(ebufs, vteb);
        u32 fl = r32(p + 4);
        e->caps = fl & 2 ? r32(p + 8) : 1; e->size = r32(p + 12);
        if ((fl & 4) && r32(p + 16)) { e->mem = r32(p + 16); e->owned = false; }
        else e->mem = galloc(e->size + 64);
        e->data[0] = 48;
        return out(a[2], e->obj);
    });
    M("Execute", { EBuf* e = O(ebufs, a[1]); if (!e) return E_INVAL; return execute(D(a), e, O(viewports, a[2])); });
    m["Pick"] = ok;
    M("GetPickRecords", { if (a[1]) w32(a[1], 0); return 0; });
    M("CreateMatrix", { matrices.push_back(Mat{}); return out(a[1], u32(matrices.size() - 1)); });
    M("SetMatrix", { if (!a[1] || a[1] >= matrices.size()) return E_INVAL; set_matrix(D(a), a[1], rd<Mat>(a[2])); return 0; });
    M("GetMatrix", { if (!a[1] || a[1] >= matrices.size()) return E_INVAL; wr(a[2], matrices[a[1]]); return 0; });
    m["DeleteMatrix"] = ok;
    // viewports
    M("AddViewport", { Dev* d = D(a); VpObj* p = O(viewports, a[1]); if (!p) return E_INVAL; p->dev = d; p->ref++; d->vps.push_back(p); return 0; });
    M("DeleteViewport", {
        Dev* d = D(a); VpObj* p = O(viewports, a[1]); if (!p || p->dev != d) return E_INVAL;
        std::erase(d->vps, p); p->dev = nullptr; if (p->ref) p->ref--;
        if (d->vp == p) d->vp = nullptr;
        return 0;
    });
    M("NextViewport", { VpObj* p = next_of(D(a)->vps, O(viewports, a[1]), a[3]); if (p) p->ref++; return out(a[2], p ? p->obj : 0); });
    M("SetCurrentViewport", { Dev* d = D(a); VpObj* p = O(viewports, a[1]); if (!p) return E_INVAL; d->vp = p; vp_activate(d, p); return 0; });
    M("GetCurrentViewport", { Dev* d = D(a); if (!d->vp) { w32(a[1], 0); return DDERR(775); } d->vp->ref++; return out(a[1], d->vp->obj); });
    M("SetRenderTarget", {
        Dev* d = D(a); Surf* s = surf_of(a[1]); if (!s) return E_INVAL;
        if (s != d->rt) { surf_addref(s); surf_release(d->rt); d->rt = s; }
        return 0;
    });
    M("GetRenderTarget", { Dev* d = D(a); surf_addref(d->rt); return out(a[1], d->rt->obj); });
    M("Begin", {
        Dev* d = D(a); d->bprim = a[1]; d->bfvf = fvf_of(ver(a), a[2]); d->bflags = a[3]; d->bstride = fvf_size(d->bfvf);
        d->bverts.clear(); d->bindices.clear(); d->bidx = false; d->begun = d->bstride != 0;
        return d->begun ? 0 : DDERR(737);
    });
    M("BeginIndexed", {
        Dev* d = D(a); d->bprim = a[1]; d->bfvf = fvf_of(ver(a), a[2]); d->bflags = a[5]; d->bstride = fvf_size(d->bfvf);
        if (!d->bstride) return DDERR(737);
        d->bverts.assign(MEM + a[3], MEM + a[3] + a[4] * d->bstride); d->bindices.clear(); d->bidx = d->begun = true;
        return 0;
    });
    M("Vertex", { Dev* d = D(a); if (!d->begun) return DDERR(771); d->bverts.insert(d->bverts.end(), MEM + a[1], MEM + a[1] + d->bstride); return 0; });
    M("Index", { Dev* d = D(a); if (!d->begun) return DDERR(771); d->bindices.push_back(u16(a[1])); return 0; });
    M("End", {
        Dev* d = D(a); if (!d->begun) return DDERR(771); d->begun = false;
        Src s; u32 n = u32(d->bverts.size() / d->bstride);
        if (!n || (d->bidx && d->bindices.empty()) || !src_fvf(s, d->bfvf, d->bverts.data())) return 0;
        return draw(d, d->bprim, s, n, d->bidx ? d->bindices.data() : nullptr, u32(d->bindices.size()), d->bflags);
    });
    M("GetRenderState", { return out(a[2], get_rs(D(a), a[1])); });
    M("SetRenderState", { return set_rs(D(a), a[1], a[2]); });
    M("GetLightState", { return out(a[2], get_ls(D(a), a[1])); });
    M("SetLightState", { return set_ls(D(a), a[1], a[2]); });
    M("SetTransform", { if (!a[2]) return E_INVAL; set_xf(D(a), a[1], rd<Mat>(a[2])); return 0; });
    M("GetTransform", { if (!a[2] || a[1] >= 24) return E_INVAL; wr(a[2], D(a)->s.xf[a[1]]); return 0; });
    M("MultiplyTransform", { if (!a[2] || a[1] >= 24) return E_INVAL; Dev* d = D(a); d->s.xf[a[1]] = mul(rd<Mat>(a[2]), d->s.xf[a[1]]); return 0; });
    M("DrawPrimitive", { return dp(a, a[1], fvf_of(ver(a), a[2]), gp(a[3]), a[4], 0, 0, a[5]); });
    M("DrawIndexedPrimitive", { if (!a[5] || !a[6]) return 0; return dp(a, a[1], fvf_of(ver(a), a[2]), gp(a[3]), a[4], a[5], a[6], a[7]); });
    M("SetClipStatus", { if (a[1]) memcpy(D(a)->clipst, gptr(a[1]), 32); return 0; });
    M("GetClipStatus", {
        if (!a[1]) return E_INVAL; Dev* d = D(a); auto& vp = d->s.vp;
        w32(a[1], 2); w32(a[1] + 4, 0);
        float f[6] = {float(vp.x), float(vp.x + vp.w), float(vp.y), float(vp.y + vp.h), 0, 1};
        memcpy(gptr(a[1] + 8), f, 24); return 0;
    });
    M("DrawPrimitiveStrided", { Src s; if (!src_strided(s, a[2], a[3])) return E_INVAL; return draw(D(a), a[1], s, a[4], nullptr, 0, a[5]); });
    M("DrawIndexedPrimitiveStrided", {
        Src s; if (!src_strided(s, a[2], a[3])) return E_INVAL;
        if (!a[5] || !a[6]) return 0;
        return draw(D(a), a[1], s, a[4], (const u16*)gptr(a[5]), a[6], a[7]);
    });
    M("DrawPrimitiveVB", {
        VBuf* b = O(vbufs, a[2]); if (!b) return E_INVAL;
        if (a[3] >= b->n) return 0;
        return dp(a, a[1], b->fvf, MEM + b->mem + a[3] * b->stride, std::min(a[4], b->n - a[3]), 0, 0, a[5]);
    });
    if (v == 7) M("DrawIndexedPrimitiveVB", {
        VBuf* b = O(vbufs, a[2]); if (!b) return E_INVAL;
        if (a[3] >= b->n || !a[5] || !a[6]) return 0;
        return dp(a, a[1], b->fvf, MEM + b->mem + a[3] * b->stride, a[4], a[5], a[6], a[7]);
    });
    else M("DrawIndexedPrimitiveVB", {
        VBuf* b = O(vbufs, a[2]); if (!b) return E_INVAL;
        if (!a[3] || !a[4]) return 0;
        return dp(a, a[1], b->fvf, MEM + b->mem, b->n, a[3], a[4], a[5]);
    });
    M("ComputeSphereVisibility", { return spheres(D(a), ver(a), a[1], a[2], a[3], a[5]); });
    M("GetTexture", {
        if (a[1] >= 8) return E_INVAL; Surf* s = D(a)->s.tex[a[1]];
        if (!s || s->dead) return out(a[2], 0);
        surf_addref(s); return out(a[2], ver(a) == 7 ? s->obj : tex_iface(s, 2));
    });
    M("SetTexture", { if (a[1] >= 8) return E_INVAL; set_tex(D(a), a[1], surf_of(a[2])); return 0; });
    M("GetTextureStageState", {
        if (a[1] >= 8) return E_INVAL; u32* t = D(a)->s.ts[a[1]];
        return out(a[3], a[2] == ADDR ? t[ADDRU] : a[2] < 32 ? t[a[2]] : 0);
    });
    M("SetTextureStageState", { if (a[1] >= 8) return E_INVAL; set_ts(D(a), a[1], a[2], a[3]); return 0; });
    M("ValidateDevice", { if (a[1]) w32(a[1], 1); return 0; });
    // v7
    M("Clear", { Dev* d = D(a); clear(d, d->s.vp, a[1], a[2], a[3], a[4], a.f(5), a[6]); return 0; });
    M("SetViewport", {
        if (!a[1]) return E_INVAL; Dev* d = D(a);
        if (d->rec) { d->rec->s.vp = rd<Viewport>(a[1]); d->rec->vp = true; } else d->s.vp = rd<Viewport>(a[1]);
        return 0;
    });
    M("GetViewport", { if (!a[1]) return E_INVAL; wr(a[1], D(a)->s.vp); return 0; });
    M("SetMaterial", {
        if (!a[1]) return E_INVAL; Dev* d = D(a);
        if (d->rec) { d->rec->s.mat = rd<Material>(a[1]); d->rec->mat = true; } else d->s.mat = rd<Material>(a[1]);
        return 0;
    });
    M("GetMaterial", { if (!a[1]) return E_INVAL; wr(a[1], D(a)->s.mat); return 0; });
    M("SetLight", {
        if (!a[2]) return E_INVAL; Dev* d = D(a);
        if (d->rec) { d->rec->s.lights[a[1]].l = rd<Light>(a[2]); d->rec->lights[a[1]] |= 1; } else d->s.lights[a[1]].l = rd<Light>(a[2]);
        return 0;
    });
    M("GetLight", { Dev* d = D(a); auto it = d->s.lights.find(a[1]); if (it == d->s.lights.end()) return E_INVAL; wr(a[2], it->second.l); return 0; });
    M("LightEnable", {
        Dev* d = D(a);
        if (d->rec) {
            auto& l = d->rec->s.lights[a[1]]; int& f = d->rec->lights[a[1]];
            if (!(f & 1) && !d->s.lights.count(a[1])) { l.l = def_light(); f |= 1; }
            l.on = a[2] != 0; f |= 2; return 0;
        }
        auto& l = d->s.lights[a[1]]; if (!l.l.type) l.l = def_light(); l.on = a[2] != 0; return 0;
    });
    M("GetLightEnable", { Dev* d = D(a); auto it = d->s.lights.find(a[1]); if (it == d->s.lights.end()) return E_INVAL; return out(a[2], it->second.on ? 128 : 0); });
    M("SetClipPlane", {
        if (a[1] >= 32) return E_INVAL; Dev* d = D(a);
        if (d->rec) { d->rec->s.clip[a[1]] = rd<V4>(a[2]); d->rec->clip[a[1]] = 1; } else d->s.clip[a[1]] = rd<V4>(a[2]);
        return 0;
    });
    M("GetClipPlane", { if (a[1] >= 32) return E_INVAL; wr(a[2], D(a)->s.clip[a[1]]); return 0; });
    M("BeginStateBlock", { Dev* d = D(a); if (d->rec) return DDERR(2101); d->rec = std::make_unique<Block>(); return 0; });
    M("EndStateBlock", { Dev* d = D(a); if (!d->rec) return DDERR(2102); return out(a[1], blk_add(d, std::move(d->rec))); });
    M("ApplyStateBlock", { Dev* d = D(a); Block* b = blk(d, a[1]); if (!b) return DDERR(2100); blk_apply(d, *b); return 0; });
    M("CaptureStateBlock", { Dev* d = D(a); Block* b = blk(d, a[1]); if (!b) return DDERR(2100); blk_capture(d, *b); return 0; });
    M("DeleteStateBlock", { Dev* d = D(a); if (!blk(d, a[1])) return DDERR(2100); d->blocks[a[1]].reset(); return 0; });
    M("CreateStateBlock", {
        Dev* d = D(a); u32 t = a[1]; if (t < 1 || t > 3) return E_INVAL;
        auto b = std::make_unique<Block>(); b->s = d->s;
        for (int i = 7; i < 160; i++) if (t == 1 || (t == 3) == vtx_state(i) || i == SHADEMODE || i == SPECULAR || (i >= FOGCOLOR && i <= FOGDENS)) b->rs[i] = 1;
        for (int s = 0; s < 8; s++) for (int k = 1; k <= 24; k++) {
            bool vs = k == TCI || k == TTFF;
            if (k != ADDR && (t == 1 || (t == 3) == vs)) b->ts[s * 32 + k] = 1;
        }
        if (t != 2) for (auto& [i, l] : d->s.lights) b->lights[i] = 3;
        if (t == 1) { b->tex.set(); b->xf.set(); b->clip.set(); b->vp = b->mat = true; }
        return out(a[2], blk_add(d, std::move(b)));
    });
    m["PreLoad"] = ok;
    M("Load", {
        Surf *dst = surf_of(a[1]), *src = surf_of(a[3]); if (!dst || !src) return E_INVAL;
        if (!a[2] && !a[4] && dst->w == src->w && dst->h == src->h) return tex_load(dst, src);
        int x = a[2] ? (s32)r32(a[2]) : 0, y = a[2] ? (s32)r32(a[2] + 4) : 0;
        Rc r = a[4] ? rd<Rc>(a[4]) : Rc{0, 0, src->w, src->h};
        surf_copy_pal(dst, src);
        if (src->skey.on) dst->skey = src->skey;
        for (; src && dst; src = src->next) {
            if (src->w == dst->w && src->h == dst->h) {
                surf_blit(dst, {x, y, x + std::max(1, r.w()), y + std::max(1, r.h())}, src, {r.l, r.t, r.l + std::max(1, r.w()), r.t + std::max(1, r.h())});
                dst = dst->next;
            }
            x /= 2; y /= 2; r = {r.l / 2, r.t / 2, (r.r + 1) / 2, (r.b + 1) / 2};
        }
        return 0;
    });
    M("GetInfo", { if (a[2] && a[3] < 4096) memset(gptr(a[2]), 0, a[3]); return 1; });
    switch (v) {
    case 1: vtdev[v] = build("IDirect3DDevice", vt_IDirect3DDevice, m); break;
    case 2: vtdev[v] = build("IDirect3DDevice2", vt_IDirect3DDevice2, m); break;
    case 3: vtdev[v] = build("IDirect3DDevice3", vt_IDirect3DDevice3, m); break;
    case 7: vtdev[v] = build("IDirect3DDevice7", vt_IDirect3DDevice7, m); break;
    }
}


// ---------------- IDirect3D ----------------
void build_3d(int v) {
    Impl m;
    M("QueryInterface", { return dd_qi(a[1], a[2], ver(a) == 7 ? 7 : 1); });
    M("AddRef", { return dd_addref(); });
    M("Release", { return dd_release(); });
    m["Initialize"] = ok;
    if (v == 7) M("EnumDevices", {
        if (!a[1]) return E_INVAL;
        struct { int k; const char *desc, *name; } L[] = {
            {1, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation"},
            {0, "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL"},
            {2, "Microsoft Direct3D Hardware Transform and Lighting acceleration capable device", "Direct3D T&L HAL"}};
        u32 p = galloc(256);
        for (auto& e : L) {
            wr(p, caps7(e.k)); u32 ds = gstrdup(e.desc), nm = gstrdup(e.name);
            u32 r = guest_call(a[1], {ds, nm, p, a[2]});
            gfree(ds); gfree(nm);
            if (!r) break;
        }
        gfree(p); return 0;
    });
    else M("EnumDevices", {
        if (!a[1]) return E_INVAL;
        int vv = ver(a); u32 sz = desc_size(vv);
        struct { int k; const char *desc, *name; } L[] = {
            {3, "Microsoft Direct3D Mono(Ramp) Software Emulation", "Ramp Emulation"},
            {1, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation"},
            {0, "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL"}};
        u32 p = galloc(1024);
        for (auto& e : L) {
            if (e.k == 3 && vv > 2) continue;
            Desc1 hal, hel; caps_pair(e.k, sz, hal, hel);
            wr(p, *kinds[e.k]); memcpy(gptr(p + 256), &hal, sz); memcpy(gptr(p + 512), &hel, sz);
            gstrcpy(p + 32, e.desc, 128); gstrcpy(p + 160, e.name, 64);
            if (!guest_call(a[1], {p, p + 32, p + 160, p + 256, p + 512, a[2]})) break;
        }
        gfree(p); return 0;
    });
    M("FindDevice", {
        u32 s = a[1], r = a[2]; if (!s || !r) return E_INVAL;
        u32 fl = r32(s + 4); int k = 0;
        if (fl & 2) { k = kind_of(r32(s + 16)); if (k < 0) return DDERR(255); }
        else if ((fl & 4) && !r32(s + 8)) k = (fl & 1) && r32(s + 12) == 1 ? 3 : 1;
        else if ((fl & 1) && r32(s + 12) == 1) k = 3;
        u32 tot = r32(r), sz = (tot - 20) / 2;
        if (sz != 172 && sz != 204 && sz != 252) sz = desc_size(ver(a));
        Desc1 hal, hel; caps_pair(k, sz, hal, hel);
        if (fl & 2) memcpy(gptr(r + 4), gptr(s + 16), 16); else wr(r + 4, *kinds[k]);
        memcpy(gptr(r + 20), &hal, sz); memcpy(gptr(r + 20 + sz), &hel, sz);
        return 0;
    });
    M("CreateLight", { return out(a[1], mk(lights, vtlight)->obj); });
    M("CreateMaterial", { MatObj* o = mk(mats, vtmat); o->raw[0] = 80; o->obj1 = com_obj(vtmat1, o->id, 1, 0x44334421); return out(a[1], ver(a) == 1 ? o->obj1 : o->obj); });
    M("CreateViewport", { return out(a[1], mk(viewports, vtvp, ver(a))->obj); });
    M("CreateDevice", { return create_dev(ver(a), a[1], a[2], a[3]); });
    M("CreateVertexBuffer", {
        u32 p = a[1]; if (!p) return E_INVAL;
        u32 fvf = r32(p + 8), n = r32(p + 12), st = fvf_size(fvf);
        if (!st) return DDERR(2048);
        VBuf* b = mk(vbufs, vtvb[ver(a) == 7], ver(a));
        b->caps = r32(p + 4); b->fvf = fvf; b->n = n; b->stride = st; b->mem = galloc(n * st + 64);
        return out(a[2], b->mem ? b->obj : 0);
    });
    M("EnumZBufferFormats", {
        if (!a[2]) return E_INVAL; u32 p = galloc(32);
        for (auto& f : zfmts) { wr(p, f); if (!guest_call(a[2], {p, a[3]})) break; }
        gfree(p); return 0;
    });
    m["EvictManagedTextures"] = ok;
    switch (v) {
    case 1: vt3d[v] = build("IDirect3D", vt_IDirect3D, m); break;
    case 2: vt3d[v] = build("IDirect3D2", vt_IDirect3D2, m); break;
    case 3: vt3d[v] = build("IDirect3D3", vt_IDirect3D3, m); break;
    case 7: vt3d[v] = build("IDirect3D7", vt_IDirect3D7, m); break;
    }
}

#define UNK(tab) \
    M("QueryInterface", { O(tab, a)->ref++; return out(a[2], a[0]); }); \
    M("AddRef", { return ++O(tab, a)->ref; }); \
    M("Release", { auto* o = O(tab, a); return o->ref > 0 ? --o->ref : 0; }); \
    m["Initialize"] = ok;

void build_misc() {
    {
        Impl m; UNK(lights)
        M("SetLight", {
            LightObj* o = O(lights, a); u32 p = a[1]; if (!p) return E_INVAL;
            u32 sz = std::min<u32>(r32(p), 80); if (sz < 76) sz = 76;
            memset(o->raw, 0, 80); memcpy(o->raw, gptr(p), sz);
            o->flags = sz >= 80 ? o->raw[19] : 1;
            Light& l = o->l; l = Light{};
            l.type = o->raw[1]; l.diff = rd<C4>(p + 8);
            if (!(o->flags & 2)) l.spec = l.diff;
            memcpy(&l.pos, gptr(p + 24), 52);
            o->legacy = sz < 80;
            return 0;
        });
        M("GetLight", { LightObj* o = O(lights, a); u32 sz = std::min<u32>(r32(a[1]), 80); if (sz < 4) sz = 76; memcpy(gptr(a[1] + 4), o->raw + 1, sz - 4); return 0; });
        vtlight = build("IDirect3DLight", vt_IDirect3DLight, m);
    }
    {
        Impl m; UNK(mats)
        M("QueryInterface", { MatObj* o = O(mats, a); u32 g = r32(a[1]); o->ref++; return out(a[2], !g ? a[0] : g == 0x4417C144 ? o->obj1 : o->obj); });
        M("SetMaterial", {
            MatObj* o = O(mats, a); u32 p = a[1]; if (!p) return E_INVAL;
            u32 sz = std::min<u32>(r32(p), 80); if (sz < 72) sz = 80;
            memset(o->raw, 0, 80); memcpy(o->raw, gptr(p), sz); o->raw[0] = 80;
            memcpy(&o->m, o->raw + 1, 68); o->texh = o->raw[18];
            for (Dev* d : devs) if (d && !d->dead && d->ver < 7 && d->ls[1] == o->id) d->s.mat = o->m;
            return 0;
        });
        M("GetMaterial", { MatObj* o = O(mats, a); u32 sz = std::min<u32>(r32(a[1]), 80); if (sz < 4) sz = 80; memcpy(gptr(a[1] + 4), o->raw + 1, sz - 4); return 0; });
        M("GetHandle", { return out(a[2], O(mats, a)->id); });
        m["Reserve"] = m["Unreserve"] = ok;
        vtmat1 = build("IDirect3DMaterial", vt_IDirect3DMaterial, m);
        vtmat = build("IDirect3DMaterial2", vt_IDirect3DMaterial2, m);
    }
    {
        Impl m;
        M("QueryInterface", { Surf* s = surf_of(a[0]); return s ? surf_qi(s, a[1], a[2]) : E_INVAL; });
        M("AddRef", { Surf* s = surf_of(a[0]); return s ? surf_addref(s) : 0; });
        M("Release", { Surf* s = surf_of(a[0]); return s ? surf_release(s) : 0; });
        m["Initialize"] = m["Unload"] = ok;
        M("GetHandle", { Surf* s = surf_of(a[0]); return s ? out(a[2], tex_handle(s)) : E_INVAL; });
        M("PaletteChanged", { Surf* s = surf_of(a[0]); if (s) s->gen++; return 0; });
        M("Load", { Surf *d = surf_of(a[0]), *s = surf_of(a[1]); return d && s ? tex_load(d, s) : E_INVAL; });
        vttex[0] = build("IDirect3DTexture", vt_IDirect3DTexture, m);
        vttex[1] = build("IDirect3DTexture2", vt_IDirect3DTexture2, m);
    }
    {
        Impl m; UNK(vbufs)
        M("Release", { VBuf* b = O(vbufs, a); if (b->ref > 0 && !--b->ref) { gfree(b->mem); b->mem = 0; b->n = 0; b->dead = true; } return b->ref; });
        M("Lock", { VBuf* b = O(vbufs, a); if (a[3]) w32(a[3], b->n * b->stride); return out(a[2], b->mem); });
        m["Unlock"] = m["Optimize"] = ok;
        M("GetVertexBufferDesc", { VBuf* b = O(vbufs, a); w32(a[1] + 4, b->caps); w32(a[1] + 8, b->fvf); w32(a[1] + 12, b->n); return 0; });
        M("ProcessVertices", {
            VBuf *b = O(vbufs, a), *s = O(vbufs, a[4]); Dev* d = O(devs, a[6]); Src src;
            if (!s || !d || !src_fvf(src, s->fvf, MEM + s->mem)) return E_INVAL;
            if (a[5] < s->n) process_vb(d, b, a[2], std::min(a[3], s->n - a[5]), src, a[5], a[1], a[7]);
            return 0;
        });
        M("ProcessVerticesStrided", {
            VBuf* b = O(vbufs, a); Dev* d = O(devs, a[6]); Src src;
            if (!d || !src_strided(src, a[5], a[4])) return E_INVAL;
            process_vb(d, b, a[2], a[3], src, 0, a[1], a[7]); return 0;
        });
        vtvb[0] = build("IDirect3DVertexBuffer", vt_IDirect3DVertexBuffer, m);
        vtvb[1] = build("IDirect3DVertexBuffer7", vt_IDirect3DVertexBuffer7, m);
    }
    {
        Impl m; UNK(ebufs)
        M("Release", { EBuf* e = O(ebufs, a); if (e->ref > 0 && !--e->ref) { if (e->owned) gfree(e->mem); e->size = 0; e->pv.clear(); e->dead = true; } return e->ref; });
        M("Lock", { EBuf* e = O(ebufs, a); u32 v[5] = {20, 7, e->caps, e->size, e->mem}; memcpy(gptr(a[1]), v, 20); return 0; });
        m["Unlock"] = m["Optimize"] = m["Validate"] = ok;
        M("SetExecuteData", { memcpy(O(ebufs, a)->data, gptr(a[1]), 48); return 0; });
        M("GetExecuteData", { memcpy(gptr(a[1]), O(ebufs, a)->data, 48); return 0; });
        vteb = build("IDirect3DExecuteBuffer", vt_IDirect3DExecuteBuffer, m);
    }
}

VpObj* VP(const Args& a) { return viewports[com_id(a[0])]; }
u32 vp_set(VpObj* v, u32 p, int kind) {
    if (!p) return E_INVAL;
    memcpy(v->raw, gptr(p), 44); v->raw[0] = 44; v->kind = kind;
    if (v->dev && v->dev->vp == v) vp_activate(v->dev, v);
    return 0;
}
u32 vp_get(VpObj* v, u32 p, int kind) {
    if (!p) return E_INVAL;
    if (!v->kind) return DDERR(773);
    u32 r[11]; memcpy(r, v->raw, 44);
    float w = r[3], h = r[4];
    if (v->kind == 2 && kind == 1) {
        float cx = F(r[5]), cy = F(r[6]), cw = F(r[7]), ch = F(r[8]);
        r[5] = U(w / cw); r[6] = U(h / ch); r[7] = U(cx + cw); r[8] = U(cy); r[9] = U(0); r[10] = U(1);
    } else if (v->kind == 1 && kind == 2) {
        float cw = w / F(r[5]), ch = h / F(r[6]);
        r[5] = U(-cw / 2); r[6] = U(ch / 2); r[7] = U(cw); r[8] = U(ch); r[9] = U(0); r[10] = U(1);
    }
    memcpy(gptr(p), r, 44); return 0;
}
u32 vp_clear(VpObj* v, u32 n, u32 rects, u32 fl, u32 c, float z, u32 st) {
    if (!v->dev) return DDERR(774);
    if (!n || !rects) return 0;
    Viewport vp = v->dev->s.vp; Mat cm;
    if (v->kind) vp_map(v, vp, cm);
    clear(v->dev, vp, n, rects, fl, c, z, st);
    return 0;
}

void build_vp() {
    Impl m; UNK(viewports)
    M("GetViewport", { return vp_get(VP(a), a[1], 1); });
    M("SetViewport", { return vp_set(VP(a), a[1], 1); });
    M("GetViewport2", { return vp_get(VP(a), a[1], 2); });
    M("SetViewport2", { return vp_set(VP(a), a[1], 2); });
    M("TransformVertices", {
        VpObj* v = VP(a); Dev* d = v->dev; u32 t = a[2];
        if (!d) return DDERR(774);
        if (!t) return E_INVAL;
        vp_activate(d, v);
        Mat mm = wvp(d);
        u32 in = r32(t + 4), is = r32(t + 8), o = r32(t + 12), os = r32(t + 16), h = r32(t + 20);
        bool clip = a[3] & 1; u32 all = clip ? ~0u : 0, any = 0;
        for (u32 i = 0; i < a[1]; i++, in += is, o += os) {
            PV p; p.c = xf(mm, rd<V3>(in));
            if (clip) {
                u32 cc = clip_code(p.c); all &= cc; any |= cc;
                if (h) { w32(h + 16 * i, cc); memcpy(gptr(h + 16 * i + 4), &p.c, 12); }
                if (cc) { wr(o, p.c); continue; }
            }
            float s[4]; to_screen(d, p, s); memcpy(gptr(o), s, 16);
            if (is >= 32 && os >= 32) memmove(gptr(o + 16), gptr(in + 16), 16);
        }
        if (clip) { w32(t + 28, all); w32(t + 32, any); }
        if (a[4]) w32(a[4], all);
        if (d->vp && d->vp != v) vp_activate(d, d->vp);
        return 0;
    });
    M("SetBackground", { VP(a)->bg = a[1]; return 0; });
    M("GetBackground", { u32 b = VP(a)->bg; if (a[1]) w32(a[1], b); if (a[2]) w32(a[2], b != 0); return 0; });
    M("SetBackgroundDepth", { VP(a)->bgz = surf_of(a[1]); return 0; });
    M("GetBackgroundDepth", { Surf* s = VP(a)->bgz; if (s) surf_addref(s); if (a[1]) w32(a[1], s ? s->obj : 0); if (a[2]) w32(a[2], s != nullptr); return 0; });
    m["SetBackgroundDepth2"] = m["SetBackgroundDepth"];
    m["GetBackgroundDepth2"] = m["GetBackgroundDepth"];
    M("Clear", { VpObj* v = VP(a); MatObj* b = at(mats, v->bg); return vp_clear(v, a[1], a[2], a[3] & 3, b ? pack(b->m.diff) : 0, 1, 0); });
    M("Clear2", { return vp_clear(VP(a), a[1], a[2], a[3], a[4], a.f(5), a[6]); });
    M("AddLight", {
        VpObj* v = VP(a); LightObj* l = O(lights, a[1]); if (!l) return E_INVAL;
        if (l->vp) return DDERR(751);
        l->vp = v; l->ref++; v->lights.push_back(l); return 0;
    });
    M("DeleteLight", {
        VpObj* v = VP(a); LightObj* l = O(lights, a[1]);
        if (!l || l->vp != v) return E_INVAL;
        std::erase(v->lights, l); l->vp = nullptr; if (l->ref) l->ref--; return 0;
    });
    M("NextLight", {
        LightObj* l = next_of(VP(a)->lights, O(lights, a[1]), a[3]);
        if (l) l->ref++;
        out(a[2], l ? l->obj : 0); return l ? 0 : E_INVAL;
    });
    vtvp = build("IDirect3DViewport", vt_IDirect3DViewport3, m);
}

void init() {
    if (vtvp) return;
    build_misc(); build_vp();
    for (int v : {1, 2, 3, 7}) { build_3d(v); build_dev(v); }
}
}  // namespace

u32 tex_handle(Surf* s) {
    if (!s->texh) { s->texh = u32(texhandles.size()); texhandles.push_back(s); }
    return s->texh;
}
u32 tex_load(Surf* d, Surf* s) {
    if (d == s) return 0;
    if (d->dead || s->dead) return DDERR(725);
    if (d->w != s->w || d->h != s->h) return DDERR(725);
    surf_copy_pal(d, s);
    d->caps &= ~0x04000000u;
    for (; d && s && d->w == s->w && d->h == s->h; d = d->next, s = s->next) {
        if (s->skey.on) d->skey = s->skey;
        surf_blit(d, {0, 0, d->w, d->h}, s, {0, 0, s->w, s->h});
    }
    return 0;
}

}  // namespace d3d

namespace dd {
using namespace d3d;
u32 d3d_qi(u32 iid, u32 o) {
    u32 g = r32(iid);
    int v = g == 0x3BBA0080 ? 1 : g == 0x6aae1ec1 ? 2 : g == 0xbb223240 ? 3 : g == 0xf5049e77 ? 7 : 0;
    if (!v) return 1;
    init();
    dd_addref(); w32(o, get3d(v));
    return 0;
}
u32 d3d_surf_qi(Surf* s, u32 iid, u32 o) {
    u32 g = r32(iid);
    if (g == 0x2CDCD9E0 || g == 0x93281502) {
        init(); surf_addref(s); w32(o, tex_iface(s, g == 0x2CDCD9E0 ? 1 : 2)); return 0;
    }
    if (kind_of(g) >= 0 || (g == 0x64108800 && s->dev1)) {
        init(); surf_addref(s);
        if (s->dev1) { w32(o, ((Dev*)s->dev1)->obj); return 0; }
        u32 r = create_dev(1, iid, s->obj, o);
        if (r) surf_release(s);
        return r;
    }
    if (s->dev1 && (g == 0x93281501 || g == 0xb0ab3b60)) { w32(o, 0); return E_NOIFACE; }  // probed by d3drm
    return 1;
}
void d3d_surf_free(Surf* s) {
    if (s->dev1) { dev_destroy((Dev*)s->dev1); s->dev1 = nullptr; }
    if (s->texh) { texhandles[s->texh] = nullptr; s->texh = 0; }
    for (Dev* d : devs) if (d) for (auto& t : d->s.tex) if (t == s) t = nullptr;
}
}  // namespace dd

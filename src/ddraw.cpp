// DirectDraw 1-7: software surfaces in guest memory, presented through the host.
// Render targets used by Direct3D also carry a GPU copy (src/d3d/sync.cpp).
#include "d3d/dd.h"

namespace dd { Surf* primary; }

namespace {
using namespace dd;

std::vector<Surf*> surfs{nullptr};
std::vector<Pal*> pals{nullptr};
std::vector<Clip*> clips{nullptr};
u32 vt_dd[8], vt_surf, vt_pal, vt_clip, vt_gamma;
u32 dd_obj[8];
int dd_ref = 1;
u32 coop;
bool dirty;
u64 last_present, last_flip;
std::vector<u32> frame;
u32 lut16[65536];
u32 lut_key[3];
u16 gamma_ramp[768];
bool gamma_on;
u8 glut[3][256];

Surf* S(const Args& a) { return surfs[com_id(a[0])]; }
Surf* Sof(u32 o) { return surf_of(o); }
int ver_of(u32 o) { return r32(o + 8); }

void set_fmt(Surf* s, int bpp) {
    s->bpp = bpp; s->am = 0;
    if (bpp == 8) { s->pfflags = 0x60; s->rm = s->gm = s->bm = 0; }
    else if (bpp == 16) { s->pfflags = 0x40; s->rm = 0xf800; s->gm = 0x7e0; s->bm = 0x1f; }
    else { s->pfflags = 0x40; s->rm = 0xff0000; s->gm = 0xff00; s->bm = 0xff; }
}
void put_pf(u32 p, const Surf* s) {
    u32 v[] = {32, s->pfflags, s->fourcc, (u32)(s->dxt ? 0 : s->zbits ? s->zbits : s->bpp), s->rm, s->gm, s->bm, s->am};
    memcpy(gptr(p), v, 32);
}
void put_desc(u32 p, const Surf* s, u32 mem) {
    u32 sz = r32(p); if (sz != 124) sz = 108;
    memset(gptr(p), 0, sz);
    u32 fl = 1 | 2 | 4 | 8 | 0x1000;
    w32(p, sz); w32(p + 8, s->h); w32(p + 12, s->w); w32(p + 16, s->pitch);
    if (s->dxt) { fl = (fl & ~8u) | 0x80000; w32(p + 16, s->bytes()); }
    if (s->mip) { fl |= 0x20000; w32(p + 24, s->mips); }
    else if (!s->chain.empty()) { fl |= 0x20; w32(p + 20, s->chain.size()); }
    if (s->zbuf && sz == 108) { fl |= 0x40; w32(p + 24, s->zbits); }
    if (sz == 124) { w32(p + 108, s->caps2); w32(p + 120, s->stage); }
    if (mem) { fl |= 0x800; w32(p + 36, mem); }
    if (s->dkey.on) { fl |= 0x4000; w32(p + 48, s->dkey.lo); w32(p + 52, s->dkey.hi); }
    if (s->skey.on) { fl |= 0x10000; w32(p + 64, s->skey.lo); w32(p + 68, s->skey.hi); }
    w32(p + 4, fl);
    put_pf(p + 72, s);
    w32(p + 104, s->caps);
}

u32 chan(u32 v, u32 m) {
    if (!m) return 0;
    int sh = __builtin_ctz(m); u32 mx = m >> sh;
    return ((v & m) >> sh) * 255 / mx;
}
u32 pack(u32 c, u32 m) {
    if (!m) return 0;
    int sh = __builtin_ctz(m); u32 mx = m >> sh;
    return ((c * mx + 127) / 255) << sh;
}
u32 to_rgb(Surf* s, u32 v) {
    if (s->bpp == 8) { Pal* p = s->pal ? s->pal : primary ? primary->pal : nullptr; return p ? p->e[v & 255] : v * 0x010101; }
    return chan(v, s->rm) << 16 | chan(v, s->gm) << 8 | chan(v, s->bm);
}
u32 from_rgb(Surf* s, u32 c) { return pack((c >> 16) & 255, s->rm) | pack((c >> 8) & 255, s->gm) | pack(c & 255, s->bm); }

void present() {
    Surf* s = primary; if (!s) return;
    dirty = false; last_present = now_us();
    if (s->gpu && gpu_present(s, gamma_on ? &glut[0][0] : nullptr)) { g_frames++; return; }
    frame.resize(s->w * s->h);
    const u8* base = MEM + s->mem;
    if (s->bpp == 16 && (lut_key[0] != s->rm || lut_key[1] != s->gm || lut_key[2] != s->bm)) {
        lut_key[0] = s->rm; lut_key[1] = s->gm; lut_key[2] = s->bm;
        for (u32 i = 0; i < 65536; i++) lut16[i] = 0xff000000 | to_rgb(s, i);
    }
    u32 pal[256];
    if (s->bpp == 8) for (int i = 0; i < 256; i++) pal[i] = 0xff000000 | (s->pal ? s->pal->e[i] : i * 0x010101);
    for (int y = 0; y < s->h; y++) {
        const u8* r = base + y * s->pitch; u32* o = &frame[y * s->w];
        switch (s->bpp) {
        case 8: for (int x = 0; x < s->w; x++) o[x] = pal[r[x]]; break;
        case 16: for (int x = 0; x < s->w; x++) o[x] = lut16[((const u16*)r)[x]]; break;
        case 24: for (int x = 0; x < s->w; x++) o[x] = 0xff000000 | r[3 * x] | r[3 * x + 1] << 8 | r[3 * x + 2] << 16; break;
        default: for (int x = 0; x < s->w; x++) o[x] = 0xff000000 | ((const u32*)r)[x];
        }
    }
    if (gamma_on) for (u32& c : frame) c = 0xff000000 | glut[0][(c >> 16) & 255] << 16 | glut[1][(c >> 8) & 255] << 8 | glut[2][c & 255];
    g_frames++;
    host_present(frame.data(), s->w, s->h);
}
void touch(Surf* s) { cpu_wrote(s); if (s == primary) dirty = true; }

void vsync() {
    u64 n = now_us(), period = 16667;
    u64 next = (n / period + 1) * period;
    u32 ms = (next - n) / 1000;
    if (ms) sched_sleep(ms); else sched_yield();
}

Surf* mk_surf(int w, int h, int bpp, u32 caps) {
    auto* s = new Surf; s->id = surfs.size(); surfs.push_back(s);
    s->w = w; s->h = h; s->caps = caps; set_fmt(s, bpp);
    s->obj = com_obj(vt_surf, s->id, 0, TAG_SURF);
    return s;
}
void alloc_surf(Surf* s) {
    if (s->dxt) s->pitch = ((s->w + 3) / 4) * (s->dxt == 1 ? 8 : 16);
    else s->pitch = (s->w * s->Bpp() + 3) & ~3;
    s->mem = galloc(s->bytes() + 4096);
}
void priv_free(Priv& p) {
    if ((p.flags & 1) && p.data.size() == 4) { u32 o; memcpy(&o, p.data.data(), 4); if (o) guest_call(r32(r32(o) + 8), {o}); }
}
void free_surf(Surf* s) {
    if (s->dead) return;
    s->dead = true;
    d3d_surf_free(s);
    gpu_drop(s);
    for (auto& [k, p] : s->priv) priv_free(p);
    s->priv.clear();
    for (auto* c : s->chain) free_surf(c);
    for (auto* c : s->explicit_att) surf_release(c);
    s->explicit_att.clear();
    if (primary == s) primary = nullptr;
    if (s->owned) gfree(s->mem);
}

Rc getrc(u32 p, Surf* s) { if (!p) return {0, 0, s->w, s->h}; return {(s32)r32(p), (s32)r32(p + 4), (s32)r32(p + 8), (s32)r32(p + 12)}; }
Rc cliprc(Rc r, Surf* s) { return {std::max(r.l, 0), std::max(r.t, 0), std::min(r.r, s->w), std::min(r.b, s->h)}; }

void fill(Surf* d, Rc r, u32 c) {
    if (d->dead || d->dxt) return;
    if (d->gpu && gpu_fill(d, r, c)) { surf_touch_primary(d); return; }
    r = cliprc(r, d); int b = d->Bpp();
    for (int y = r.t; y < r.b; y++) {
        u8* p = MEM + d->mem + y * d->pitch + r.l * b;
        if (b == 1) { if (r.w() > 0) memset(p, c, r.w()); }
        else for (int x = 0; x < r.w(); x++) putpx(p + x * b, b, c);
    }
    touch(d);
}
void blit(Surf* d, Rc dr, Surf* s, Rc sr, Key sk, Key dk, u32 fx) {
    if (dr.w() <= 0 || dr.h() <= 0 || sr.w() <= 0 || sr.h() <= 0) return;
    if (d->dead || s->dead) return;
    if (d == primary && s->gpu && dr.w() * 2 >= d->w && dr.h() * 2 >= d->h) {
        // Games that present 3D frames with Blt instead of Flip get the same pacing.
        if (now_us() - last_flip < 15000) vsync();
        last_flip = now_us();
        if (d->dead || s->dead) return;
        if (gpu_blit(d, dr, s, sr, sk, dk, fx)) { present(); return; }
    }
    if ((d->gpu || s->gpu) && gpu_blit(d, dr, s, sr, sk, dk, fx)) { surf_touch_primary(d); return; }
    cpu_read(s); cpu_read(d);
    if (d->dxt || s->dxt) {
        if (d->dxt && d->dxt == s->dxt) {
            int bs = d->dxt == 1 ? 8 : 16;
            int bw = std::min({(sr.w() + 3) / 4, (s->w - sr.l + 3) / 4, (d->w - dr.l + 3) / 4});
            int bh = std::min({(sr.h() + 3) / 4, (s->h - sr.t + 3) / 4, (d->h - dr.t + 3) / 4});
            if (bw > 0 && sr.l >= 0 && sr.t >= 0 && dr.l >= 0 && dr.t >= 0)
                for (int y = 0; y < bh; y++)
                    memmove(MEM + d->mem + (dr.t / 4 + y) * d->pitch + dr.l / 4 * bs, MEM + s->mem + (sr.t / 4 + y) * s->pitch + sr.l / 4 * bs, bw * bs);
        } else if (s->dxt && !d->dxt && dr.w() == sr.w() && dr.h() == sr.h()) {
            Rc c = cliprc(dr, d);
            int ox = sr.l - dr.l, oy = sr.t - dr.t;
            c = {std::max(c.l, -ox), std::max(c.t, -oy), std::min(c.r, s->w - ox), std::min(c.b, s->h - oy)};
            if (c.w() > 0 && c.h() > 0) {
                std::vector<u32> px(c.w() * c.h());
                decode(s, {c.l + ox, c.t + oy, c.r + ox, c.b + oy}, px.data());
                encode(d, c, px.data());
            }
        }
        touch(d); return;
    }
    Rc c = cliprc(dr, d);
    int db = d->Bpp(), sb = s->Bpp();
    bool same = db == sb && d->rm == s->rm && d->gm == s->gm;
    bool mx = fx & 2, my = fx & 4;
    std::vector<u8> tmp; const u8* src = MEM + s->mem;
    if (s->mem == d->mem) { tmp.assign(src, src + s->pitch * s->h); src = tmp.data(); }
    if (same && !sk.on && !dk.on && !mx && !my && dr.w() == sr.w() && dr.h() == sr.h()) {
        int ox = sr.l - dr.l, oy = sr.t - dr.t;
        c.l = std::max(c.l, -ox); c.t = std::max(c.t, -oy);
        c.r = std::min(c.r, s->w - ox); c.b = std::min(c.b, s->h - oy);
        if (c.w() > 0) for (int y = c.t; y < c.b; y++)
            memcpy(MEM + d->mem + y * d->pitch + c.l * db, src + (y + oy) * s->pitch + (c.l + ox) * sb, c.w() * db);
        touch(d); return;
    }
    u32 mask = sb == 4 ? 0xffffffff : (1u << (sb * 8)) - 1;
    sk.lo &= mask; sk.hi &= mask;
    for (int y = c.t; y < c.b; y++) {
        int yy = y - dr.t; if (my) yy = dr.h() - 1 - yy;
        int sy = sr.t + (s64)yy * sr.h() / dr.h();
        if (sy < 0 || sy >= s->h) continue;
        const u8* srow = src + sy * s->pitch; u8* drow = MEM + d->mem + y * d->pitch;
        for (int x = c.l; x < c.r; x++) {
            int xx = x - dr.l; if (mx) xx = dr.w() - 1 - xx;
            int sx = sr.l + (dr.w() == sr.w() ? xx : (int)((s64)xx * sr.w() / dr.w()));
            if (sx < 0 || sx >= s->w) continue;
            u32 v = getpx(srow + sx * sb, sb);
            if (sk.on && sk.hit(v)) continue;
            if (dk.on && !dk.hit(getpx(drow + x * db, db))) continue;
            putpx(drow + x * db, db, same ? v : from_rgb(d, to_rgb(s, v)));
        }
    }
    touch(d);
}

u32 ok(const Args&) { return 0; }
u32 one(const Args&) { return 1; }

// ---------- palette ----------
Pal* P(const Args& a) { return pals[com_id(a[0])]; }
void pal_set(Pal* p, u32 base, u32 n, u32 src) {
    for (u32 i = 0; i < n && base + i < 256; i++) {
        u32 e = r32(src + 4 * i);
        p->e[base + i] = (e & 0xff) << 16 | (e & 0xff00) | ((e >> 16) & 0xff);
        p->a[base + i] = e >> 24;
    }
    p->gen++;
    if (primary && primary->pal == p) dirty = true;
}
u32 qi_self(const Args& a) { w32(a[2], a[0]); return 0; }

// ---------- surface ----------
u32 s_qi(const Args& a) { return surf_qi(S(a), a[1], a[2]); }
u32 s_qi_(Surf* s, u32 iid, u32 out) {
    u32 g = r32(iid);
    switch (g) {
    case 0: case 0x6C14DB81: case 0x57805885: case 0xDA044E00: case 0x0B2B8630: case 0x06675a80:
        s->ref++; w32(out, s->obj); return 0;
    case 0x69C11C3E: w32(out, com_new(vt_gamma, s->id)); return 0;
    }
    if (u32 r = d3d_surf_qi(s, iid, out); r != 1) return r;
    logf("ddraw surface QI %s unsupported", guid_str(iid).c_str());
    w32(out, 0); return E_NOIFACE;
}
u32 s_blt(const Args& a) {
    Surf* d = S(a); Surf* s = Sof(a[2]); u32 fl = a[4], fx = a[5];
    Rc dr = getrc(a[1], d);
    if (fl & 0x2000400) { fill(d, dr, fx ? r32(fx + 80) : 0); return 0; }
    if ((fl & 0x20000) && fx) {
        u32 rop = r32(fx + 8);
        if (rop == 0x42) { fill(d, dr, 0); return 0; }
        if (rop == 0xff0062) { fill(d, dr, 0xffffffff); return 0; }
    }
    if (!s) return E_INVAL;
    Key sk, dk;
    if (fl & 0x8000) sk = s->skey;
    if ((fl & 0x10000) && fx) sk = {true, r32(fx + 92), r32(fx + 96)};
    if (fl & 0x2000) dk = d->dkey;
    if ((fl & 0x4000) && fx) dk = {true, r32(fx + 84), r32(fx + 88)};
    blit(d, dr, s, getrc(a[3], s), sk, dk, (fl & 0x800) && fx ? r32(fx + 4) : 0);
    return 0;
}
u32 s_bltfast(const Args& a) {
    Surf* d = S(a); Surf* s = Sof(a[3]); if (!s) return E_INVAL;
    Rc sr = getrc(a[4], s); int x = a[1], y = a[2];
    blit(d, {x, y, x + sr.w(), y + sr.h()}, s, sr, a[5] & 1 ? s->skey : Key{}, a[5] & 2 ? d->dkey : Key{}, 0);
    return 0;
}
u32 s_flip(const Args& a) {
    Surf* s = S(a);
    if (s->chain.empty() || s->mip) return DDERR(582);
    if (!(a[2] & 8) && now_us() - last_flip < 15000) vsync();
    last_flip = now_us();
    auto sw = [](Surf* x, Surf* y) { std::swap(x->mem, y->mem); std::swap(x->gpu, y->gpu); x->gen++; y->gen++; };
    if (Surf* t = Sof(a[1])) sw(s, t);
    else {
        sw(s, s->chain[0]);
        for (size_t i = 0; i + 1 < s->chain.size(); i++) sw(s->chain[i], s->chain[i + 1]);
    }
    if (s == primary) present();
    return 0;
}
u32 s_attached(const Args& a) {
    Surf* s = S(a); u32 want = r32(a[1]);
    Surf* r = nullptr;
    u32 want2 = s->ver == 7 ? r32(a[1] + 4) : 0;
    for (auto* t : s->attached) if (!t->dead && (t->caps & want) == want && (t->caps2 & want2) == want2) { r = t; break; }
    if (!r && want2) for (auto* t : s->attached) if (!t->dead && (t->caps & want) == want) { r = t; break; }
    if (!r && !s->attached.empty() && (want & 0x14)) r = s->attached[0];
    if (!r) { w32(a[2], 0); return DDERR(255); }
    r->ref++; w32(a[2], r->obj); return 0;
}
u32 s_lock(const Args& a) {
    Surf* s = S(a); u32 m = s->mem;
    cpu_read(s); s->lockfl = a[3]; s->locked = true;
    if (a[1] && s->dxt) m += (s32)r32(a[1] + 4) / 4 * s->pitch + (s32)r32(a[1]) / 4 * (s->dxt == 1 ? 8 : 16);
    else if (a[1]) m += (s32)r32(a[1] + 4) * s->pitch + (s32)r32(a[1]) * s->Bpp();
    put_desc(a[2], s, m); return 0;
}
u32 s_setkey(const Args& a) {
    Surf* s = S(a); Key k;
    if (a[2]) { k = {true, r32(a[2]), r32(a[2] + 4)}; if (!(a[1] & 1) || k.hi < k.lo) k.hi = k.lo; }
    if (a[1] & 8) s->skey = k;
    if (a[1] & 2) s->dkey = k;
    s->gen++;
    return 0;
}
u32 s_getkey(const Args& a) {
    Surf* s = S(a); Key k = a[1] & 8 ? s->skey : s->dkey;
    if (!k.on) return DDERR(215);
    w32(a[2], k.lo); w32(a[2] + 4, k.hi); return 0;
}

// ---------- ddraw ----------
u32 get_dd(int v) {
    if (!dd_obj[v]) { dd_obj[v] = com_new(vt_dd[v], v); w32(dd_obj[v] + 8, v); }
    return dd_obj[v];
}
u32 d_qi(const Args& a) { return dd_qi(a[1], a[2], ver_of(a[0])); }
u32 d_qi_(u32 iid, u32 out, int from) {
    u32 g = r32(iid); int v = 0;
    switch (g) {
    case 0: v = from; break;
    case 0x15e65ec0: v = 7; break;
    case 0x6C14DB80: v = 1; break;
    case 0xB3A6F3E0: v = 2; break;
    case 0x618f8ad4: v = 3; break;
    case 0x9c59509a: v = 4; break;
    }
    if (!v) {
        if (u32 r = d3d_qi(iid, out); r != 1) return r;
        logf("ddraw QI %s unsupported", guid_str(iid).c_str()); w32(out, 0); return E_NOIFACE;
    }
    dd_ref++; w32(out, get_dd(v)); return 0;
}
u32 d_create(const Args& a) {
    u32 p = a[1], fl = r32(p + 4), caps = fl & 1 ? r32(p + 104) : 0;
    int w = fl & 4 ? r32(p + 12) : g_screen_w, h = fl & 2 ? r32(p + 8) : g_screen_h;
    bool prim = caps & 0x200;
    if (prim) { w = g_screen_w; h = g_screen_h; caps |= 0x8000 | 0x4000 | 0x10000000; }
    else {
        if (!(caps & 0x800)) caps |= 0x4000 | 0x10000000;
        if (!(caps & 0x21080)) caps |= 0x40;
    }
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) { logf("ddraw bad surface %dx%d", w, h); return E_INVAL; }
    Surf* s = mk_surf(w, h, g_bpp, caps);
    s->ver = ver_of(a[0]);
    bool v2 = r32(p) == 124;
    if (v2) { s->caps2 = r32(p + 108); if (fl & 0x100000) s->stage = r32(p + 120); }
    if ((fl & 0x1000) && !prim) {
        u32 pf = p + 72; s->pfflags = r32(pf + 4); s->bpp = r32(pf + 12);
        s->rm = r32(pf + 16); s->gm = r32(pf + 20); s->bm = r32(pf + 24); s->am = r32(pf + 28);
        if (s->pfflags & 4) {
            s->fourcc = r32(pf + 8); s->dxt = dxt_of(s->fourcc);
            if (!s->dxt) { logf("ddraw unsupported fourcc %08x", s->fourcc); s->dead = true; return DDERR(145); }
            s->bpp = s->dxt == 1 ? 4 : 8; s->rm = s->gm = s->bm = s->am = 0;
        }
    }
    if ((caps & 0x20000) && !prim) {
        s->zbuf = true;
        int z = (fl & 0x1000) && (s->pfflags & 0x400) && s->bpp ? s->bpp : (fl & 0x40) && r32(p + 24) ? (int)r32(p + 24) : 16;
        if (!(s->pfflags & 0x400)) { s->pfflags = 0x400; s->rm = s->gm = s->bm = s->am = 0; }
        s->zbits = z;
        s->bpp = z <= 16 ? 16 : 32;
        if (!s->gm) s->gm = z >= 32 ? 0xffffffff : (1u << z) - 1;
    }
    if (!s->dxt && s->bpp != 8 && s->bpp != 16 && s->bpp != 24 && s->bpp != 32) {
        logf("ddraw unsupported format %x/%d", s->pfflags, s->bpp); s->dead = true; return DDERR(510);
    }
    if ((fl & 0x800) && r32(p + 36)) { s->mem = r32(p + 36); s->pitch = fl & 8 ? r32(p + 16) : w * s->Bpp(); s->owned = false; }
    else alloc_surf(s);
    if (fl & 0x10000) s->skey = {true, r32(p + 64), std::max(r32(p + 64), r32(p + 68))};
    if (fl & 0x4000) s->dkey = {true, r32(p + 48), std::max(r32(p + 48), r32(p + 52))};
    int nb = fl & 0x20 ? r32(p + 20) : 0;
    if ((caps & 0x400000) && !prim) {
        s->mip = true; s->root = s;
        int mx = 1; while ((std::max(w, h) >> mx) > 0) mx++;
        int n = fl & 0x20000 ? std::clamp<int>(r32(p + 24), 1, mx) : (caps & 8) ? mx : 1;
        s->mips = n; Surf* prev = s;
        for (int i = 1; i < n; i++) {
            Surf* b = mk_surf(std::max(1, w >> i), std::max(1, h >> i), s->bpp, caps);
            b->rm = s->rm; b->gm = s->gm; b->bm = s->bm; b->am = s->am; b->pfflags = s->pfflags; b->ver = s->ver;
            b->fourcc = s->fourcc; b->dxt = s->dxt; b->caps2 = s->caps2 | 0x10000; b->stage = s->stage;
            b->mip = true; b->root = s; b->mips = n - i;
            alloc_surf(b); s->chain.push_back(b); prev->attached.push_back(b); prev->next = b; prev = b;
        }
    } else if (nb > 0 && nb < 8) {
        s->caps |= 0x20; Surf* prev = s;
        for (int i = 0; i < nb; i++) {
            Surf* b = mk_surf(w, h, s->bpp, (caps & ~(0x200 | 0x8000 | 0x20)) | (i == 0 ? 4 : 0));
            b->rm = s->rm; b->gm = s->gm; b->bm = s->bm; b->am = s->am; b->pfflags = s->pfflags; b->ver = s->ver;
            alloc_surf(b); s->chain.push_back(b); prev->attached.push_back(b); prev = b;
        }
        prev->attached.push_back(s);
    }
    if (prim) { primary = s; dirty = true; logf("ddraw primary %dx%dx%d, %d back buffers", w, h, s->bpp, nb); }
    else TRACE("ddraw surface %dx%dx%d caps=%x", w, h, s->bpp, caps);
    w32(a[2], s->obj); return 0;
}
u32 d_mode(const Args& a) {
    int w = a[1], h = a[2], bpp = a[3];
    logf("ddraw mode %dx%dx%d", w, h, bpp);
    if (w <= 0 || h <= 0) return E_INVAL;
    set_screen(w, h); g_bpp = bpp;
    return 0;
}
void mode_desc(u32 p, int w, int h, int bpp) {
    Surf s; s.w = w; s.h = h; set_fmt(&s, bpp); s.pitch = w * s.Bpp();
    put_desc(p, &s, 0); w32(p + 4, (r32(p + 4) & ~1u) | 0x40000); w32(p + 24, 60);
}
u32 d_enum(const Args& a) {
    static const int modes[][2] = {{320, 200}, {320, 240}, {512, 384}, {640, 400}, {640, 480}, {800, 600}, {1024, 768}};
    u32 f = a[2], d = galloc(124);
    for (int bpp : {8, 16, 32}) for (auto& m : modes) {
        if (f) {
            u32 fl = r32(f + 4);
            if ((fl & 4) && (int)r32(f + 12) != m[0]) continue;
            if ((fl & 2) && (int)r32(f + 8) != m[1]) continue;
            if ((fl & 0x1000) && (int)r32(f + 84) != bpp) continue;
        }
        w32(d, ver_of(a[0]) >= 4 ? 124 : 108); mode_desc(d, m[0], m[1], bpp);
        if (!guest_call(a[4], {d, a[3]})) { gfree(d); return 0; }
    }
    gfree(d); return 0;
}
void put_caps(u32 p) {
    if (!p) return;
    u32 sz = r32(p); if (sz < 8 || sz > 1024) sz = 316;
    u32 c[100] = {};
    u32 caps = 0x1 | 0x100000 | 0x10000000 | 0x40 | 0x200 | 0x400 | 0x8000 | 0x10000 | 0x20000 | 0x80000 | 0x400000 | 0x4000000 | 0x20000000 | 0x40000000 | 0x80000000;
    u32 ck = 0x1 | 0x200 | 0x400, fx = 0x3fcf0;
    c[0] = sz; c[1] = caps; c[2] = 1 | 0x800 | 0x1000 | 0x8000 | 0x20000 | 0x80000 | 0x400000 | 0x800000; c[3] = ck; c[4] = fx; c[6] = 4 | 0x40;
    c[14] = 0x400 | 0x200 | 0x100; c[15] = 64 << 20; c[16] = 60 << 20;
    c[25 + 6] = 1 << 12;  // SRCCOPY
    c[33] = 0x4 | 0x8 | 0x10 | 0x20 | 0x40 | 0x100 | 0x200 | 0x1000 | 0x2000 | 0x4000 | 0x8000 | 0x20000 | 0x400000 | 0x10000000;
    for (int o : {43, 54, 65}) { c[o] = caps; c[o + 1] = ck; c[o + 2] = fx; c[o + 9] = 1 << 12; }
    c[91] = c[33]; c[92] = 0x10 | 0x20000;
    memcpy(gptr(p), c, std::min<u32>(sz, sizeof c));
    if (sz > sizeof c) memset(gptr(p + sizeof c), 0, sz - sizeof c);
}
u32 d_pal(const Args& a) {
    auto* p = new Pal; u32 id = pals.size(); pals.push_back(p);
    p->caps = a[1]; p->obj = com_new(vt_pal, id);
    if (a[2]) pal_set(p, 0, a[1] & 1 ? 16 : 256, a[2]);
    w32(a[3], p->obj); return 0;
}
u32 mk_clip() { auto* c = new Clip; u32 id = clips.size(); clips.push_back(c); return c->obj = com_new(vt_clip, id); }

u32 build_dd(int v) {
    return com_vtable("IDirectDraw", {
        {"QueryInterface", 2, d_qi},
        {"AddRef", 0, [](const Args&) -> u32 { return ++dd_ref; }},
        {"Release", 0, [](const Args&) -> u32 { return dd_ref > 0 ? --dd_ref : 0; }},
        {"Compact", 0, ok},
        {"CreateClipper", 3, [](const Args& a) -> u32 { w32(a[2], mk_clip()); return 0; }},
        {"CreatePalette", 4, d_pal},
        {"CreateSurface", 3, d_create},
        {"DuplicateSurface", 2, nullptr},
        {"EnumDisplayModes", 4, d_enum},
        {"EnumSurfaces", 4, ok},
        {"FlipToGDISurface", 0, ok},
        {"GetCaps", 2, [](const Args& a) -> u32 { put_caps(a[1]); put_caps(a[2]); return 0; }},
        {"GetDisplayMode", 1, [](const Args& a) -> u32 { mode_desc(a[1], g_screen_w, g_screen_h, g_bpp); return 0; }},
        {"GetFourCCCodes", 2, [](const Args& a) -> u32 {
            u32 n = ver_of(a[0]) >= 4 ? 5 : 0;
            if (a[2]) for (u32 i = 0; i < std::min<u32>(r32(a[1]), n); i++) w32(a[2] + 4 * i, FOURCC('D', 'X', 'T', '1' + i));
            w32(a[1], n); return 0; }},
        {"GetGDISurface", 1, [](const Args& a) -> u32 { if (!primary) return DDERR(255); primary->ref++; w32(a[1], primary->obj); return 0; }},
        {"GetMonitorFrequency", 1, [](const Args& a) -> u32 { w32(a[1], 60); return 0; }},
        {"GetScanLine", 1, [](const Args& a) -> u32 { w32(a[1], (now_us() % 16667) * g_screen_h / 16667); return 0; }},
        {"GetVerticalBlankStatus", 1, [](const Args& a) -> u32 { w32(a[1], now_us() % 16667 < 2000); return 0; }},
        {"Initialize", 1, ok},
        {"RestoreDisplayMode", 0, ok},
        {"SetCooperativeLevel", 2, [](const Args& a) -> u32 { coop = a[2]; TRACE("ddraw coop %x %x", a[1], a[2]); return 0; }},
        {"SetDisplayMode", v == 1 ? 3 : 5, d_mode},
        {"WaitForVerticalBlank", 2, [](const Args&) -> u32 { if (dirty) present(); vsync(); return 0; }},
        {"GetAvailableVidMem", 3, [](const Args& a) -> u32 { if (a[2]) w32(a[2], 64 << 20); if (a[3]) w32(a[3], 60 << 20); return 0; }},
        {"GetSurfaceFromDC", 2, [](const Args& a) -> u32 {
            for (Surf* s : surfs) if (s && !s->dead && s->dc && s->dc == a[1]) { s->ref++; w32(a[2], s->obj); return 0; }
            if (a[2]) w32(a[2], 0); return DDERR(255); }},
        {"RestoreAllSurfaces", 0, ok},
        {"TestCooperativeLevel", 0, ok},
        {"GetDeviceIdentifier", 2, [](const Args& a) -> u32 {
            u32 p = a[1]; if (!p) return E_INVAL;
            bool v7 = ver_of(a[0]) == 7;
            memset(gptr(p), 0, v7 ? 1072 : 1064); gstrcpy(p, "nvdisp.drv", 512); gstrcpy(p + 512, "NVIDIA RIVA TNT2", 512);
            w32(p + 1024, 0x000a0c1c); w32(p + 1028, 0x0004000c);   // 4.12.1.3100
            w32(p + 1032, 0x10de); w32(p + 1036, 0x28); w32(p + 1044, 0x11);
            w32(p + 1048, 0xd7b71e3e); w32(p + 1052, 0x11cf4368); w32(p + 1056, 0x200063b0); w32(p + 1060, 0x35cdc2af);
            if (v7) w32(p + 1064, 1);
            return 0; }},
        {"StartModeTest", 3, [](const Args&) -> u32 { return DDERR(692); }},
        {"EvaluateMode", 2, [](const Args&) -> u32 { return DDERR(692); }},
    });
}
}  // namespace

void ddraw_tick() {
    if (dirty && now_us() - last_present >= 16000) present();
}

namespace dd {
Surf* surf_of(u32 o) {
    if (o < 0x10000 || o >= 0x80000000) return nullptr;
    u32 tag = r32(o + 12), id = com_id(o);
    if ((tag != TAG_SURF && tag != TAG_TEX) || !id || id >= surfs.size()) return nullptr;
    return surfs[id];
}
u32 surf_addref(Surf* s) { return ++s->ref; }
u32 surf_release(Surf* s) {
    if (s->ref > 0) s->ref--;
    bool child = s->mip ? s->root != s : (s->caps & 0x18) && !(s->caps & 0x20);
    if (!s->ref && !child) free_surf(s);
    return s->ref;
}
u32 surf_qi(Surf* s, u32 iid, u32 out) { return s_qi_(s, iid, out); }
u32 dd_qi(u32 iid, u32 out, int from) { return d_qi_(iid, out, from); }
u32 dd_coop() { return coop; }
u32 dd_addref() { return ++dd_ref; }
u32 dd_release() { return dd_ref > 0 ? --dd_ref : 0; }
void surf_touch(Surf* s) { touch(s); }
void surf_touch_primary(Surf* s) { if (s == primary) dirty = true; }
void surf_blit(Surf* d, Rc dr, Surf* s, Rc sr) { blit(d, dr, s, sr, Key{}, Key{}, 0); }
void surf_copy_pal(Surf* d, Surf* s) {
    if (!s->pal || s->pal == d->pal) return;
    if (!d->pal) { d->pal = s->pal; d->pal->ref++; }
    else { memcpy(d->pal->e, s->pal->e, sizeof d->pal->e); memcpy(d->pal->a, s->pal->a, 256); d->pal->gen++; }
    d->gen++;
}
Surf* surf_zbuf(Surf* s) {
    if (!s) return nullptr;
    for (auto* t : s->attached) if (t && t->zbuf && !t->dead) return t;
    return nullptr;
}
u32 com_obj(u32 vt, u32 id, u32 ver, u32 tag) { u32 o = com_new(vt, id); w32(o + 8, ver); w32(o + 12, tag); return o; }
u32 make_vtable(const char* iface, const std::vector<ComMethod>& m) {
    u32 v = galloc(4 * m.size() + 64), i = 0;
    for (auto& e : m) {
        std::string n = std::string(iface) + "::" + e.name;
        ApiFn fn = e.fn;
        if (!fn) fn = [](const Args&) -> u32 {
            static std::map<std::string, int> seen;
            if (seen[cur->in_api]++ == 0) logf("unimplemented %s", cur->in_api);
            return E_UNSUP;
        };
        w32(v + 4 * i++, api_thunk(n.c_str(), e.nargs + 1, fn));
    }
    return v;
}
}  // namespace dd

void init_ddraw() {
    for (int i = 0; i < 768; i++) gamma_ramp[i] = (i & 255) * 257;
    for (int v : {1, 2, 3, 4, 7}) vt_dd[v] = build_dd(v);
    com_register("d7b70ee0-4340-11cf-b063-0020afc2cd35", [](u32 iid, u32 out) { if (dd_ref < 1) dd_ref = 1; return dd_qi(iid, out, 1); });
    com_register("3c305196-50db-11d3-9cfe-00c04fd930c5", [](u32 iid, u32 out) { if (dd_ref < 1) dd_ref = 1; return dd_qi(iid, out, 7); });
    com_register("593817a0-7db3-11cf-a2de-00aa00b93356", [](u32, u32 out) { w32(out, mk_clip()); return 0u; });
    vt_pal = com_vtable("IDirectDrawPalette", {
        {"QueryInterface", 2, qi_self},
        {"AddRef", 0, [](const Args& a) -> u32 { return ++P(a)->ref; }},
        {"Release", 0, [](const Args& a) -> u32 { Pal* p = P(a); return p->ref > 0 ? --p->ref : 0; }},
        {"GetCaps", 1, [](const Args& a) -> u32 { w32(a[1], P(a)->caps); return 0; }},
        {"GetEntries", 4, [](const Args& a) -> u32 {
            Pal* p = P(a);
            for (u32 i = 0; i < a[3] && a[2] + i < 256; i++) { u32 e = p->e[a[2] + i]; w32(a[4] + 4 * i, (e & 0xff) << 16 | (e & 0xff00) | ((e >> 16) & 0xff) | (p->caps & 0x400 ? u32(p->a[a[2] + i]) << 24 : 0)); }
            return 0; }},
        {"Initialize", 3, ok},
        {"SetEntries", 4, [](const Args& a) -> u32 { pal_set(P(a), a[2], a[3], a[4]); return 0; }},
    });
    vt_clip = com_vtable("IDirectDrawClipper", {
        {"QueryInterface", 2, qi_self},
        {"AddRef", 0, [](const Args& a) -> u32 { return ++clips[com_id(a[0])]->ref; }},
        {"Release", 0, [](const Args& a) -> u32 { Clip* c = clips[com_id(a[0])]; return c->ref > 0 ? --c->ref : 0; }},
        {"GetClipList", 3, [](const Args& a) -> u32 {
            if (a[2]) { u32 v[] = {32, 1, 1, 16, 0, 0, (u32)g_screen_w, (u32)g_screen_h, 0, 0, (u32)g_screen_w, (u32)g_screen_h}; memcpy(gptr(a[2]), v, 48); }
            if (a[3]) w32(a[3], 48); return 0; }},
        {"GetHWnd", 1, [](const Args& a) -> u32 { w32(a[1], clips[com_id(a[0])]->hwnd); return 0; }},
        {"Initialize", 2, ok},
        {"IsClipListChanged", 1, [](const Args& a) -> u32 { w32(a[1], 0); return 0; }},
        {"SetClipList", 2, ok},
        {"SetHWnd", 2, [](const Args& a) -> u32 { clips[com_id(a[0])]->hwnd = a[2]; return 0; }},
    });
    vt_gamma = com_vtable("IDirectDrawGammaControl", {
        {"QueryInterface", 2, qi_self}, {"AddRef", 0, one}, {"Release", 0, one},
        {"GetGammaRamp", 2, [](const Args& a) -> u32 { memcpy(gptr(a[2]), gamma_ramp, 1536); return 0; }},
        {"SetGammaRamp", 2, [](const Args& a) -> u32 {
            memcpy(gamma_ramp, gptr(a[2]), 1536); gamma_on = true;
            for (int i = 0; i < 768; i++) glut[i >> 8][i & 255] = gamma_ramp[i] >> 8;
            dirty = true; return 0; }},
    });
    vt_surf = com_vtable("IDirectDrawSurface", {
        {"QueryInterface", 2, s_qi},
        {"AddRef", 0, [](const Args& a) -> u32 { return ++S(a)->ref; }},
        {"Release", 0, [](const Args& a) -> u32 { return surf_release(S(a)); }},
        {"AddAttachedSurface", 1, [](const Args& a) -> u32 {
            Surf *s = S(a), *t = Sof(a[1]); if (!t) return E_INVAL;
            if (t->zbuf) {
                if (surf_zbuf(s) == t) return DDERR(410);
                t->ref++; s->explicit_att.push_back(t);
            }
            s->attached.push_back(t); return 0; }},
        {"AddOverlayDirtyRect", 1, nullptr},
        {"Blt", 5, s_blt},
        {"BltBatch", 3, nullptr},
        {"BltFast", 5, s_bltfast},
        {"DeleteAttachedSurface", 2, [](const Args& a) -> u32 {
            Surf *s = S(a), *t = Sof(a[2]);
            auto ex = s->explicit_att;
            for (auto* x : ex) if (!a[2] || x == t) { std::erase(s->explicit_att, x); std::erase(s->attached, x); surf_release(x); }
            if (t) std::erase(s->attached, t);
            return 0; }},
        {"EnumAttachedSurfaces", 2, [](const Args& a) -> u32 {
            Surf* s = S(a); u32 d = galloc(124);
            for (auto* t : s->attached) { w32(d, s->ver >= 4 ? 124 : 108); put_desc(d, t, 0); t->ref++; if (!guest_call(a[2], {t->obj, d, a[1]})) break; }
            gfree(d); return 0; }},
        {"EnumOverlayZOrders", 3, nullptr},
        {"Flip", 2, s_flip},
        {"GetAttachedSurface", 2, s_attached},
        {"GetBltStatus", 1, ok},
        {"GetCaps", 1, [](const Args& a) -> u32 {
            Surf* s = S(a); w32(a[1], s->caps);
            if (s->ver >= 4) { w32(a[1] + 4, s->caps2); w32(a[1] + 8, 0); w32(a[1] + 12, 0); }
            return 0; }},
        {"GetClipper", 1, [](const Args& a) -> u32 { Surf* s = S(a); if (!s->clip) return DDERR(568); s->clip->ref++; w32(a[1], s->clip->obj); return 0; }},
        {"GetColorKey", 2, s_getkey},
        {"GetDC", 1, [](const Args& a) -> u32 {
            Surf* s = S(a); Pal* p = pal_of(s);
            cpu_read(s);
            s->dc = gdi_surface_dc(s->mem, s->w, s->h, s->pitch, s->bpp, s->rm, s->gm, s->bm, p ? p->e : nullptr);
            w32(a[1], s->dc); return 0; }},
        {"GetFlipStatus", 1, ok},
        {"GetOverlayPosition", 2, nullptr},
        {"GetPalette", 1, [](const Args& a) -> u32 { Surf* s = S(a); if (!s->pal) return DDERR(572); s->pal->ref++; w32(a[1], s->pal->obj); return 0; }},
        {"GetPixelFormat", 1, [](const Args& a) -> u32 { put_pf(a[1], S(a)); return 0; }},
        {"GetSurfaceDesc", 1, [](const Args& a) -> u32 { put_desc(a[1], S(a), 0); return 0; }},
        {"Initialize", 2, ok},
        {"IsLost", 0, ok},
        {"Lock", 4, s_lock},
        {"ReleaseDC", 1, [](const Args& a) -> u32 { gdi_release_dc(a[1]); S(a)->dc = 0; touch(S(a)); return 0; }},
        {"Restore", 0, ok},
        {"SetClipper", 1, [](const Args& a) -> u32 { S(a)->clip = a[1] ? clips[com_id(a[1])] : nullptr; return 0; }},
        {"SetColorKey", 2, s_setkey},
        {"SetOverlayPosition", 2, nullptr},
        {"SetPalette", 1, [](const Args& a) -> u32 { Surf* s = S(a); s->pal = a[1] ? pals[com_id(a[1])] : nullptr; if (s->pal) s->pal->ref++; touch(s); return 0; }},
        {"Unlock", 1, [](const Args& a) -> u32 {
            Surf* s = S(a); s->locked = false;
            if ((s->lockfl & 0x10) && !s->gpu) { if (s == primary) dirty = true; return 0; }
            touch(s); return 0; }},
        {"UpdateOverlay", 5, nullptr},
        {"UpdateOverlayDisplay", 1, nullptr},
        {"UpdateOverlayZOrder", 2, nullptr},
        {"GetDDInterface", 1, [](const Args& a) -> u32 { w32(a[1], get_dd(S(a)->ver)); dd_ref++; return 0; }},
        {"PageLock", 1, ok},
        {"PageUnlock", 1, ok},
        {"SetSurfaceDesc", 2, [](const Args& a) -> u32 {
            Surf* s = S(a); u32 p = a[1], fl = r32(p + 4);
            cpu_read(s); gpu_drop(s); s->gen++;
            if (fl & 0x800) { if (s->owned) gfree(s->mem); s->mem = r32(p + 36); s->owned = false; }
            if (fl & 8) s->pitch = r32(p + 16);
            if (fl & 4) s->w = r32(p + 12);
            if (fl & 2) s->h = r32(p + 8);
            return 0; }},
        {"SetPrivateData", 4, [](const Args& a) -> u32 {
            Surf* s = S(a); if (!a[1] || !a[2]) return E_INVAL;
            std::string k = guid_str(a[1]);
            auto it = s->priv.find(k); if (it != s->priv.end()) { priv_free(it->second); s->priv.erase(it); }
            Priv p; p.flags = a[4]; p.gen = s->gen;
            if (a[4] & 1) {
                if (a[3] != 4) return E_INVAL;
                u32 o = a[2]; guest_call(r32(r32(o) + 4), {o});
                p.data.resize(4); memcpy(p.data.data(), &o, 4);
            } else p.data.assign(MEM + a[2], MEM + a[2] + a[3]);
            s->priv[k] = std::move(p); return 0; }},
        {"GetPrivateData", 3, [](const Args& a) -> u32 {
            Surf* s = S(a); if (!a[1]) return E_INVAL;
            auto it = s->priv.find(guid_str(a[1]));
            if (it == s->priv.end() || ((it->second.flags & 2) && it->second.gen != s->gen)) return DDERR(255);
            if (!a[3]) return E_INVAL;
            auto& p = it->second; u32 n = p.data.size();
            if (r32(a[3]) < n) { w32(a[3], n); return DDERR(690); }
            if (!a[2]) return E_INVAL;
            w32(a[3], n); memcpy(gptr(a[2]), p.data.data(), n);
            if (p.flags & 1) { u32 o = r32(a[2]); guest_call(r32(r32(o) + 4), {o}); }
            return 0; }},
        {"FreePrivateData", 1, [](const Args& a) -> u32 {
            Surf* s = S(a); if (!a[1]) return E_INVAL;
            auto it = s->priv.find(guid_str(a[1])); if (it == s->priv.end()) return DDERR(255);
            priv_free(it->second); s->priv.erase(it); return 0; }},
        {"GetUniquenessValue", 1, [](const Args& a) -> u32 { Surf* s = S(a); w32(a[1], s->locked ? 0 : s->gen); return 0; }},
        {"ChangeUniquenessValue", 0, [](const Args& a) -> u32 { cpu_wrote(S(a)); return 0; }},
        {"SetPriority", 1, [](const Args& a) -> u32 { S(a)->prio = a[1]; return 0; }},
        {"GetPriority", 1, [](const Args& a) -> u32 { w32(a[1], S(a)->prio); return 0; }},
        {"SetLOD", 1, [](const Args& a) -> u32 { S(a)->lod = a[1]; return 0; }},
        {"GetLOD", 1, [](const Args& a) -> u32 { w32(a[1], S(a)->lod); return 0; }},
    });
}

API("ddraw.dll", DirectDrawCreate, 3) { dd_ref = 1; w32(a[1], get_dd(1)); return 0; }
API("ddraw.dll", DirectDrawCreateClipper, 3) { w32(a[1], mk_clip()); return 0; }
static u32 dd_enum(const Args& a, bool ex) {
    static u32 desc, name;
    if (!desc) { desc = gstrdup("Primary Display Driver"); name = gstrdup("display"); }
    if (ex) guest_call(a[0], {0, desc, name, a[1], 0}); else guest_call(a[0], {0, desc, name, a[1]});
    return 0;
}
API("ddraw.dll", DirectDrawEnumerateA, 2) { return dd_enum(a, false); }
API("ddraw.dll", DirectDrawEnumerateExA, 3) { return dd_enum(a, true); }
API("ddraw.dll", DirectDrawCreateEx, 4) {
    if (!a[1] || !a[2]) return E_INVAL;
    if (r32(a[2]) != 0x15e65ec0) { w32(a[1], 0); return E_INVAL; }
    dd_ref = 1; w32(a[1], get_dd(7)); return 0;
}

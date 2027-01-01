// Raster operations, brushes and blits.
#include "gdi.h"

namespace gdi {

static const u8 hatches[6][8] = {
    {0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00},
    {0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08},
    {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01},
    {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80},
    {0x08, 0x08, 0x08, 0xff, 0x08, 0x08, 0x08, 0x08},
    {0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81},
};

Pat realize_brush(DC* d, Brush* b, bool for_blt) {
    Pat p;
    if (!b || b->null()) { p.none = true; return p; }
    Surf* s = d->surf();
    u32 col = b->h == g_stock[18] ? d->dcbrushcol : b->color;
    p.ox = d->ox + d->borg.x; p.oy = d->oy + d->borg.y;
    if (b->style == 2 && b->hatch < 6) {
        p.solid = false; p.transp = !for_blt && d->bkmode == 1;
        u32 f = d->raw(col), k = d->raw(d->bg);
        p.px.resize(64); p.on.resize(64);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { bool on = hatches[b->hatch][y] & (0x80 >> x); p.on[y * 8 + x] = on; p.px[y * 8 + x] = on ? f : k; }
        return p;
    }
    if (!b->pat.empty()) {
        p.solid = false; p.w = b->pw; p.h = b->ph; p.px.resize(b->pat.size());
        if (b->pmono) {
            u32 f = d->raw(d->fg), k = d->raw(d->bg);
            for (size_t i = 0; i < p.px.size(); i++) p.px[i] = s->mono ? b->pat[i] : b->pat[i] ? k : f;
        } else if (s->devpal && !b->pidx.empty()) {
            for (size_t i = 0; i < p.px.size(); i++) p.px[i] = b->pidx[i];
        } else for (size_t i = 0; i < p.px.size(); i++) p.px[i] = s->raw(b->pat[i]);
        return p;
    }
    p.c = d->raw(col);
    return p;
}

u32 Xlate::operator()(u32 v) const {
    if (ident) return v;
    if (table) return t[v & 255];
    if (tomono) return (v & s->allbits()) == key || s->rgb(v) == s->rgb(key) ? 1 : 0;
    return d->raw(s->rgb(v));
}
void xlate_init(Xlate& x, const Surf* s, const Surf* d) {
    x.s = s; x.d = d; x.ident = x.table = x.tomono = false;
    if (s->same_fmt(*d)) { x.ident = true; return; }
    if (s->indexed()) {
        x.table = true;
        int n = 1 << s->bpp; const u32* sc = s->colors(); const u32* dc = d->colors();
        bool same = s->bpp == d->bpp && !memcmp(sc, dc, 4 * n);
        for (int i = 0; i < n; i++) {
            u32 c = sc[i] & 0xffffff;
            if (same) x.t[i] = i;
            else if (d->indexed() && !d->mono && i < d->ncolors() && (dc[i] & 0xffffff) == c) x.t[i] = i;
            else x.t[i] = d->raw(c);
        }
    }
}
void src_xlate(Xlate& x, DC* d, DC* sd) {
    Surf* s = sd->surf(); Surf* t = d->surf();
    if (s->mono && !t->mono) {
        x.s = s; x.d = t; x.ident = x.tomono = false; x.table = true;
        x.t[0] = d->raw(d->fg); x.t[1] = d->raw(d->bg);
    } else if (t->mono && !s->mono) {
        x.s = s; x.d = t; x.ident = false; x.key = sd->raw(sd->bg);
        if (s->indexed()) {
            x.table = true; x.tomono = false; u32 kc = s->rgb(x.key);
            for (int i = 0; i < (1 << s->bpp); i++) x.t[i] = (u32)i == x.key || s->rgb(i) == kc;
        } else { x.table = false; x.tomono = true; }
    } else xlate_init(x, s, t);
}

static inline u32 rop_fast(u32 r, u32 p, u32 s, u32 d) {
    switch (r) {
    case 0xcc: return s;
    case 0xee: return s | d;
    case 0x88: return s & d;
    case 0x66: return s ^ d;
    case 0x44: return s & ~d;
    case 0x33: return ~s;
    case 0xc0: return p & s;
    case 0xf0: return p;
    case 0x5a: return p ^ d;
    case 0x55: return ~d;
    case 0x00: return 0;
    case 0xff: return ~0u;
    case 0xaa: return d;
    case 0x22: return d & ~s;
    case 0xb8: return (p & ~s) | (d & s);
    case 0xe2: return (d & ~s) | (p & s);
    }
    return rop3(r, p, s, d);
}
static inline u32 blend(u32 s, u32 d, int a) {
    u32 rb = (((s & 0xff00ff) * a + (d & 0xff00ff) * (256 - a)) >> 8) & 0xff00ff;
    u32 g = (((s & 0xff00) * a + (d & 0xff00) * (256 - a)) >> 8) & 0xff00;
    return rb | g;
}

// Map destination index i (0..n-1) to a source coordinate.
static int map1(int i, int n, int s0, int sn, bool flip) {
    int m = abs(sn);
    int k = m == n ? i : (int)((s64)i * m / n);
    if (flip) k = m - 1 - k;
    return (sn < 0 ? s0 + sn : s0) + k;
}

bool blit(Blt& b) {
    DC* d = b.d; Surf* t = d->surf();
    for (int* v : {&b.x, &b.y, &b.w, &b.h, &b.sx, &b.sy, &b.sw, &b.sh}) *v = clampc(*v);
    int w = abs(b.w), h = abs(b.h);
    if (!w || !h) return true;
    u32 rop = b.rop & 255, ropb = b.rop_bg & 255;
    bool uses = rop_src(rop) || (b.mask && rop_src(ropb)) || b.keyed || b.alpha >= 0;
    bool usep = rop_pat(rop) || (b.mask && rop_pat(ropb));
    bool used = rop_dst(rop) || (b.mask && rop_dst(ropb));
    if (uses && (!b.s || !b.sw || !b.sh)) return false;
    int x0 = (b.w < 0 ? b.x + b.w : b.x) + d->ox, y0 = (b.h < 0 ? b.y + b.h : b.y) + d->oy;
    Rc area{x0, y0, x0 + w, y0 + h};
    const Rgn& clip = d->clipr();
    Rc lim = isect(area, clip.box);
    if (lim.empty()) return true;
    Pat pat;
    if (usep) { pat = realize_brush(d, b.brush ? b.brush : d->brush, true); if (pat.none && !uses) return true; }
    u32 all = t->allbits();

    if (!uses && !b.mask) {
        if (rop == 0xaa) return true;
        bool solid = !usep || pat.solid;
        for (const Rc& c0 : clip.v) {
            Rc c = isect(c0, area); if (c.empty()) continue;
            for (int y = c.t; y < c.b; y++) {
                u8* r = t->row(y);
                if (solid && !used) { t->fill(r, c.l, c.r, rop_fast(rop, pat.c, 0, 0) & all); continue; }
                for (int x = c.l; x < c.r; x++) t->put(r, x, rop_fast(rop, usep ? pat.at(x, y) : 0, 0, t->get(r, x)) & all);
            }
        }
        d->touched(&lim); return true;
    }

    const Surf* s = b.s; Surf tmp; std::vector<u8> copy;
    Xlate xl; Xlate* X = b.xl;
    if (uses) {
        if (!X) { xlate_init(xl, s, t); X = &xl; }
        if (s->top == t->top) {
            int st = abs(s->pitch); copy.resize((size_t)st * s->h);
            for (int y = 0; y < s->h; y++) memcpy(&copy[(size_t)y * st], s->row(y), st);
            tmp = *s; tmp.top = copy.data(); tmp.pitch = st; s = &tmp;
        }
    }
    bool fx = (b.w < 0) != (b.sw < 0), fy = (b.h < 0) != (b.sh < 0);
    bool simple = uses && rop == 0xcc && !b.mask && !b.keyed && b.alpha < 0;
    if (simple && X->ident && !fx && !fy && b.sw == w && b.sh == h && t->bpp >= 8) {
        int ox = b.sx - x0, oy = b.sy - y0, B = t->bpp / 8;
        Rc ok = isect(area, {-ox, -oy, s->w - ox, s->h - oy});
        for (const Rc& c0 : clip.v) {
            Rc c = isect(c0, ok); if (c.empty()) continue;
            for (int y = c.t; y < c.b; y++) memcpy(t->row(y) + c.l * B, s->row(y + oy) + (c.l + ox) * B, c.w() * B);
        }
        d->touched(&lim); return true;
    }
    std::vector<int> xm;
    bool inb = true;
    if (uses) { xm.resize(lim.w()); for (int x = lim.l; x < lim.r; x++) { int v = xm[x - lim.l] = map1(x - x0, w, b.sx, b.sw, fx); if (v < 0 || v >= s->w) inb = false; } }
    // BLACKONWHITE / WHITEONBLACK shrink of monochrome sources.
    bool shrink = uses && s->mono && t->mono && (d->stretch == 1 || d->stretch == 2) && (abs(b.sw) > w || abs(b.sh) > h) && !fx && !fy && b.sw > 0 && b.sh > 0;
    for (const Rc& c0 : clip.v) {
        Rc c = isect(c0, lim); if (c.empty()) continue;
        for (int y = c.t; y < c.b; y++) {
            u8* r = t->row(y); const u8* sr = nullptr; int sy = 0;
            if (uses) { sy = map1(y - y0, h, b.sy, b.sh, fy); if (sy < 0 || sy >= s->h) continue; sr = s->row(sy); }
            if (simple && !shrink) {
                if (X->table && s->bpp == 8 && inb) {
                    const u32* T = X->t;
                    if (t->bpp == 8) for (int x = c.l; x < c.r; x++) r[x] = T[sr[xm[x - lim.l]]];
                    else if (t->bpp == 16) for (int x = c.l; x < c.r; x++) { u16 v = T[sr[xm[x - lim.l]]]; memcpy(r + 2 * x, &v, 2); }
                    else if (t->bpp == 32) for (int x = c.l; x < c.r; x++) memcpy(r + 4 * x, &T[sr[xm[x - lim.l]]], 4);
                    else for (int x = c.l; x < c.r; x++) t->put(r, x, T[sr[xm[x - lim.l]]]);
                    continue;
                }
                if (X->ident && t->bpp == 16) { for (int x = c.l; x < c.r; x++) { int sx = xm[x - lim.l]; if (sx >= 0 && sx < s->w) memcpy(r + 2 * x, sr + 2 * sx, 2); } continue; }
                if (X->ident && t->bpp == 32) { for (int x = c.l; x < c.r; x++) { int sx = xm[x - lim.l]; if (sx >= 0 && sx < s->w) memcpy(r + 4 * x, sr + 4 * sx, 4); } continue; }
                for (int x = c.l; x < c.r; x++) { int sx = xm[x - lim.l]; if (sx >= 0 && sx < s->w) t->put(r, x, (*X)(s->get(sr, sx))); }
                continue;
            }
            for (int x = c.l; x < c.r; x++) {
                u32 sv = 0, op = rop;
                if (b.mask) {
                    int mx = b.mx + x - x0, my = b.my + y - y0;
                    bool on = mx >= 0 && my >= 0 && mx < b.mask->w && my < b.mask->h && b.mask->get(mx, my);
                    if (!on) op = ropb;
                    if (op == 0xaa) continue;
                }
                if (uses) {
                    int sx = xm[x - lim.l];
                    if (sx < 0 || sx >= s->w) { if (rop_src(op) || b.keyed || b.alpha >= 0) continue; }
                    else {
                        u32 v = s->get(sr, sx);
                        if (shrink) {
                            int ex = std::min(s->w, std::max(sx + 1, map1(x - x0 + 1, w, b.sx, b.sw, false)));
                            int ey = std::min(s->h, std::max(sy + 1, map1(y - y0 + 1, h, b.sy, b.sh, false)));
                            for (int j = sy; j < ey; j++) for (int i = sx; i < ex; i++) { u32 q = s->get(i, j); v = d->stretch == 1 ? v & q : v | q; }
                        }
                        if (b.keyed) { if ((v & s->allbits()) == b.key) continue; t->put(r, x, (*X)(v)); continue; }
                        if (b.alpha >= 0) {
                            u32 sc = s->rgb(v), dc = t->rgb(t->get(r, x));
                            if (b.palpha) {
                                int sa = v >> 24, k = b.alpha;
                                if (!v) continue;
                                if (sa == 255 && k == 255) { t->put(r, x, (*X)(v)); continue; }
                                int ia = 255 - sa * k / 255; u32 o = 0;
                                for (int sh = 0; sh < 24; sh += 8) o |= std::min(255, (int)(((sc >> sh) & 255) * k / 255 + ((dc >> sh) & 255) * ia / 255)) << sh;
                                t->put(r, x, t->raw(o));
                            } else t->put(r, x, t->raw(blend(sc, dc, b.alpha + (b.alpha >> 7))));
                            continue;
                        }
                        sv = (*X)(v);
                    }
                }
                t->put(r, x, rop_fast(op, usep ? pat.at(x, y) : 0, sv, used ? t->get(r, x) : 0) & all);
            }
        }
    }
    d->touched(&lim); return true;
}

}  // namespace gdi

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail

static void dst_rect(Blt& b, int x, int y, int w, int h) {
    DC* d = b.d; b.x = d->dx(x); b.y = d->dy(y);
    b.w = d->dx(clampc((s64)x + w)) - b.x; b.h = d->dy(clampc((s64)y + h)) - b.y;
}
static void src_rect(Blt& b, DC* s, int x, int y, int w, int h) {
    b.s = s->surf(); b.sx = s->dx(x); b.sy = s->dy(y);
    b.sw = s->dx(clampc((s64)x + w)) - b.sx; b.sh = s->dy(clampc((s64)y + h)) - b.sy;
    b.sx += s->ox; b.sy += s->oy;
}
static u32 do_blt(DC* d, int x, int y, int w, int h, u32 hs, int sx, int sy, int sw, int sh, u32 rop, bool stretch) {
    Blt b; b.d = d; b.rop = (rop >> 16) & 255;
    dst_rect(b, x, y, w, h);
    Xlate xl;
    if (rop_src(b.rop)) {
        DC* s = dc_get(hs); if (!s) return 0;
        src_rect(b, s, sx, sy, sw, sh);
        if (!stretch) { b.sw = b.sw < 0 ? -abs(b.w) : abs(b.w); b.sh = b.sh < 0 ? -abs(b.h) : abs(b.h); }
        src_xlate(xl, d, s); b.xl = &xl;
    }
    return blit(b);
}
GAPI(BitBlt, 9) { DCARG(d, 0, 0); return do_blt(d, a.i(1), a.i(2), a.i(3), a.i(4), a[5], a.i(6), a.i(7), a.i(3), a.i(4), a[8], false); }
GAPI(StretchBlt, 11) { DCARG(d, 0, 0); return do_blt(d, a.i(1), a.i(2), a.i(3), a.i(4), a[5], a.i(6), a.i(7), a.i(8), a.i(9), a[10], true); }
GAPI(PatBlt, 6) {
    DCARG(d, 0, 0); Blt b; b.d = d; b.rop = (a[5] >> 16) & 255;
    if (rop_src(b.rop)) return 0;
    dst_rect(b, a.i(1), a.i(2), a.i(3), a.i(4)); return blit(b);
}
GAPI(MaskBlt, 12) {
    DCARG(d, 0, 0);
    if (!a[8]) return do_blt(d, a.i(1), a.i(2), a.i(3), a.i(4), a[5], a.i(6), a.i(7), a.i(3), a.i(4), a[11], false);
    Bitmap* m = as<Bitmap>(a[8]); if (!m) return 0;
    Blt b; b.d = d; b.rop = (a[11] >> 16) & 255; b.rop_bg = a[11] >> 24; b.mask = m; b.mx = a.i(9); b.my = a.i(10);
    dst_rect(b, a.i(1), a.i(2), a.i(3), a.i(4));
    Xlate xl;
    if (rop_src(b.rop) || rop_src(b.rop_bg)) {
        DCARG(s, 5, 0); src_rect(b, s, a.i(6), a.i(7), a.i(3), a.i(4)); b.sw = abs(b.w); b.sh = abs(b.h);
        src_xlate(xl, d, s); b.xl = &xl;
    }
    return blit(b);
}
static u32 tblt(const Args& a) {
    DCARG(d, 0, 0); DCARG(s, 5, 0);
    Blt b; b.d = d; dst_rect(b, a.i(1), a.i(2), a.i(3), a.i(4)); src_rect(b, s, a.i(6), a.i(7), a.i(8), a.i(9));
    Xlate xl; src_xlate(xl, d, s); b.xl = &xl;
    b.keyed = true; b.key = s->raw(a[10]);
    return blit(b);
}
static u32 ablt(const Args& a) {
    DCARG(d, 0, 0); DCARG(s, 5, 0);
    Blt b; b.d = d; dst_rect(b, a.i(1), a.i(2), a.i(3), a.i(4)); src_rect(b, s, a.i(6), a.i(7), a.i(8), a.i(9));
    Xlate xl; src_xlate(xl, d, s); b.xl = &xl;
    b.alpha = (a[10] >> 16) & 255; b.palpha = (a[10] >> 24) & 1 && b.s->bpp == 32;
    return blit(b);
}
GAPI(GdiTransparentBlt, 11) { return tblt(a); }
GAPI(GdiAlphaBlend, 11) { return ablt(a); }
API("msimg32.dll", TransparentBlt, 11) { return tblt(a); }
API("msimg32.dll", AlphaBlend, 11) { return ablt(a); }

// ---------- brushes and pens ----------
GAPI(CreateSolidBrush, 1) { init(); return brush_solid(a[0]); }
static u32 hatch_brush(u32 h, u32 c) {
    init(); if (h > 5) return 0;
    auto* b = new Brush; b->style = 2; b->color = c; b->hatch = h; return obj_add(b);
}
GAPI(CreateHatchBrush, 2) { return hatch_brush(a[0], a[1]); }
static void brush_from(Brush* b, const Surf& s) {
    b->pw = std::min(s.w, 256); b->ph = std::min(s.h, 256); b->pmono = s.mono;
    b->pat.resize(b->pw * b->ph);
    if (s.devpal) b->pidx.resize(b->pat.size());
    for (int y = 0; y < b->ph; y++) for (int x = 0; x < b->pw; x++) {
        u32 v = s.get(x, y); int i = y * b->pw + x;
        b->pat[i] = s.mono ? v : s.rgb(v);
        if (s.devpal) b->pidx[i] = v;
    }
    if (!b->pat.empty()) b->color = swap_rb(b->pat[0]);
}
static u32 pat_brush(u32 h) {
    init(); Bitmap* m = as<Bitmap>(h); if (!m) return 0;
    auto* b = new Brush; b->style = 3; b->hatch = h; brush_from(b, *m); return obj_add(b);
}
GAPI(CreatePatternBrush, 1) { return pat_brush(a[0]); }
static u32 dib_pat_brush(u32 hdr, u32 handle, int usage, u32 style) {
    init(); auto* b = new Brush; b->style = style; b->hatch = handle;
    if (!dib_brush(b, hdr, usage)) { delete b; return 0; }
    b->color = usage; return obj_add(b);
}
void gdi::brush_fill_from(Brush* b, const Surf& s) { brush_from(b, s); }
GAPI(CreateDIBPatternBrush, 2) { return dib_pat_brush(a[0], a[0], a[1], 5); }
GAPI(CreateDIBPatternBrushPt, 2) { return dib_pat_brush(a[0], a[0], a[1], 6); }
GAPI(CreateBrushIndirect, 1) {
    init(); u32 p = a[0]; if (!gok(p)) return 0;
    u32 st = r32(p), c = r32(p + 4), h = r32(p + 8);
    switch (st) {
    case 0: return brush_solid(c);
    case 1: { auto* b = new Brush; b->style = 1; b->color = c; return obj_add(b); }
    case 2: return hatch_brush(h, c);
    case 3: return pat_brush(h);
    case 5: case 6: return dib_pat_brush(h, h, c & 0xffff, st);
    }
    return 0;
}
static u32 mkpen(u32 st, int w, u32 c) {
    init(); auto* p = new Pen; p->style = st > 6 ? 0 : st; p->width = w; p->color = c; return obj_add(p);
}
GAPI(CreatePen, 3) { return mkpen(a[0], a.i(1), a[2]); }
GAPI(CreatePenIndirect, 1) { u32 p = a[0]; return gok(p) ? mkpen(r32(p), r32(p + 4), r32(p + 12)) : 0; }
GAPI(ExtCreatePen, 5) {
    init(); u32 lb = a[2]; if (!gok(lb)) return 0;
    auto* p = new Pen; p->type = T_EXTPEN; p->style = a[0]; p->width = a.i(1);
    p->bstyle = r32(lb); p->color = r32(lb + 4); p->hatch = r32(lb + 8);
    if (p->bstyle == 1) p->style = (p->style & ~15u) | 5;
    if (a[4]) for (u32 i = 0; i < std::min<u32>(a[3], 16); i++) p->dashes.push_back(r32(a[4] + 4 * i));
    return obj_add(p);
}

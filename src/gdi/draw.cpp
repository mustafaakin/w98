// Pens, shapes, paths and region painting.
#include "gdi.h"

namespace gdi {

static inline u32 rop2(int r, u32 p, u32 d) {
    switch (r) {
    case 1: return 0; case 2: return ~(p | d); case 3: return d & ~p; case 4: return ~p;
    case 5: return p & ~d; case 6: return ~d; case 7: return p ^ d; case 8: return ~(p & d);
    case 9: return p & d; case 10: return ~(p ^ d); case 11: return d; case 12: return d | ~p;
    case 14: return p | ~d; case 15: return p | d; case 16: return ~0u;
    default: return p;
    }
}

template <class F> static void each_span(DC* d, Rc dev, F f) {
    Rc a = offs(dev, d->ox, d->oy);
    const Rgn& c = d->clipr();
    if (isect(a, c.box).empty()) return;
    for (const Rc& q : c.v) {
        if (q.b <= a.t) continue;
        if (q.t >= a.b) break;
        Rc r = isect(q, a);
        if (!r.empty()) for (int y = r.t; y < r.b; y++) f(y, r.l, r.r);
    }
    Rc lim = isect(a, c.box);
    d->touched(&lim);
}
void fill_raw(DC* d, Rc dev, u32 v) {
    Surf* s = d->surf();
    each_span(d, dev, [&](int y, int l, int r) { s->fill(s->row(y), l, r, v); });
}
void fill_color(DC* d, Rc dev, u32 c) { fill_raw(d, dev, d->raw(c)); }
static void fill_pat(DC* d, Rc dev, const Pat& p, int r2) {
    if (p.none || r2 == 11) return;
    if (p.solid && r2 == 13) { fill_raw(d, dev, p.c); return; }
    Surf* s = d->surf(); u32 all = s->allbits();
    each_span(d, dev, [&](int y, int l, int r) {
        u8* row = s->row(y);
        for (int x = l; x < r; x++) {
            if (p.transp && !p.on[p.idx(x, y)]) continue;
            s->put(row, x, rop2(r2, p.at(x, y), s->get(row, x)) & all);
        }
    });
}
void fill_rgn(DC* d, const Rgn& g, const Pat& p, int r2) {
    Rc lim = offs(d->clipr().box, -d->ox, -d->oy);
    for (const Rc& r : g.v) { Rc c = isect(r, lim); if (!c.empty()) fill_pat(d, c, p, r2); }
}

struct PenCtx {
    DC* d; Surf* s; const Rgn* clip; u32 c, bg, all; int r2, w, style; bool opaque; int phase = 0;
    std::vector<int> dash; int total = 0;
    explicit PenCtx(DC* dc) : d(dc) {
        s = d->surf(); clip = &d->clipr(); all = s->allbits(); r2 = d->rop2;
        Pen* p = d->pen;
        c = d->raw(p->h == g_stock[19] ? d->dcpencol : p->color); bg = d->raw(d->bg);
        opaque = d->bkmode == 2; style = p->style & 15;
        w = p->width;
        if (p->type == T_EXTPEN && !(p->style & 0x10000)) w = 1;
        else if (w > 0) w = std::max(1, (int)lround(w * fabs(d->sx())));
        w = std::clamp(w, 1, 512);
        switch (style) {
        case 1: dash = {18, 6}; break;
        case 2: dash = {3, 3}; break;
        case 3: dash = {9, 6, 3, 6}; break;
        case 4: dash = {9, 3, 3, 3, 3, 3}; break;
        case 7: for (u32 v : p->dashes) dash.push_back(std::clamp<int>(v, 1, 1000)); break;
        case 8: dash = {1, 1}; break;
        }
        if (w > 1 && style != 7) dash.clear();
        for (int v : dash) total += v;
    }
    void px(int x, int y, u32 v) {
        x += d->ox; y += d->oy;
        if (!clip->has(x, y)) return;
        u8* r = s->row(y);
        s->put(r, x, r2 == 13 ? v : rop2(r2, v, s->get(r, x)) & all);
    }
    void step(int x, int y) {
        if (!total) { px(x, y, c); return; }
        int k = phase++ % total; size_t i = 0;
        while (k >= dash[i]) k -= dash[i++];
        if (!(i & 1)) px(x, y, c); else if (opaque) px(x, y, bg);
    }
    void line(Pt a, Pt b, bool last) {
        int dx = abs(b.x - a.x), dy = -abs(b.y - a.y), sx = a.x < b.x ? 1 : -1, sy = a.y < b.y ? 1 : -1, e = dx + dy;
        if (dx > 100000 || dy < -100000) return;
        int x = a.x, y = a.y;
        while (x != b.x || y != b.y) {
            step(x, y);
            int e2 = 2 * e;
            if (e2 >= dy) { e += dy; x += sx; }
            if (e2 <= dx) { e += dx; y += sy; }
        }
        if (last) step(x, y);
    }
};

// Thick strokes are accumulated into a mask so XOR pens hit each pixel once.
struct Mask {
    Rc r; std::vector<u8> m;
    Mask(Rc box, Rc lim) { r = isect(box, lim); if (!r.empty()) m.assign((size_t)r.w() * r.h(), 0); }
    void span(int y, int l, int rr) {
        if (m.empty() || y < r.t || y >= r.b) return;
        l = std::max(l, r.l); rr = std::min(rr, r.r);
        if (rr > l) memset(&m[(size_t)(y - r.t) * r.w() + (l - r.l)], 1, rr - l);
    }
    void disc(Pt c, int w) {
        int o = (w - 1) / 2;
        for (int j = 0; j < w; j++) {
            double dy = (j + 0.5 - w / 2.0) / (w / 2.0), q = std::sqrt(std::max(0.0, 1 - dy * dy)) * w / 2.0;
            int i = w <= 3 ? 0 : (int)lround(w / 2.0 - q);
            span(c.y - o + j, c.x - o + i, c.x - o + w - i);
        }
    }
    void seg(Pt a, Pt b, int w) {
        int n = std::max(abs(b.x - a.x), abs(b.y - a.y));
        if (n > 100000) return;
        if (a.y == b.y || a.x == b.x) {
            int o = (w - 1) / 2;
            for (int y = std::min(a.y, b.y) - o; y < std::max(a.y, b.y) - o + w; y++) span(y, std::min(a.x, b.x) - o, std::max(a.x, b.x) - o + w);
            return;
        }
        int stp = std::max(1, w / 8);
        for (int i = 0; i <= n; i += stp) disc({a.x + (int)((s64)(b.x - a.x) * i / n), a.y + (int)((s64)(b.y - a.y) * i / n)}, w);
        disc(b, w);
    }
    void paint(PenCtx& p) {
        if (m.empty()) return;
        Pat pt; pt.c = p.c;
        for (int y = r.t; y < r.b; y++) {
            const u8* row = &m[(size_t)(y - r.t) * r.w()];
            for (int x = 0; x < r.w();) {
                if (!row[x]) { x++; continue; }
                int e = x; while (e < r.w() && row[e]) e++;
                fill_pat(p.d, {r.l + x, y, r.l + e, y + 1}, pt, p.r2); x = e;
            }
        }
    }
};
static void stroke(DC* d, const std::vector<std::vector<Pt>>& figs, bool close) {
    if (d->pen->null()) return;
    PenCtx p(d);
    if (p.w == 1) {
        for (auto& f : figs) {
            for (size_t i = 0; i + 1 < f.size(); i++) p.line(f[i], f[i + 1], false);
            if (close && f.size() > 1) p.line(f.back(), f[0], false);
        }
        d->touched(); return;
    }
    Rc bb{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    for (auto& f : figs) for (auto& q : f) { bb.l = std::min(bb.l, q.x); bb.t = std::min(bb.t, q.y); bb.r = std::max(bb.r, q.x); bb.b = std::max(bb.b, q.y); }
    if (bb.l > bb.r) return;
    Mask m({bb.l - p.w, bb.t - p.w, bb.r + p.w + 1, bb.b + p.w + 1}, offs(p.clip->box, -d->ox, -d->oy));
    if (m.m.empty()) return;
    for (auto& f : figs) {
        for (size_t i = 0; i + 1 < f.size(); i++) m.seg(f[i], f[i + 1], p.w);
        if (close && f.size() > 1) m.seg(f.back(), f[0], p.w);
    }
    m.paint(p);
}
void draw_line(DC* d, Pt a, Pt b, bool last) {
    if (d->pen->null()) return;
    PenCtx p(d);
    if (p.w > 1) { stroke(d, {{a, b}}, false); return; }
    p.line(a, b, last); d->touched();
}
void draw_poly(DC* d, std::vector<std::vector<Pt>> figs, bool fill, bool close, bool winding) {
    if (fill && !d->brush->null()) fill_rgn(d, rgn_poly(figs, winding), realize_brush(d, d->brush), d->rop2);
    stroke(d, figs, close);
}

}  // namespace gdi

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail

void gdi_fill(u32 dc, int l, int t, int r, int b, u32 color) {
    if (DC* d = dc_get(dc)) fill_color(d, d->devrc({l, t, r, b}), color);
}
u32 gdi_brush_color(u32 h) {
    init(); Brush* b = brush_get(h); if (!b) return 0;
    if (!b->pat.empty()) return b->pmono ? 0x808080 : swap_rb(b->pat[b->pat.size() / 2]);
    return b->color;
}

static int pen_w(DC* d) {
    if (d->pen->null()) return 0;
    PenCtx p(d); return p.w;
}
static Rgn inset(const Rgn& g, int wx, int wy) {
    Rgn r = g;
    if (wx > 0) { r = combine(r, g.moved(wx, 0), R_AND); r = combine(r, g.moved(-wx, 0), R_AND); }
    if (wy > 0) { r = combine(r, g.moved(0, wy), R_AND); r = combine(r, g.moved(0, -wy), R_AND); }
    return r;
}
static void shape(DC* d, Rgn g) {
    int w = pen_w(d);
    Rgn in = w ? inset(g, w, w) : g;
    if (!d->brush->null()) fill_rgn(d, in, realize_brush(d, d->brush), d->rop2);
    if (w) { PenCtx p(d); Pat pt; pt.c = p.c; fill_rgn(d, combine(g, in, R_DIFF), pt, d->rop2); }
}
static Rc shape_rc(DC* d, Rc r) {
    r = d->devrc(r);
    int w = pen_w(d);
    if (!w) { r.r--; r.b--; }
    else if (w > 1 && (d->pen->style & 15) != 6) { int o = (w - 1) / 2, e = w - 1 - o; r = {r.l - o, r.t - o, r.r + e, r.b + e}; }
    return r;
}

// ---- path recording ----
static void path_add(DC* d, std::vector<Pt> f, bool closed) { d->path.figs.push_back(std::move(f)); d->path.closed.push_back(closed); }
static void path_to(DC* d, const std::vector<Pt>& f) {
    Pt c = d->dev(d->pos.x, d->pos.y);
    if (d->path.figs.empty() || d->path.closed.back() || d->path.figs.back().back() != c) path_add(d, {c}, false);
    auto& v = d->path.figs.back(); v.insert(v.end(), f.begin(), f.end());
}
static std::vector<Pt> ell_pts(Rc r, double a0 = 0, double sweep = 2 * M_PI) {
    double rx = (r.w() - 1) / 2.0, ry = (r.h() - 1) / 2.0, cx = r.l + rx, cy = r.t + ry;
    int n = std::clamp((int)((rx + ry) * fabs(sweep) / 2), 8, 720);
    std::vector<Pt> v;
    for (int i = 0; i <= n; i++) { double t = a0 + sweep * i / n; Pt p{(int)lround(cx + rx * cos(t)), (int)lround(cy - ry * sin(t))}; if (v.empty() || v.back() != p) v.push_back(p); }
    return v;
}

GAPI(LineTo, 3) {
    DCARG(d, 0, 0); Pt e = d->dev(a.i(1), a.i(2));
    if (d->inpath) path_to(d, {e}); else draw_line(d, d->dev(d->pos.x, d->pos.y), e);
    d->pos = {a.i(1), a.i(2)}; return 1;
}
GAPI(Rectangle, 5) {
    DCARG(d, 0, 0); Rc r{a.i(1), a.i(2), a.i(3), a.i(4)};
    if (d->inpath) { r = d->devrc(r); path_add(d, {{r.r - 1, r.t}, {r.l, r.t}, {r.l, r.b - 1}, {r.r - 1, r.b - 1}}, true); return 1; }
    shape(d, Rgn(shape_rc(d, r))); return 1;
}
GAPI(Ellipse, 5) {
    DCARG(d, 0, 0); Rc r{a.i(1), a.i(2), a.i(3), a.i(4)};
    if (d->inpath) { path_add(d, ell_pts(d->devrc(r)), true); return 1; }
    shape(d, rgn_ellipse(shape_rc(d, r))); return 1;
}
GAPI(RoundRect, 7) {
    DCARG(d, 0, 0); Rc r{a.i(1), a.i(2), a.i(3), a.i(4)};
    if (d->inpath) { r = d->devrc(r); path_add(d, {{r.r - 1, r.t}, {r.l, r.t}, {r.l, r.b - 1}, {r.r - 1, r.b - 1}}, true); return 1; }
    shape(d, rgn_roundrect(shape_rc(d, r), (int)lround(a.i(5) * fabs(d->sx())), (int)lround(a.i(6) * fabs(d->sy())))); return 1;
}
enum { ARC, ARCTO, PIE, CHORD };
static u32 arc(const Args& a, int kind) {
    DCARG(d, 0, 0);
    Rc r = d->devrc({a.i(1), a.i(2), a.i(3), a.i(4)});
    if (r.empty()) return 1;
    Pt s = d->dev(a.i(5), a.i(6)), e = d->dev(a.i(7), a.i(8));
    double cx = (r.l + r.r) / 2.0, cy = (r.t + r.b) / 2.0, rx = r.w() / 2.0, ry = r.h() / 2.0;
    double a0 = atan2((cy - s.y) / ry, (s.x - cx) / rx), a1 = atan2((cy - e.y) / ry, (e.x - cx) / rx);
    double sw = a1 - a0;
    if (d->arcdir == 2) { while (sw >= 0) sw -= 2 * M_PI; } else { while (sw <= 0) sw += 2 * M_PI; }
    if (s == e) sw = d->arcdir == 2 ? -2 * M_PI : 2 * M_PI;
    auto v = ell_pts(r, a0, sw);
    if (kind == PIE) v.push_back({(int)cx, (int)cy});
    if (kind == ARCTO) {
        if (d->inpath) path_to(d, v); else { v.insert(v.begin(), d->dev(d->pos.x, d->pos.y)); stroke(d, {v}, false); }
        d->pos = {d->lx(v.back().x), d->ly(v.back().y)}; return 1;
    }
    if (d->inpath) { path_add(d, v, kind != ARC); return 1; }
    draw_poly(d, {v}, kind != ARC, kind != ARC, false); return 1;
}
GAPI(Arc, 9) { return arc(a, ARC); }
GAPI(ArcTo, 9) { return arc(a, ARCTO); }
GAPI(Pie, 9) { return arc(a, PIE); }
GAPI(Chord, 9) { return arc(a, CHORD); }
GAPI(AngleArc, 6) {
    DCARG(d, 0, 0); int x = a.i(1), y = a.i(2), r = a.i(3);
    double a0 = a.f(4) * M_PI / 180, sw = a.f(5) * M_PI / 180;
    Rc rc = d->devrc({x - r, y - r, x + r + 1, y + r + 1});
    auto v = ell_pts(rc, a0, sw);
    if (d->inpath) path_to(d, v); else { v.insert(v.begin(), d->dev(d->pos.x, d->pos.y)); stroke(d, {v}, false); }
    d->pos = {d->lx(v.back().x), d->ly(v.back().y)}; return 1;
}

static bool getpts(DC* d, u32 p, int n, std::vector<Pt>& v, std::vector<Pt>* lg = nullptr) {
    if (!gok(p) || n < 0 || n > 1000000) return false;
    for (int i = 0; i < n; i++) { Pt q = getpt(p + 8 * i); if (lg) lg->push_back(q); v.push_back(d->dev(q.x, q.y)); }
    return true;
}
static void bez(std::vector<Pt>& o, Pt a, Pt b, Pt c, Pt e) {
    int len = abs(b.x - a.x) + abs(b.y - a.y) + abs(c.x - b.x) + abs(c.y - b.y) + abs(e.x - c.x) + abs(e.y - c.y);
    int n = std::clamp(len / 4, 4, 100);
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        o.push_back({(int)lround(k0 * a.x + k1 * b.x + k2 * c.x + k3 * e.x), (int)lround(k0 * a.y + k1 * b.y + k2 * c.y + k3 * e.y)});
    }
}
static void to(DC* d, const std::vector<Pt>& v, Pt end) {
    if (d->inpath) path_to(d, v);
    else { std::vector<Pt> f{d->dev(d->pos.x, d->pos.y)}; f.insert(f.end(), v.begin(), v.end()); stroke(d, {f}, false); }
    d->pos = end;
}
static void polys(DC* d, std::vector<std::vector<Pt>> f, bool closed) {
    if (d->inpath) { for (auto& v : f) if (!v.empty()) path_add(d, v, closed); return; }
    draw_poly(d, std::move(f), closed, closed, d->fillmode == 2);
}
GAPI(Polyline, 3) { DCARG(d, 0, 0); std::vector<Pt> v; if (a.i(2) < 2 || !getpts(d, a[1], a.i(2), v)) return 0; polys(d, {v}, false); return 1; }
GAPI(Polygon, 3) { DCARG(d, 0, 0); std::vector<Pt> v; if (a.i(2) < 2 || !getpts(d, a[1], a.i(2), v)) return 0; polys(d, {v}, true); return 1; }
GAPI(PolylineTo, 3) {
    DCARG(d, 0, 0); std::vector<Pt> v, l; if (a.i(2) < 1 || !getpts(d, a[1], a.i(2), v, &l)) return 0;
    to(d, v, l.back()); return 1;
}
GAPI(PolyBezier, 3) {
    DCARG(d, 0, 0); std::vector<Pt> v; int n = a.i(2);
    if (n < 4 || (n - 1) % 3 || !getpts(d, a[1], n, v)) return 0;
    std::vector<Pt> o{v[0]}; for (int i = 1; i + 2 < n; i += 3) bez(o, v[i - 1], v[i], v[i + 1], v[i + 2]);
    polys(d, {o}, false); return 1;
}
GAPI(PolyBezierTo, 3) {
    DCARG(d, 0, 0); std::vector<Pt> v, l; int n = a.i(2);
    if (n < 3 || n % 3 || !getpts(d, a[1], n, v, &l)) return 0;
    std::vector<Pt> o; Pt c = d->dev(d->pos.x, d->pos.y);
    for (int i = 0; i + 2 < n; i += 3) { bez(o, c, v[i], v[i + 1], v[i + 2]); c = v[i + 2]; }
    to(d, o, l.back()); return 1;
}
static u32 polypoly(const Args& a, bool closed) {
    DCARG(d, 0, 0); int n = a.i(3); if (n <= 0 || n > 100000 || !gok(a[2])) return 0;
    std::vector<std::vector<Pt>> f(n); u32 p = a[1];
    for (int i = 0; i < n; i++) { int k = r32(a[2] + 4 * i); if (!getpts(d, p, k, f[i])) return 0; p += 8 * k; }
    polys(d, std::move(f), closed); return 1;
}
GAPI(PolyPolygon, 4) { return polypoly(a, true); }
GAPI(PolyPolyline, 4) { return polypoly(a, false); }
GAPI(PolyDraw, 4) {
    DCARG(d, 0, 0); std::vector<Pt> v, l; int n = a.i(3);
    if (!gok(a[2]) || !getpts(d, a[1], n, v, &l)) return 0;
    Pt start = d->pos;
    for (int i = 0; i < n; i++) {
        u8 t = r8(a[2] + i);
        if ((t & 6) == 6) { d->pos = start = l[i]; if (d->inpath) path_add(d, {v[i]}, false); continue; }
        if ((t & 6) == 4) {
            if (i + 2 >= n) return 0;
            std::vector<Pt> o; bez(o, d->dev(d->pos.x, d->pos.y), v[i], v[i + 1], v[i + 2]); i += 2; t = r8(a[2] + i); to(d, o, l[i]);
        } else to(d, {v[i]}, l[i]);
        if (t & 1) { if (d->inpath) { if (!d->path.figs.empty()) d->path.closed.back() = true; d->pos = start; } else to(d, {d->dev(start.x, start.y)}, start); }
    }
    return 1;
}

// ---------- paths ----------
GAPI(BeginPath, 1) { DCARG(d, 0, 0); d->path = {}; d->inpath = true; d->haspath = false; return 1; }
GAPI(EndPath, 1) { DCARG(d, 0, 0); if (!d->inpath) return 0; d->inpath = false; d->haspath = true; return 1; }
GAPI(AbortPath, 1) { DCARG(d, 0, 0); d->path = {}; d->inpath = d->haspath = false; return 1; }
GAPI(CloseFigure, 1) { DCARG(d, 0, 0); if (!d->inpath) return 0; if (!d->path.closed.empty()) d->path.closed.back() = true; return 1; }
GAPI(FlattenPath, 1) { DCARG(d, 0, 0); return d->haspath; }
GAPI(WidenPath, 1) { DCARG(d, 0, 0); return d->haspath; }
static u32 paint_path(u32 h, bool fill, bool strk) {
    DC* d = dc_get(h); if (!d || !d->haspath) return 0;
    Path p = std::move(d->path); d->path = {}; d->haspath = false;
    if (fill && !d->brush->null()) fill_rgn(d, rgn_poly(p.figs, d->fillmode == 2), realize_brush(d, d->brush), d->rop2);
    if (strk) for (size_t i = 0; i < p.figs.size(); i++) stroke(d, {p.figs[i]}, p.closed[i]);
    return 1;
}
GAPI(FillPath, 1) { return paint_path(a[0], true, false); }
GAPI(StrokePath, 1) { return paint_path(a[0], false, true); }
GAPI(StrokeAndFillPath, 1) { return paint_path(a[0], true, true); }
GAPI(PathToRegion, 1) {
    DCARG(d, 0, 0); if (!d->haspath) return 0;
    Rgn g = rgn_poly(d->path.figs, d->fillmode == 2); d->path = {}; d->haspath = false; return rgn_new(g);
}
GAPI(SelectClipPath, 2) {
    DCARG(d, 0, 0); if (!d->haspath || a[1] < 1 || a[1] > 5) return 0;
    Rgn g = rgn_poly(d->path.figs, d->fillmode == 2); d->path = {}; d->haspath = false;
    dc_setclip(d, &g, a[1]); return 1;
}
GAPI(GetPath, 4) {
    DCARG(d, 0, (u32)-1); if (!d->haspath) return (u32)-1;
    int n = 0; for (auto& f : d->path.figs) n += f.size();
    if (!a[3]) return n;
    if (a.i(3) < n) return (u32)-1;
    int k = 0;
    for (size_t i = 0; i < d->path.figs.size(); i++) for (size_t j = 0; j < d->path.figs[i].size(); j++, k++) {
        Pt p = d->path.figs[i][j]; putpt(a[1] + 8 * k, d->lx(p.x), d->ly(p.y));
        w8(a[2] + k, (j ? 2 : 6) | (j + 1 == d->path.figs[i].size() && d->path.closed[i] ? 1 : 0));
    }
    return n;
}

// ---------- regions ----------
static Rgn rgn_dev(DC* d, const Rgn& g) {
    if (d->vext == d->wext) return g.moved(d->dx(0), d->dy(0));
    Rgn o; for (auto& r : g.v) o = combine(o, Rgn(d->devrc(r)), R_OR); return o;
}
#define RGNARG(v, i) Region* v = as<Region>(a[i]); if (!v) return 0
GAPI(FillRgn, 3) { DCARG(d, 0, 0); RGNARG(r, 1); Brush* b = brush_get(a[2]); if (!b) return 0; fill_rgn(d, rgn_dev(d, r->r), realize_brush(d, b), d->rop2); return 1; }
GAPI(PaintRgn, 2) { DCARG(d, 0, 0); RGNARG(r, 1); fill_rgn(d, rgn_dev(d, r->r), realize_brush(d, d->brush), d->rop2); return 1; }
GAPI(InvertRgn, 2) { DCARG(d, 0, 0); RGNARG(r, 1); Pat p; fill_rgn(d, rgn_dev(d, r->r), p, 6); return 1; }
GAPI(FrameRgn, 5) {
    DCARG(d, 0, 0); RGNARG(r, 1); Brush* b = brush_get(a[2]); if (!b) return 0;
    Rgn g = rgn_dev(d, r->r);
    int w = std::max(1, (int)lround(a.i(3) * fabs(d->sx()))), h = std::max(1, (int)lround(a.i(4) * fabs(d->sy())));
    fill_rgn(d, combine(g, inset(g, w, h), R_DIFF), realize_brush(d, b), d->rop2); return 1;
}

// ---------- pixels ----------
GAPI(GetPixel, 3) {
    DCARG(d, 0, 0xffffffff); int x = d->dx(a.i(1)) + d->ox, y = d->dy(a.i(2)) + d->oy;
    if (!d->clipr().has(x, y)) return 0xffffffff;
    Surf* s = d->surf(); return swap_rb(s->rgb(s->get(x, y)));
}
GAPI(SetPixel, 4) {
    DCARG(d, 0, 0xffffffff); int x = d->dx(a.i(1)) + d->ox, y = d->dy(a.i(2)) + d->oy;
    if (!d->clipr().has(x, y)) return 0xffffffff;
    Surf* s = d->surf(); u32 v = d->raw(a[3]); s->put(x, y, v); d->touched();
    return swap_rb(s->rgb(v));
}
GAPI(SetPixelV, 4) { return api_SetPixel(a) != 0xffffffff; }
static u32 flood(const Args& a, int type) {
    DCARG(d, 0, 0); Surf* s = d->surf(); const Rgn& c = d->clipr();
    int x0 = d->dx(a.i(1)) + d->ox, y0 = d->dy(a.i(2)) + d->oy;
    if (!c.has(x0, y0)) return 0;
    Pat p = realize_brush(d, d->brush); if (p.none) return 0;
    u32 key = s->rgb(d->raw(a[3])); Rc bb = c.box;
    std::vector<u8> seen((size_t)bb.w() * bb.h());
    auto ok = [&](int x, int y) {
        if (!bb.has(x, y) || seen[(size_t)(y - bb.t) * bb.w() + x - bb.l] || !c.has(x, y)) return false;
        bool eq = s->rgb(s->get(x, y)) == key; return type ? eq : !eq;
    };
    if (!ok(x0, y0)) return 0;
    std::vector<Pt> st{{x0, y0}};
    while (!st.empty()) {
        Pt q = st.back(); st.pop_back();
        if (!ok(q.x, q.y)) continue;
        int l = q.x, r = q.x + 1;
        while (ok(l - 1, q.y)) l--;
        while (ok(r, q.y)) r++;
        u8* row = s->row(q.y);
        for (int x = l; x < r; x++) { seen[(size_t)(q.y - bb.t) * bb.w() + x - bb.l] = 1; s->put(row, x, p.at(x, q.y)); }
        for (int y : {q.y - 1, q.y + 1}) for (int x = l; x < r; x++) if (ok(x, y) && (x == l || !ok(x - 1, y))) st.push_back({x, y});
    }
    d->touched(); return 1;
}
GAPI(ExtFloodFill, 5) { return flood(a, a[4]); }
GAPI(FloodFill, 4) { return flood(a, 0); }

static u32 gradient(const Args& a) {
    DCARG(d, 0, 0); Surf* s = d->surf(); const Rgn& c = d->clipr();
    struct V { int x, y; int c[3]; };
    auto vert = [&](u32 i) { u32 p = a[1] + 16 * i; V v{d->dx(r32(p)) + d->ox, d->dy(r32(p + 4)) + d->oy, {r16(p + 8) >> 8, r16(p + 10) >> 8, r16(p + 12) >> 8}}; return v; };
    if (!gok(a[1]) || !gok(a[3])) return 0;
    for (u32 k = 0; k < a[4]; k++) {
        if (a[5] < 2) {
            u32 i0 = r32(a[3] + 8 * k), i1 = r32(a[3] + 8 * k + 4); if (i0 >= a[2] || i1 >= a[2]) return 0;
            V p = vert(i0), q = vert(i1);
            if (a[5] == 0 ? p.x > q.x : p.y > q.y) std::swap(p, q);
            Rc r = norm({p.x, p.y, q.x, q.y}), l = isect(r, c.box);
            for (int y = l.t; y < l.b; y++) for (int x = l.l; x < l.r; x++) {
                if (!c.has(x, y)) continue;
                int n = a[5] ? y - r.t : x - r.l, m = a[5] ? r.h() : r.w(); u32 col = 0;
                for (int j = 0; j < 3; j++) col = col << 8 | (p.c[j] + (q.c[j] - p.c[j]) * n / m);
                s->put(x, y, s->raw(col));
            }
        } else {
            V v[3]; for (int j = 0; j < 3; j++) { u32 i = r32(a[3] + 12 * k + 4 * j); if (i >= a[2]) return 0; v[j] = vert(i); }
            Rc r = isect({std::min({v[0].x, v[1].x, v[2].x}), std::min({v[0].y, v[1].y, v[2].y}), std::max({v[0].x, v[1].x, v[2].x}), std::max({v[0].y, v[1].y, v[2].y})}, c.box);
            double den = (double)(v[1].y - v[2].y) * (v[0].x - v[2].x) + (double)(v[2].x - v[1].x) * (v[0].y - v[2].y);
            if (!den) continue;
            for (int y = r.t; y < r.b; y++) for (int x = r.l; x < r.r; x++) {
                double w0 = ((double)(v[1].y - v[2].y) * (x - v[2].x) + (double)(v[2].x - v[1].x) * (y - v[2].y)) / den;
                double w1 = ((double)(v[2].y - v[0].y) * (x - v[2].x) + (double)(v[0].x - v[2].x) * (y - v[2].y)) / den, w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0 || !c.has(x, y)) continue;
                u32 col = 0; for (int j = 0; j < 3; j++) col = col << 8 | std::clamp((int)(w0 * v[0].c[j] + w1 * v[1].c[j] + w2 * v[2].c[j]), 0, 255);
                s->put(x, y, s->raw(col));
            }
        }
    }
    d->touched(); return 1;
}
GAPI(GdiGradientFill, 6) { return gradient(a); }
API("msimg32.dll", GradientFill, 6) { return gradient(a); }

#include "gdi.h"

namespace gdi {

void Rgn::set(Rc r) {
    v.clear(); r = norm(r);
    if (r.empty()) { box = {}; return; }
    v.push_back(r); box = r;
}
void Rgn::fix() {
    if (v.empty()) { box = {}; return; }
    box = v[0];
    for (auto& r : v) { box.l = std::min(box.l, r.l); box.r = std::max(box.r, r.r); }
    box.b = v.back().b;
}
bool Rgn::has(int x, int y) const {
    if (!box.has(x, y)) return false;
    if (v.size() == 1) return true;
    auto it = std::partition_point(v.begin(), v.end(), [&](const Rc& r) { return r.b <= y; });
    for (; it != v.end() && it->t <= y; ++it) { if (x < it->l) return false; if (x < it->r) return true; }
    return false;
}
bool Rgn::hits(Rc r) const {
    if (isect(box, r).empty()) return false;
    for (auto& q : v) if (!isect(q, r).empty()) return true;
    return false;
}
void Rgn::move(int x, int y) {
    if (v.empty()) return;
    for (auto& r : v) r = offs(r, x, y);
    box = offs(box, x, y);
}

// Merge the band starting at `start` into the previous band if identical.
static void coalesce(std::vector<Rc>& v, size_t& prev, size_t start) {
    size_t n = v.size() - start;
    if (!n) return;
    if (prev < start && start - prev == n && v[prev].b == v[start].t) {
        bool same = true;
        for (size_t i = 0; i < n; i++) if (v[prev + i].l != v[start + i].l || v[prev + i].r != v[start + i].r) { same = false; break; }
        if (same) { for (size_t i = prev; i < start; i++) v[i].b = v[start].b; v.resize(start); return; }
    }
    prev = start;
}
void Rgn::span(int y, int l, int r) {
    if (r <= l) return;
    if (!v.empty() && v.back().t == y && v.back().b == y + 1 && v.back().r >= l) { v.back().r = std::max(v.back().r, r); return; }
    v.push_back({l, y, r, y + 1});
}
static void compact(Rgn& g) {
    std::vector<Rc> in; in.swap(g.v);
    size_t prev = 0;
    for (size_t i = 0; i < in.size();) {
        size_t start = g.v.size(), j = i;
        while (j < in.size() && in[j].t == in[i].t) g.v.push_back(in[j++]);
        coalesce(g.v, prev, start); i = j;
    }
    g.fix();
}

Rgn combine(const Rgn& a, const Rgn& b, int op) {
    Rgn o;
    if (op == R_COPY) return a;
    if (op == R_AND) {
        if (isect(a.box, b.box).empty()) return o;
        if (a.v.size() == 1 && b.v.size() == 1) return Rgn(isect(a.box, b.box));
    }
    if (op == R_OR) { if (a.v.empty()) return b; if (b.v.empty()) return a; }
    if (op == R_DIFF) { if (a.v.empty()) return o; if (isect(a.box, b.box).empty()) return a; }
    std::vector<int> ys;
    for (auto& r : a.v) { ys.push_back(r.t); ys.push_back(r.b); }
    for (auto& r : b.v) { ys.push_back(r.t); ys.push_back(r.b); }
    std::sort(ys.begin(), ys.end()); ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    auto in = [&](bool x, bool y) { switch (op) { case R_AND: return x && y; case R_OR: return x || y; case R_XOR: return x != y; default: return x && !y; } };
    size_t ia = 0, ib = 0, prev = 0;
    std::vector<std::pair<int, int>> ev;
    for (size_t k = 0; k + 1 < ys.size(); k++) {
        int y0 = ys[k], y1 = ys[k + 1];
        while (ia < a.v.size() && a.v[ia].b <= y0) ia++;
        while (ib < b.v.size() && b.v[ib].b <= y0) ib++;
        ev.clear();
        for (size_t i = ia; i < a.v.size() && a.v[i].t <= y0; i++) { ev.push_back({a.v[i].l, 1}); ev.push_back({a.v[i].r, -1}); }
        for (size_t i = ib; i < b.v.size() && b.v[i].t <= y0; i++) { ev.push_back({b.v[i].l, 2}); ev.push_back({b.v[i].r, -2}); }
        if (ev.empty()) continue;
        std::sort(ev.begin(), ev.end());
        size_t start = o.v.size();
        int ca = 0, cb = 0, x0 = 0; bool on = false;
        for (size_t i = 0; i < ev.size();) {
            int x = ev[i].first;
            for (; i < ev.size() && ev[i].first == x; i++) { int e = ev[i].second; if (e == 1 || e == -1) ca += e; else cb += e / 2; }
            bool now = in(ca > 0, cb > 0);
            if (now && !on) x0 = x;
            else if (!now && on && x > x0) o.v.push_back({x0, y0, x, y1});
            on = now;
        }
        coalesce(o.v, prev, start);
    }
    o.fix();
    return o;
}

// Half-width inset of an ellipse row.
static int ell_inset(int w, int h, int row) {
    double a = w / 2.0, b = h / 2.0, dy = (row + 0.5 - b) / b;
    double q = 1 - dy * dy; if (q < 0) q = 0;
    return std::clamp((int)std::floor(a - a * std::sqrt(q) + 0.5), 0, std::max(0, (w - 1) / 2));
}
Rgn rgn_ellipse(Rc r) {
    Rgn g; r = norm(r);
    if (r.empty() || r.h() > 100000) return g;
    for (int y = 0; y < r.h(); y++) { int i = ell_inset(r.w(), r.h(), y); g.span(r.t + y, r.l + i, r.r - i); }
    compact(g); return g;
}
Rgn rgn_roundrect(Rc r, int ew, int eh) {
    r = norm(r); ew = std::min(abs(ew), r.w()); eh = std::min(abs(eh), r.h());
    if (ew < 2 || eh < 2) return Rgn(r);
    Rgn g; if (r.h() > 100000) return g;
    for (int y = 0; y < r.h(); y++) {
        int i = 0;
        if (y < eh / 2) i = ell_inset(ew, eh, y);
        else if (y >= r.h() - eh / 2) i = ell_inset(ew, eh, eh - (r.h() - y));
        g.span(r.t + y, r.l + i, r.r - i);
    }
    compact(g); return g;
}
Rgn rgn_poly(const std::vector<std::vector<Pt>>& polys, bool winding) {
    struct E { int x0, y0, x1, y1, dir; };
    std::vector<E> es; int ymin = INT32_MAX, ymax = INT32_MIN;
    for (auto& p : polys) {
        if (p.size() < 2) continue;
        for (size_t i = 0; i < p.size(); i++) {
            Pt a = p[i], b = p[(i + 1) % p.size()];
            if (a.y == b.y) continue;
            int dir = 1; if (a.y > b.y) { std::swap(a, b); dir = -1; }
            es.push_back({a.x, a.y, b.x, b.y, dir});
            ymin = std::min(ymin, a.y); ymax = std::max(ymax, b.y);
        }
    }
    Rgn g; if (es.empty()) return g;
    ymin = std::max(ymin, -32768); ymax = std::min(ymax, 32768);
    std::sort(es.begin(), es.end(), [](const E& a, const E& b) { return a.y0 < b.y0; });
    std::vector<E> act; std::vector<std::pair<int, int>> xs; size_t k = 0;
    for (int y = ymin; y < ymax; y++) {
        while (k < es.size() && es[k].y0 <= y) act.push_back(es[k++]);
        std::erase_if(act, [&](const E& e) { return e.y1 <= y; });
        xs.clear();
        for (auto& e : act) {
            double x = e.x0 + (double)(e.x1 - e.x0) * (y - e.y0) / (e.y1 - e.y0);
            xs.push_back({clampc((s64)std::ceil(x - 1e-9)), e.dir});
        }
        std::sort(xs.begin(), xs.end());
        int w = 0;
        for (size_t i = 0; i + 1 < xs.size(); i++) {
            w += winding ? xs[i].second : 1;
            if (winding ? w != 0 : (w & 1)) g.span(y, xs[i].first, xs[i + 1].first);
        }
    }
    compact(g); return g;
}

u32 rgn_new(Rgn r) { auto* o = new Region; o->r = std::move(r); return obj_add(o); }

}  // namespace gdi

using namespace gdi;
#define RGN(v, i, fail) Region* v = as<Region>(a[i]); if (!v) return fail

static std::vector<Pt> pts(u32 p, int n) { std::vector<Pt> v; for (int i = 0; i < n; i++) v.push_back(getpt(p + 8 * i)); return v; }

GAPI(CreateRectRgn, 4) { return rgn_new(Rgn({a.i(0), a.i(1), a.i(2), a.i(3)})); }
GAPI(CreateRectRgnIndirect, 1) { return a[0] ? rgn_new(Rgn(getrc(a[0]))) : 0; }
GAPI(SetRectRgn, 5) { RGN(r, 0, 0); r->r.set({a.i(1), a.i(2), a.i(3), a.i(4)}); return 1; }
GAPI(CreateEllipticRgn, 4) { return rgn_new(rgn_ellipse({a.i(0), a.i(1), a.i(2), a.i(3)})); }
GAPI(CreateEllipticRgnIndirect, 1) { return a[0] ? rgn_new(rgn_ellipse(getrc(a[0]))) : 0; }
GAPI(CreateRoundRectRgn, 6) { return rgn_new(rgn_roundrect({a.i(0), a.i(1), a.i(2), a.i(3)}, a.i(4), a.i(5))); }
GAPI(CreatePolygonRgn, 3) {
    if (!a[0] || a.i(1) < 2 || a.i(1) > 1000000) return 0;
    return rgn_new(rgn_poly({pts(a[0], a.i(1))}, a[2] == 2));
}
GAPI(CreatePolyPolygonRgn, 4) {
    if (!a[0] || !a[1] || a.i(2) <= 0 || a.i(2) > 100000) return 0;
    std::vector<std::vector<Pt>> v; u32 p = a[0];
    for (int i = 0; i < a.i(2); i++) { int n = r32(a[1] + 4 * i); if (n < 0 || n > 1000000) return 0; v.push_back(pts(p, n)); p += 8 * n; }
    return rgn_new(rgn_poly(v, a[3] == 2));
}
GAPI(CombineRgn, 4) {
    RGN(d, 0, 0); RGN(s1, 1, 0);
    int op = a.i(3); if (op < 1 || op > 5) return 0;
    if (op == R_COPY) { d->r = s1->r; return d->r.type(); }
    RGN(s2, 2, 0);
    d->r = combine(s1->r, s2->r, op); return d->r.type();
}
GAPI(EqualRgn, 2) { RGN(x, 0, 0); RGN(y, 1, 0); return x->r.v == y->r.v; }
GAPI(OffsetRgn, 3) { RGN(r, 0, 0); r->r.move(a.i(1), a.i(2)); return r->r.type(); }
GAPI(GetRgnBox, 2) { RGN(r, 0, 0); putrc(a[1], r->r.box); return r->r.type(); }
GAPI(PtInRegion, 3) { RGN(r, 0, 0); return r->r.has(a.i(1), a.i(2)); }
GAPI(RectInRegion, 2) { RGN(r, 0, 0); return a[1] && r->r.hits(norm(getrc(a[1]))); }
GAPI(GetRegionData, 3) {
    RGN(r, 0, 0); u32 n = r->r.v.size(), sz = 32 + 16 * n;
    if (!a[2]) return sz;
    if (a[1] < sz) return 0;
    u32 p = a[2]; w32(p, 32); w32(p + 4, 1); w32(p + 8, n); w32(p + 12, 16 * n); putrc(p + 16, r->r.box);
    for (u32 i = 0; i < n; i++) putrc(p + 32 + 16 * i, r->r.v[i]);
    return sz;
}
GAPI(ExtCreateRegion, 3) {
    u32 p = a[2]; if (!p || a[1] < 32) return 0;
    u32 hs = r32(p), n = r32(p + 8);
    if (hs < 32 || (u64)hs + 16ull * n > a[1]) return 0;
    float m[6] = {1, 0, 0, 1, 0, 0};
    if (a[0]) memcpy(m, gptr(a[0]), 24);
    std::vector<Rc> rs;
    for (u32 i = 0; i < n; i++) {
        Rc r = getrc(p + hs + 16 * i);
        if (a[0]) r = {(int)lroundf(r.l * m[0] + r.t * m[2] + m[4]), (int)lroundf(r.l * m[1] + r.t * m[3] + m[5]),
                       (int)lroundf(r.r * m[0] + r.b * m[2] + m[4]), (int)lroundf(r.r * m[1] + r.b * m[3] + m[5])};
        r = norm(r); if (!r.empty()) rs.push_back(r);
    }
    Rgn g; bool clean = true;
    for (size_t i = 1; i < rs.size() && clean; i++) {
        const Rc &x = rs[i - 1], &y = rs[i];
        if (!((x.t == y.t && x.b == y.b && x.r <= y.l) || x.b <= y.t)) clean = false;
    }
    if (clean) { g.v = rs; compact(g); }
    else for (auto& r : rs) g = combine(g, Rgn(r), R_OR);
    return rgn_new(std::move(g));
}

// ---------- clipping ----------
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail
GAPI(SelectClipRgn, 2) {
    DCARG(d, 0, 0);
    if (!a[1]) return dc_setclip(d, nullptr, R_COPY);
    RGN(r, 1, 0); return dc_setclip(d, &r->r, R_COPY);
}
GAPI(ExtSelectClipRgn, 3) {
    DCARG(d, 0, 0);
    if (a.i(2) < 1 || a.i(2) > 5) return 0;
    if (!a[1]) return a[2] == R_COPY ? dc_setclip(d, nullptr, R_COPY) : 0;
    RGN(r, 1, 0); return dc_setclip(d, &r->r, a[2]);
}
GAPI(IntersectClipRect, 5) { DCARG(d, 0, 0); Rgn r(d->devrc({a.i(1), a.i(2), a.i(3), a.i(4)})); return dc_setclip(d, &r, R_AND); }
GAPI(ExcludeClipRect, 5) { DCARG(d, 0, 0); Rgn r(d->devrc({a.i(1), a.i(2), a.i(3), a.i(4)})); return dc_setclip(d, &r, R_DIFF); }
GAPI(OffsetClipRgn, 3) {
    DCARG(d, 0, 0);
    if (d->hasclip) { d->clip.move((int)lround(a.i(1) * d->sx()), (int)lround(a.i(2) * d->sy())); d->dirty_clip(); }
    return dc_cliptype(d);
}
GAPI(GetClipRgn, 2) {
    DCARG(d, 0, (u32)-1);
    if (!d->hasclip) return 0;
    RGN(r, 1, (u32)-1); r->r = d->clip; return 1;
}
GAPI(GetRandomRgn, 3) {
    DCARG(d, 0, (u32)-1); RGN(r, 1, (u32)-1);
    switch (a[2]) {
    case 1: if (!d->hasclip) return 0; r->r = d->clip; return 1;
    case 2: if (!d->hasmeta) return 0; r->r = d->meta; return 1;
    case 3: if (!d->hasclip && !d->hasmeta) return 0; r->r = dc_clipdev(d); return 1;
    case 4: r->r = d->hasvis ? d->vis : Rgn(offs(d->bounds(), d->ox, d->oy)); return 1;
    }
    return (u32)-1;
}
GAPI(SetMetaRgn, 1) {
    DCARG(d, 0, 0);
    if (d->hasclip) { d->meta = d->hasmeta ? combine(d->meta, d->clip, R_AND) : d->clip; d->hasmeta = true; d->hasclip = false; d->clip = {}; d->dirty_clip(); }
    return dc_cliptype(d);
}
GAPI(GetMetaRgn, 2) { DCARG(d, 0, 0); RGN(r, 1, 0); if (!d->hasmeta) return 0; r->r = d->meta; return 1; }
GAPI(GetClipBox, 2) {
    DCARG(d, 0, 0); if (!a[1]) return 0;
    const Rgn& c = d->clipr();
    if (c.v.empty()) { putrc(a[1], {}); return 1; }
    putrc(a[1], d->logrc(offs(c.box, -d->ox, -d->oy)));
    return c.type();
}
GAPI(PtVisible, 3) { DCARG(d, 0, (u32)-1); return d->clipr().has(d->dx(a.i(1)) + d->ox, d->dy(a.i(2)) + d->oy); }
GAPI(RectVisible, 2) { DCARG(d, 0, 0); return a[1] && d->clipr().hits(offs(d->devrc(getrc(a[1])), d->ox, d->oy)); }

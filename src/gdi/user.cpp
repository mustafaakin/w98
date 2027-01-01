// user32 drawing entry points.
#include "gdi.h"

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail

// ---------- system colors ----------
#define C(r, g, b) ((r) | (g) << 8 | (b) << 16)
static u32 syscol[31] = {
    C(192, 192, 192), C(0, 128, 128), C(0, 0, 128), C(128, 128, 128), C(192, 192, 192), C(255, 255, 255), C(0, 0, 0), C(0, 0, 0),
    C(0, 0, 0), C(255, 255, 255), C(192, 192, 192), C(192, 192, 192), C(128, 128, 128), C(0, 0, 128), C(255, 255, 255), C(192, 192, 192),
    C(128, 128, 128), C(128, 128, 128), C(0, 0, 0), C(192, 192, 192), C(255, 255, 255), C(0, 0, 0), C(192, 192, 192), C(0, 0, 0),
    C(255, 255, 225), C(181, 181, 181), C(0, 0, 255), C(16, 132, 208), C(181, 181, 181), C(0, 0, 128), C(192, 192, 192)};
static u32 sysbr[31];
u32 gdi::sys_color(int i) { return i >= 0 && i < 31 ? syscol[i] : 0; }
u32 gdi::sys_brush(int i) {
    init(); if (i < 0 || i >= 31) return 0;
    if (!sysbr[i]) { sysbr[i] = brush_solid(syscol[i]); obj_get(sysbr[i])->stock = true; }
    return sysbr[i];
}
UAPI(GetSysColor, 1) { return sys_color(a.i(0)); }
UAPI(GetSysColorBrush, 1) { return sys_brush(a.i(0)); }
UAPI(SetSysColors, 3) {
    for (int i = 0; i < a.i(0); i++) {
        int k = r32(a[1] + 4 * i); if (k < 0 || k >= 31) continue;
        syscol[k] = r32(a[2] + 4 * i) & 0xffffff;
        if (sysbr[k]) as<Brush>(sysbr[k])->color = syscol[k];
    }
    return 1;
}

// ---------- window DCs ----------
static u32 U(const char* n, std::initializer_list<u32> v) { return call_api("user32.dll", n, v); }
static bool have(const char* n) { return api_find("user32.dll", n) != 0; }
static u32 scratch() { static u32 p = galloc(256); memset(gptr(p), 0, 256); return p; }
static std::map<u32, u32> owned_dcs;

static DC* win_dc(u32 hwnd, bool whole, bool cache = false) {
    init();
    int x, y, w, h;
    if (!hwnd || !user_client_rect(hwnd, x, y, w, h)) {
        DC* d = dc_new(K_SCREEN); d->hwnd = hwnd; return d;
    }
    if (whole) {
        user_window_rect(hwnd, x, y, w, h);
        DC* d = dc_get(gdi_window_dc(hwnd, x, y, w, h)); d->track = 2; return d;
    }
    bool own = !cache && (U("GetClassLongA", {hwnd, (u32)-26}) & 0x60);
    if (own) {
        auto it = owned_dcs.find(hwnd);
        if (it != owned_dcs.end()) if (DC* d = dc_get(it->second)) { d->ox = x; d->oy = y; d->cw = w; d->ch = h; d->dirty_clip(); return d; }
    }
    DC* d = dc_get(gdi_window_dc(hwnd, x, y, w, h));
    d->track = 1;
    if (own) { d->owned = true; owned_dcs[hwnd] = d->h; }
    return d;
}
UAPI(GetDC, 1) { return win_dc(a[0], false)->h; }
UAPI(GetWindowDC, 1) { return win_dc(a[0], true)->h; }
UAPI(GetDCEx, 3) {
    u32 fl = a[2];
    DC* d = win_dc(a[0], fl & 1, fl & 2);
    if (Region* r = as<Region>(a[1]); r && (fl & 0xc0)) {
        Rgn v(offs(d->bounds(), d->ox, d->oy));
        d->vis = combine(v, r->r, fl & 0x80 ? R_AND : R_DIFF); d->hasvis = true; d->dirty_clip();
    }
    return d->h;
}
UAPI(ReleaseDC, 2) { gdi_window_release(a[1]); return 1; }
UAPI(WindowFromDC, 1) { DCARG(d, 0, 0); return d->hwnd; }
UAPI(BeginPaint, 2) {
    u32 hwnd = a[0], ps = a[1];
    DC* d = win_dc(hwnd, false); u32 h = d->h;
    Rc b = d->bounds(), rc = b;
    if (have("GetUpdateRect")) {
        u32 p = scratch();
        if (U("GetUpdateRect", {hwnd, p, 0})) { Rc u = isect(getrc(p), b); if (!u.empty()) rc = u; }
    }
    user_validate(hwnd);
    if (rc != b) { d->vis = Rgn(offs(rc, d->ox, d->oy)); d->hasvis = true; d->dirty_clip(); }
    d->inpaint = true;
    u32 erased = user_send(hwnd, 0x14, h, 0);
    if (gok(ps)) { memset(gptr(ps), 0, 64); w32(ps, h); w32(ps + 4, erased ? 0 : 1); putrc(ps + 8, rc); }
    return h;
}
UAPI(EndPaint, 2) {
    if (!gok(a[1])) return 1;
    DC* d = dc_get(r32(a[1]));
    if (d && d->owned) { d->hasvis = false; d->dirty_clip(); }
    gdi_window_release(r32(a[1])); return 1;
}

// ---------- rectangles ----------
static void fillr(DC* d, Rc r, u32 c) { if (!r.empty()) fill_color(d, r, c); }
static void sysf(DC* d, int l, int t, int r, int b, int c) { fillr(d, {l, t, r, b}, syscol[c]); }
static void pat_rect(DC* d, Rc r, Brush* b) { fill_rgn(d, Rgn(r), realize_brush(d, b), 13); }
UAPI(FillRect, 3) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Brush* b = brush_get(a[2]); if (!b) return 0;
    pat_rect(d, d->devrc(getrc(a[1])), b); return 1;
}
UAPI(FrameRect, 3) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Brush* b = brush_get(a[2]); if (!b) return 0;
    Rc r = d->devrc(getrc(a[1])); if (r.empty()) return 1;
    Pat p = realize_brush(d, b);
    fill_rgn(d, combine(Rgn(r), Rgn({r.l + 1, r.t + 1, r.r - 1, r.b - 1}), R_DIFF), p, 13); return 1;
}
UAPI(InvertRect, 2) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Pat p; fill_rgn(d, Rgn(d->devrc(getrc(a[1]))), p, 6); return 1;
}
UAPI(DrawFocusRect, 2) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Rc r = offs(d->devrc(getrc(a[1])), d->ox, d->oy); Surf* s = d->surf(); const Rgn& c = d->clipr();
    auto inv = [&](int x, int y) { if (((x + y) & 1) == 0 && c.has(x, y)) s->put(x, y, ~s->get(x, y) & s->allbits()); };
    if (r.empty() || r.w() > 65536 || r.h() > 65536) return 1;
    for (int x = r.l; x < r.r; x++) { inv(x, r.t); if (r.h() > 1) inv(x, r.b - 1); }
    for (int y = r.t + 1; y < r.b - 1; y++) { inv(r.l, y); if (r.w() > 1) inv(r.r - 1, y); }
    d->touched(); return 1;
}

enum { FACE = 15, SHADOW = 16, HILITE = 20, DARK = 21, LIGHT = 22, WINDOW = 5, FRAME = 6, TEXT = 18, GRAY = 17 };
static void edge1(DC* d, Rc& r, u32 fl, int tl, int br) {
    int l = r.l, t = r.t, rr = r.r, b = r.b;
    if (fl & 1) sysf(d, l, t, l + 1, b, tl);
    if (fl & 2) sysf(d, l, t, rr, t + 1, tl);
    if (fl & 4) sysf(d, rr - 1, t, rr, b, br);
    if (fl & 8) sysf(d, l, b - 1, rr, b, br);
    if (fl & 1) r.l++;
    if (fl & 2) r.t++;
    if (fl & 4) r.r--;
    if (fl & 8) r.b--;
}
static void edge(DC* d, Rc& r, u32 e, u32 fl) {
    bool outer = e & 3, inner = e & 12;
    if (fl & 0xc000) {
        int c = fl & 0x8000 ? FRAME : SHADOW;
        if (outer) edge1(d, r, fl, c, c);
        if (inner) edge1(d, r, fl, fl & 0x8000 ? WINDOW : FACE, fl & 0x8000 ? WINDOW : FACE);
    } else {
        bool soft = fl & 0x1000;
        if (outer) {
            if (e & 2) edge1(d, r, fl, SHADOW, HILITE);
            else if (soft) edge1(d, r, fl, HILITE, DARK);
            else if (inner) edge1(d, r, fl, LIGHT, DARK);
            else edge1(d, r, fl, LIGHT, SHADOW);
        }
        if (inner) {
            if (e & 8) { if (outer) edge1(d, r, fl, DARK, LIGHT); else edge1(d, r, fl, DARK, HILITE); }
            else edge1(d, r, fl, soft && outer ? LIGHT : HILITE, SHADOW);
        }
    }
    if (fl & 0x800) sysf(d, r.l, r.t, r.r, r.b, fl & 0x8000 ? WINDOW : FACE);
}
UAPI(DrawEdge, 4) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Rc r = d->devrc(getrc(a[1]));
    edge(d, r, a[2], a[3]);
    if (a[3] & 0x2000) putrc(a[1], d->logrc(r));
    return 1;
}

// ---------- frame controls ----------
static void px(DC* d, int x, int y, u32 c) { fill_raw(d, {x, y, x + 1, y + 1}, d->raw(c)); }
static void pattern(DC* d, int x, int y, std::initializer_list<const char*> rows, u32 c, int k = 1) {
    u32 v = d->raw(c); int j = 0;
    for (const char* r : rows) { for (int i = 0; r[i]; i++) if (r[i] == '#') fill_raw(d, {x + i * k, y + j * k, x + (i + 1) * k, y + (j + 1) * k}, v); j++; }
}
static void arrow(DC* d, int cx, int cy, int n, int dir, u32 c) {
    u32 v = d->raw(c); int o = n / 2;
    for (int i = 0; i < n; i++) {
        int hw = i;
        switch (dir) {
        case 0: fill_raw(d, {cx - hw, cy - o + i, cx + hw + 1, cy - o + i + 1}, v); break;
        case 1: fill_raw(d, {cx - hw, cy - o + n - 1 - i, cx + hw + 1, cy - o + n - i}, v); break;
        case 2: fill_raw(d, {cx - o + i, cy - hw, cx - o + i + 1, cy + hw + 1}, v); break;
        default: fill_raw(d, {cx - o + n - 1 - i, cy - hw, cx - o + n - i, cy + hw + 1}, v); break;
        }
    }
}
static void glyph_at(DC* d, Rc r, int kind, int ox, int oy, u32 c) {
    int cx = (r.l + r.r) / 2 + ox, cy = (r.t + r.b) / 2 + oy, n = std::max(6, std::min(r.w(), r.h()));
    int k = std::max(1, n / 14);
    auto box = [&](int x, int y, int w, int h) { fillr(d, {x, y, x + w, y + 1}, c); fillr(d, {x, y + 1, x + w, y + 2}, c); fillr(d, {x, y + h - 1, x + w, y + h}, c); fillr(d, {x, y, x + 1, y + h}, c); fillr(d, {x + w - 1, y, x + w, y + h}, c); };
    switch (kind) {
    case 0: pattern(d, cx - 4 * k, cy - 3 * k, {"##....##", ".##..##.", "..####..", "...##...", "..####..", ".##..##.", "##....##"}, c, k); break;
    case 1: fillr(d, {cx - 4 * k, cy + 2 * k, cx + 2 * k, cy + 4 * k}, c); break;
    case 2: box(cx - 4, cy - 4, 9, 9); break;
    case 3: box(cx - 2, cy - 5, 6, 6); fillr(d, {cx - 4, cy - 2, cx + 2, cy + 4}, syscol[FACE]); box(cx - 4, cy - 2, 6, 6); break;
    case 4: pattern(d, cx - 3 * k, cy - 4 * k, {".####.", "##..##", "....##", "...##.", "..##..", "..##..", "......", "..##..", "..##.."}, c, k); break;
    case 10: case 11: case 12: case 13: arrow(d, cx, cy, std::max(2, n / 4), kind - 10, c); break;
    case 20: pattern(d, cx - 3 * k, cy - 3 * k, {"......#", ".....##", "#...###", "##.###.", "#####..", ".###...", "..#...."}, c, k); break;
    case 21: pattern(d, cx - 2 * k, cy - 2 * k, {".###.", "#####", "#####", "#####", ".###."}, c, k); break;
    }
}
static void emboss(DC* d, Rc r, int kind, u32 st) {
    int o = st & 0x200 ? 1 : 0;
    if (st & 0x100) { glyph_at(d, r, kind, o + 1, o + 1, syscol[HILITE]); glyph_at(d, r, kind, o, o, syscol[SHADOW]); }
    else glyph_at(d, r, kind, o, o, syscol[TEXT]);
}
static Rc button(DC* d, Rc r, u32 st) {
    Rc in = r;
    if (st & 0xc000) edge(d, in, 5, 0x80f | (st & 0xc000));
    else if (st & 0x200) edge(d, in, 0xa, 0x80f);
    else edge(d, in, 5, 0x180f);
    return in;
}
static void checker(DC* d, Rc r, u32 a, u32 b) {
    fillr(d, r, b); u32 v = d->raw(a);
    for (int y = r.t; y < r.b; y++) for (int x = r.l + ((r.l + y) & 1); x < r.r; x += 2) fill_raw(d, {x, y, x + 1, y + 1}, v);
}
static const char* radio[12] = {
    "....SSSS....", "..SSDDDDSS..", ".SDD....DDL.", ".SD......LH.", "SD........LH", "SD........LH",
    "SD........LH", "SD........LH", ".SD......LH.", ".SLL....LLH.", "..HHLLLLHH..", "....HHHH...."};
UAPI(DrawFrameControl, 4) {
    DCARG(d, 0, 0); if (!gok(a[1])) return 0;
    Rc r = d->devrc(getrc(a[1])), in = r; u32 st = a[3], k = st & 0xff;
    switch (a[2]) {
    case 1: in = button(d, r, st); emboss(d, r, std::min<u32>(k, 4), st); break;
    case 2: case 5:
        if (!(st & 0x800)) fillr(d, r, 0xffffff);
        glyph_at(d, r, k == 1 ? 20 : k == 2 ? 21 : k == 4 ? 12 : 13, 0, 0, 0); break;
    case 3:
        if (k == 8 || k == 0x10) {
            fillr(d, r, syscol[FACE]); int n = std::min(r.w(), r.h());
            for (int i = 1; i < n; i++) {
                int c = (i & 3) == 1 ? HILITE : (i & 3) == 0 ? FACE : SHADOW;
                for (int j = 0; j < i; j++) { int x = k == 8 ? r.r - 1 - j : r.l + j; px(d, x, r.b - i + j, syscol[c]); }
            }
            break;
        }
        in = button(d, r, st); emboss(d, r, 10 + (k == 5 ? 1 : k & 3), st); break;
    case 4:
        if (k & 0x10) {
            if (st & 0x200) { in = r; edge1(d, in, 15, FRAME, FRAME); edge1(d, in, 15, SHADOW, SHADOW); fillr(d, in, syscol[FACE]); }
            else { in = button(d, r, st); if (st & 0x400) checker(d, in, syscol[HILITE], syscol[FACE]); }
        } else if (k & 7) {
            int x0 = r.l + (r.w() - 12) / 2, y0 = r.t + (r.h() - 12) / 2;
            for (int y = 0; y < 12; y++) {
                std::string row = radio[y]; int f = row.find_first_not_of('.'), e = row.find_last_not_of('.');
                for (int x = 0; x < 12; x++) {
                    char c = row[x]; bool inside = x >= f && x <= e;
                    if (k == 2) { px(d, x0 + x, y0 + y, inside ? 0 : 0xffffff); continue; }
                    if (!inside) { if (k == 1) px(d, x0 + x, y0 + y, 0xffffff); continue; }
                    int ci = c == 'S' ? SHADOW : c == 'D' ? DARK : c == 'L' ? LIGHT : c == 'H' ? HILITE : (st & 0x300) ? FACE : WINDOW;
                    if ((st & 0xc000) && c != '.') ci = (x == f || x == e || y == 0 || y == 11 || (y == 1 && (x < 4 || x > 7)) || (y == 10 && (x < 4 || x > 7))) ? SHADOW : (st & 0x300) ? FACE : WINDOW;
                    px(d, x0 + x, y0 + y, syscol[ci]);
                }
            }
            if ((st & 0x400) && k != 2) pattern(d, x0 + 4, y0 + 4, {".##.", "####", "####", ".##."}, syscol[st & 0x100 ? SHADOW : TEXT]);
        } else {
            int n = std::min(r.w(), r.h());
            Rc b{r.l + (r.w() - n) / 2, r.t + (r.h() - n) / 2, 0, 0}; b.r = b.l + n; b.b = b.t + n;
            in = b; edge(d, in, 0xa, 15 | (st & 0xc000));
            bool dis = st & 0x100, three = (k & 8) && (st & 0x400);
            if (three && !dis) checker(d, in, syscol[HILITE], syscol[FACE]);
            else fillr(d, in, syscol[(st & 0x300) ? FACE : WINDOW]);
            if (st & 0x400) glyph_at(d, b, 20, 0, 0, syscol[dis || three ? SHADOW : 8]);
            in = b;
        }
        break;
    default: return 0;
    }
    if (st & 0x2000) putrc(a[1], d->logrc(in));
    return 1;
}

// ---------- icons ----------
struct Icon { Bitmap *mask = nullptr, *color = nullptr; int w = 0, h = 0; bool temp = false; };
static bool get_icon(u32 h, Icon& ic) {
    if (!icon_lookup(h, ic.mask, ic.color)) {
        if (!h || !have("GetIconInfo")) return false;
        u32 p = scratch();
        if (!U("GetIconInfo", {h, p})) return false;
        ic.mask = as<Bitmap>(r32(p + 12)); ic.color = as<Bitmap>(r32(p + 16)); ic.temp = true;
        if (!ic.mask) return false;
    }
    ic.w = ic.color ? ic.color->w : ic.mask->w; ic.h = ic.color ? ic.color->h : ic.mask->h / 2;
    return true;
}
static void put_icon(Icon& ic) { if (ic.temp) { if (ic.mask) obj_del(ic.mask->Obj::h); if (ic.color) obj_del(ic.color->Obj::h); } }
static void icon_blt(DC* d, Rc r, Surf* s, int sy, int sh, u32 rop, u32 c0, u32 c1) {
    Blt b; b.d = d; b.x = r.l; b.y = r.t; b.w = r.w(); b.h = r.h(); b.s = s; b.sy = sy; b.sw = s->w; b.sh = sh; b.rop = rop;
    Xlate x; xlate_init(x, s, d->surf());
    if (s->bpp == 1) { x.ident = false; x.table = true; x.t[0] = c0; x.t[1] = c1; }
    b.xl = &x; blit(b);
}
static bool draw_icon(DC* d, int x, int y, u32 h, int w, int hh, Brush* bg, u32 fl, int mode = 0, Brush* mono = nullptr) {
    Icon ic;
    if (!get_icon(h, ic)) return false;
    if (!w) w = fl & 8 ? 32 : ic.w;
    if (!hh) hh = fl & 8 ? 32 : ic.h;
    Pt p = d->dev(x, y); Rc r{p.x, p.y, p.x + w, p.y + hh};
    Surf* s = d->surf(); u32 all = s->allbits();
    int st = d->stretch; d->stretch = 3;
    if (bg) pat_rect(d, r, bg);
    if (mode) {
        // Silhouette: opaque pixels in a single color.
        u32 c = d->raw(mode == 2 ? syscol[SHADOW] : mono ? mono->color : d->fg), hi = d->raw(syscol[HILITE]);
        const Rgn& cl = d->clipr();
        for (int pass = mode == 2 ? 0 : 1; pass < 2; pass++)
            for (int j = 0; j < hh; j++) for (int i = 0; i < w; i++) {
                int sx = i * ic.w / w, sy = j * ic.h / hh;
                if (ic.mask->get(sx, sy)) continue;
                int X = r.l + i + d->ox + !pass, Y = r.t + j + d->oy + !pass;
                if (cl.has(X, Y)) s->put(X, Y, pass ? c : hi);
            }
        d->touched();
    } else {
        Surf* img = ic.color ? (Surf*)ic.color : (Surf*)ic.mask; int iy = ic.color ? 0 : ic.h;
        u32 k0 = d->raw(d->fg), k1 = d->raw(d->bg);
        if ((fl & 3) == 3 || !(fl & 3)) { icon_blt(d, r, ic.mask, 0, ic.h, 0x88, 0, all); icon_blt(d, r, img, iy, ic.h, 0x66, 0, all); }
        else if (fl & 1) icon_blt(d, r, ic.mask, 0, ic.h, 0xcc, k0, k1);
        else icon_blt(d, r, img, iy, ic.h, 0xcc, k0, k1);
    }
    d->stretch = st; put_icon(ic); return true;
}
UAPI(DrawIcon, 4) { DCARG(d, 0, 0); return draw_icon(d, a.i(1), a.i(2), a[3], 32, 32, nullptr, 3); }
UAPI(DrawIconEx, 9) { DCARG(d, 0, 0); return draw_icon(d, a.i(1), a.i(2), a[3], a.i(4), a.i(5), a[7] ? brush_get(a[7]) : nullptr, a[8]); }

// ---------- DrawState / GrayString ----------
static u32 draw_state(const Args& a, bool wide) {
    DCARG(d, 0, 0);
    u32 fl = a[9], type = fl & 15, lp = a[3], wp = a[4]; int x = a.i(5), y = a.i(6), w = a.i(7), h = a.i(8);
    Brush* br = a[1] ? brush_get(a[1]) : nullptr;
    int mode = fl & 0x20 ? 2 : fl & 0x80 ? 1 : 0;
    if (type == 1 || type == 2) {
        auto s = wide ? wide_g(lp, wp ? (int)wp : -1) : widen_g(lp, wp ? (int)wp : -1, d);
        RFont* f = dc_font(d); const Metrics& m = font_metrics(f);
        if (!w) w = text_width(d, f, (const u16*)s.data(), s.size());
        if (!h) h = m.height;
        if (fl & 0x8000) x -= w;
        u32 tf = 0x100 | 0x20 | (type == 1 ? 0x800 : 0) | (fl & 0x200 ? 0x100000 : 0) | (fl & 0x400 ? 0x200000 : 0);
        u32 fg = d->fg; int bk = d->bkmode; d->bkmode = 1;
        Rc r{x, y, x + w, y + h};
        if (mode == 2) { Rc q = offs(r, 1, 1); d->fg = syscol[HILITE]; draw_text(d, s, q, tf); d->fg = syscol[SHADOW]; }
        else if (mode == 1 && br) d->fg = br->color;
        draw_text(d, s, r, tf);
        d->fg = fg; d->bkmode = bk; return 1;
    }
    if (type == 3) return draw_icon(d, x, y, lp, w, h, nullptr, 3, mode, br);
    if (type == 4) {
        Bitmap* b = as<Bitmap>(lp); if (!b) return 0;
        if (!w) w = b->w;
        if (!h) h = b->h;
        Pt p = d->dev(x, y);
        if (!mode) { Blt t; t.d = d; t.x = p.x; t.y = p.y; t.w = w; t.h = h; t.s = b; t.sw = b->w; t.sh = b->h; return blit(t); }
        u32 bgc = b->rgb(b->get(0, 0)); const Rgn& cl = d->clipr(); Surf* s = d->surf();
        u32 c = d->raw(mode == 2 ? syscol[SHADOW] : br ? br->color : d->fg), hi = d->raw(syscol[HILITE]);
        for (int pass = mode == 2 ? 0 : 1; pass < 2; pass++)
            for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
                u32 v = b->get(i * b->w / w, j * b->h / h);
                if (b->mono ? v != 0 : b->rgb(v) == bgc) continue;
                int X = p.x + i + d->ox + !pass, Y = p.y + j + d->oy + !pass;
                if (cl.has(X, Y)) s->put(X, Y, pass ? c : hi);
            }
        d->touched(); return 1;
    }
    if (type == 0 && a[2]) return guest_call(a[2], {a[0], lp, wp, (u32)w, (u32)h});
    return 0;
}
UAPI(DrawStateA, 10) { return draw_state(a, false); }
UAPI(DrawStateW, 10) { return draw_state(a, true); }
UAPI(GrayStringA, 9) {
    DCARG(d, 0, 0);
    if (a[2]) return guest_call(a[2], {a[0], a[3], a[4]});
    auto s = widen_g(a[3], a.i(4) > 0 ? a.i(4) : -1, d);
    Brush* b = a[1] ? brush_get(a[1]) : nullptr;
    TextOpts o; o.usecolor = true; o.color = b ? b->color : syscol[GRAY]; o.nobg = true; o.noalign = true;
    text_out(d, d->dx(a.i(5)), d->dy(a.i(6)), (const u16*)s.data(), s.size(), o); return 1;
}
UAPI(DrawCaption, 4) {
    DCARG(d, 0, 0); if (!gok(a[2])) return 0;
    Rc lr = getrc(a[2]), r = d->devrc(lr); bool act = a[3] & 1;
    u32 c0 = syscol[act ? 2 : 3], c1 = syscol[act ? 27 : 28];
    if (a[3] & 0x10) for (int x = r.l; x < r.r; x++) {
        u32 c = 0; for (int s = 0; s < 24; s += 8) c |= (u32)((int)((c0 >> s) & 255) + ((int)((c1 >> s) & 255) - (int)((c0 >> s) & 255)) * (x - r.l) / r.w()) << s;
        fillr(d, {x, r.t, x + 1, r.b}, c);
    } else fillr(d, r, c0);
    if (a[3] & 8) {
        u32 p = scratch(); int n = U("GetWindowTextA", {a[0], p, 256});
        if (n > 0) {
            DCState sv = *d; d->font = as<Font>(g_stock[13]); d->fg = syscol[act ? 9 : 19]; d->bkmode = 1;
            Rc t{lr.l + 3, lr.t, lr.r, lr.b}; draw_text(d, widen_g(p, std::min(n, 255)), t, 0x20 | 4 | 0x800 | 0x8000);
            (DCState&)*d = sv;
        }
    }
    return 1;
}
UAPI(ScrollDC, 7) {
    DCARG(d, 0, 0); int dx = a.i(1), dy = a.i(2);
    Rc b = d->bounds(), src = gok(a[3]) ? isect(d->devrc(getrc(a[3])), b) : b, cl = gok(a[4]) ? isect(d->devrc(getrc(a[4])), b) : b;
    Rc dst = isect(offs(src, dx, dy), cl);
    if (!dst.empty()) { Blt t; t.d = d; t.x = dst.l; t.y = dst.t; t.w = t.sw = dst.w(); t.h = t.sh = dst.h(); t.s = d->surf(); t.sx = dst.l - dx + d->ox; t.sy = dst.t - dy + d->oy; blit(t); }
    Rgn u = combine(combine(Rgn(src), Rgn(cl), R_AND), Rgn(dst), R_DIFF);
    if (Region* r = as<Region>(a[5])) r->r = u;
    putrc(a[6], u.box); return 1;
}

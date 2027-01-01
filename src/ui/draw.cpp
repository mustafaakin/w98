// Classic Windows 98 drawing helpers, non-client area and scroll bars.
#include "uiint.h"

namespace ui {

u32 syscolor(int i) { return callapi("user32.dll", "GetSysColor", {(u32)i}); }
u32 sysbrush(int i) { return callapi("user32.dll", "GetSysColorBrush", {(u32)i}, i + 1); }

u32 brush_color(u32 br, u32 def) {
    if (!br) return def;
    if (br <= 31) return syscolor(br - 1);
    if (br == G("GetStockObject", {5}, 0xffffffff) || G("GetObjectType", {br}) != 2) return def;
    return gdi_brush_color(br) & 0xffffff;
}
void fill_brush(u32 dc, const Rc& r, u32 br, u32 def) {
    if (r.empty()) return;
    if (br) { GBuf b(16); putrc(b, r); if (callapi("user32.dll", "FillRect", {dc, b, br})) return; }
    gdi_fill(dc, r.l, r.t, r.r, r.b, def);
}
u32 make_font(int px, bool bold, const std::string& face) {
    static std::map<std::string, u32> cache;
    std::string k = face + "/" + std::to_string(px) + (bold ? "b" : "");
    auto it = cache.find(k); if (it != cache.end()) return it->second;
    return cache[k] = gdi_make_font(-px, bold, face);
}
u32 def_font() { static u32 f = make_font(11, false, "MS Sans Serif"); return f; }
u32 bold_font() { static u32 f = make_font(11, true, "MS Sans Serif"); return f; }

Colors ctl_colors(u32 h, u32 dc, u32 msg) {
    bool white = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX;
    Colors c{syscolor(COLOR_WINDOWTEXT), syscolor(white ? COLOR_WINDOW : COLOR_BTNFACE), 0};
    Win* w = W(h); if (!w) return c;
    G("SetTextColor", {dc, c.fg}); G("SetBkColor", {dc, c.bg});
    u32 to = w->child() ? w->parent : h;
    u32 br = send(to, msg, dc, h);
    if (!br) br = defproc(h, msg, dc, h);
    c.brush = br;
    if (hasG("GetTextColor")) { u32 t = G("GetTextColor", {dc}, 0xffffffff); if (t != 0xffffffff) c.fg = t & 0xffffff; }
    c.bg = brush_color(br, c.bg);
    return c;
}

// ---------- primitives ----------
void Gfx::frame(const Rc& r, u32 c) const { bevel(r, c, c); }
void Gfx::bevel(const Rc& r, u32 tl, u32 br) const {
    if (r.empty()) return;
    fill(r.l, r.t, r.r - 1, r.t + 1, tl); fill(r.l, r.t, r.l + 1, r.b - 1, tl);
    fill(r.l, r.b - 1, r.r, r.b, br); fill(r.r - 1, r.t, r.r, r.b, br);
}
static void sides(const Gfx& g, const Rc& r, u32 tl, u32 br, u32 f) {
    if (f & BF_TOP) g.fill(r.l, r.t, r.r, r.t + 1, tl);
    if (f & BF_LEFT) g.fill(r.l, r.t, r.l + 1, r.b, tl);
    if (f & BF_BOTTOM) g.fill(r.l, r.b - 1, r.r, r.b, br);
    if (f & BF_RIGHT) g.fill(r.r - 1, r.t, r.r, r.b, br);
}
static Rc shrink(Rc r, u32 f) {
    if (f & BF_LEFT) r.l++; if (f & BF_TOP) r.t++; if (f & BF_RIGHT) r.r--; if (f & BF_BOTTOM) r.b--; return r;
}
void Gfx::edge(const Rc& r0, u32 type, u32 f) const {
    Rc r = r0;
    u32 hi = syscolor(COLOR_BTNHIGHLIGHT), li = syscolor(COLOR_3DLIGHT), sh = syscolor(COLOR_BTNSHADOW), dk = syscolor(COLOR_3DDKSHADOW), face = syscolor(COLOR_BTNFACE);
    bool soft = f & BF_SOFT, flat = f & (BF_FLAT | BF_MONO);
    if (type & BDR_OUTER) {
        u32 tl, br;
        if (flat) tl = br = (f & BF_MONO) ? 0 : sh;
        else if (type & BDR_RAISEDOUTER) { tl = soft ? hi : li; br = dk; }
        else { tl = soft ? dk : sh; br = hi; }
        sides(*this, r, tl, br, f); r = shrink(r, f);
    }
    if (type & BDR_INNER) {
        u32 tl, br;
        if (flat) tl = br = face;
        else if (type & BDR_RAISEDINNER) { tl = soft ? li : hi; br = sh; }
        else { tl = soft ? sh : dk; br = li; }
        sides(*this, r, tl, br, f); r = shrink(r, f);
    }
    if (f & BF_MIDDLE) fill(r, face);
}
void Gfx::focus(const Rc& r) const {
    for (int x = r.l; x < r.r; x++) { if (!((x + r.t) & 1)) fill(x, r.t, x + 1, r.t + 1, 0); if (!((x + r.b - 1) & 1)) fill(x, r.b - 1, x + 1, r.b, 0); }
    for (int y = r.t + 1; y < r.b - 1; y++) { if (!((y + r.l) & 1)) fill(r.l, y, r.l + 1, y + 1, 0); if (!((y + r.r - 1) & 1)) fill(r.r - 1, y, r.r, y + 1, 0); }
}
void Gfx::line(int x0, int y0, int x1, int y1, u32 c) const {
    if (y0 == y1) { fill(std::min(x0, x1), y0, std::max(x0, x1) + 1, y0 + 1, c); return; }
    if (x0 == x1) { fill(x0, std::min(y0, y1), x0 + 1, std::max(y0, y1) + 1, c); return; }
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int n = 0; n < 4096; n++) {
        fill(x0, y0, x0 + 1, y0 + 1, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
int Gfx::tw(const std::string& s) const { if (s.empty()) return 0; int a = 0, b = 0; gdi_text_size(dc, s, a, b, font ? font : def_font()); return a; }
int Gfx::th() const { int a = 0, b = 0; gdi_text_size(dc, "Ag", a, b, font ? font : def_font()); return b > 0 ? b : 13; }
void Gfx::arrow(int cx, int cy, int dir, u32 c, int n) const {
    for (int i = 0; i < n; i++) {
        int k = n - 1 - i, o = i - n / 2;
        switch (dir) {
        case 0: fill(cx - i, cy + o, cx + i + 1, cy + o + 1, c); break;
        case 1: fill(cx - k, cy + o, cx + k + 1, cy + o + 1, c); break;
        case 2: fill(cx + o, cy - i, cx + o + 1, cy + i + 1, c); break;
        case 3: fill(cx + o, cy - k, cx + o + 1, cy + k + 1, c); break;
        }
    }
}
void Gfx::button(const Rc& r0, bool pressed, bool def) const {
    Rc r = r0;
    if (def) { frame(r, syscolor(COLOR_WINDOWFRAME)); r = r.inf(-1, -1); }
    fill(r, syscolor(COLOR_BTNFACE));
    if (pressed) frame(r, syscolor(COLOR_BTNSHADOW));
    else edge(r, EDGE_RAISED, BF_RECT | BF_SOFT);
}
static void glyph(const Gfx& g, int x, int y, const char* const* rows, int n, u32 c) {
    for (int j = 0; j < n; j++) for (int i = 0; rows[j][i]; i++) {
        if (rows[j][i] != '#') continue;
        int s = i; while (rows[j][i + 1] == '#') i++;
        g.fill(x + s, y + j, x + i + 1, y + j + 1, c);
    }
}
static const char* const g_check[] = {"......#", ".....##", "#...###", "##.###.", "#####..", ".###...", "..#...."};
static const char* const g_close[] = {"##....##", ".##..##.", "..####..", "...##...", "..####..", ".##..##.", "##....##"};
void Gfx::check(int x, int y, int state, bool radio, bool dis, bool pressed) const {
    u32 sh = syscolor(COLOR_BTNSHADOW), hi = syscolor(COLOR_BTNHIGHLIGHT), dk = syscolor(COLOR_3DDKSHADOW), li = syscolor(COLOR_3DLIGHT);
    u32 bg = (dis || pressed || state == 2) ? syscolor(COLOR_BTNFACE) : syscolor(COLOR_WINDOW);
    u32 fg = (dis || state == 2) ? sh : syscolor(COLOR_WINDOWTEXT);
    if (!radio) {
        Rc r = xywh(x, y, 13, 13);
        edge(r, EDGE_SUNKEN); fill(r.inf(-2, -2), bg);
        if (state) glyph(*this, x + 3, y + 3, g_check, 7, fg);
        return;
    }
    static const char* const rad[] = {
        "....ssss....", "..ssddddss..", ".sddwwwwddh.", ".sdwwwwwwlh.", "sdwwwwwwwwlh", "sdwwwwwwwwlh",
        "sdwwwwwwwwlh", "sdwwwwwwwwlh", ".sdwwwwwwlh.", ".hllwwwwllh.", "..hhllllhh..", "....hhhh...."};
    for (int j = 0; j < 12; j++) for (int i = 0; i < 12; i++) {
        char ch = rad[j][i]; if (ch == '.') continue;
        u32 c = ch == 's' ? sh : ch == 'd' ? dk : ch == 'h' ? hi : ch == 'l' ? li : bg;
        if (state && ch == 'w' && j >= 4 && j < 8 && i >= 4 && i < 8 && !((j == 4 || j == 7) && (i == 4 || i == 7))) c = fg;
        fill(x + i, y + j, x + i + 1, y + j + 1, c);
    }
}

// ---------- text layout ----------
std::string strip_amp(const std::string& s, int* idx) {
    std::string o; if (idx) *idx = -1;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&') { if (++i >= s.size()) break; if (s[i] != '&' && idx) *idx = o.size(); }
        o += s[i];
    }
    return o;
}
char mnemonic(const std::string& s) { int i; std::string o = strip_amp(s, &i); return i >= 0 ? tolower((u8)o[i]) : 0; }

int draw_text_calc(const Gfx& g, const std::string& src, Rc& r, u32 fmt, u32 c) {
    int amp = -1;
    std::string s = (fmt & DT_NOPREFIX) ? src : strip_amp(src, &amp);
    if (fmt & DT_EXPANDTABS) { std::string o; for (size_t i = 0; i < s.size(); i++) { if (s[i] == '\t') o.append(8 - o.size() % 8, ' '); else o += s[i]; } s = o; amp = -1; }
    int lh = g.th();
    struct L { size_t a, n; };
    std::vector<L> lines;
    if (fmt & DT_SINGLELINE) lines.push_back({0, s.size()});
    else {
        size_t i = 0;
        for (;;) {
            size_t e = s.find_first_of("\r\n", i); if (e == s.npos) e = s.size();
            if ((fmt & DT_WORDBREAK) && r.w() > 0) {
                while (i < e) {
                    if (g.tw(s.substr(i, e - i)) <= r.w()) break;
                    size_t lo = i + 1, hi = e;
                    while (lo < hi) { size_t mid = (lo + hi + 1) / 2; if (g.tw(s.substr(i, mid - i)) <= r.w()) lo = mid; else hi = mid - 1; }
                    size_t cut = lo;
                    if (cut < e && s[cut] != ' ') { size_t sp = s.rfind(' ', cut); if (sp != s.npos && sp > i) cut = sp; else if (!(fmt & DT_EDITCONTROL)) { size_t n2 = s.find(' ', cut); cut = n2 == s.npos || n2 > e ? e : n2; } }
                    lines.push_back({i, cut - i}); i = cut; while (i < e && s[i] == ' ') i++;
                }
            }
            lines.push_back({i, e - i});
            if (e >= s.size()) break;
            i = e + 1; if (s[e] == '\r' && i < s.size() && s[i] == '\n') i++;
            if (i >= s.size()) break;
        }
    }
    int total = lh * lines.size();
    if (fmt & DT_CALCRECT) {
        int mw = 0; for (auto& l : lines) mw = std::max(mw, g.tw(s.substr(l.a, l.n)));
        r.r = r.l + mw; r.b = r.t + total; return total;
    }
    int y = r.t;
    if (fmt & DT_SINGLELINE) { if (fmt & DT_VCENTER) y = r.t + (r.h() - lh) / 2; else if (fmt & DT_BOTTOM) y = r.b - lh; }
    for (auto& l : lines) {
        if (!(fmt & DT_NOCLIP) && y >= r.b && y > r.t) break;
        std::string t = s.substr(l.a, l.n);
        int w = g.tw(t);
        if ((fmt & (DT_END_ELLIPSIS | DT_PATH_ELLIPSIS | DT_WORD_ELLIPSIS)) && w > r.w() && r.w() > 0) {
            while (!t.empty() && g.tw(t + "...") > r.w()) t.pop_back();
            t += "..."; w = g.tw(t);
        }
        int x = (fmt & DT_CENTER) ? r.l + (r.w() - w) / 2 : (fmt & DT_RIGHT) ? r.r - w : r.l;
        g.text(x, y, t, c);
        if (amp >= (int)l.a && amp < (int)(l.a + l.n) && !(fmt & DT_HIDEPREFIX)) {
            int ux = x + g.tw(s.substr(l.a, amp - l.a)), uw = g.tw(s.substr(amp, 1));
            g.fill(ux, y + lh - 1, ux + uw, y + lh, c);
        }
        y += lh;
    }
    return y - r.t;
}
int Gfx::draw(const std::string& s, Rc r, u32 fmt, u32 c) const { return draw_text_calc(*this, s, r, fmt, c); }

// ---------- DCs ----------
u32 win_dc(u32 h) {
    Rc r = screen_client(h);
    u32 dc = gdi_window_dc(h, r.l, r.t, std::max(0, r.w()), std::max(0, r.h()));
    return dc;
}
u32 measure_dc() { static u32 dc = G("CreateCompatibleDC", {0}); return dc; }
void win_dc_release(u32 dc) { gdi_window_release(dc); desk_touch(); }
Gfx begin_paint(u32 h, u32 wp) {
    Gfx g; Win* w = W(h);
    if (wp) g.dc = wp; else { g.dc = win_dc(h); g.own = true; }
    if (w) { g.font = w->font ? w->font : def_font(); g.w = w->cw(); g.h = w->ch(); w->paint = false; }
    G("SelectObject", {g.dc, g.font});
    G("SetBkMode", {g.dc, 1});
    return g;
}
void end_paint(u32, Gfx& g) { if (g.own) win_dc_release(g.dc); g.own = false; }

void draw_item(u32 h, u32 type, u32 item, u32 action, u32 state, u32 dc, const Rc& r, u32 data, u32 to) {
    Win* w = W(h); if (!w) return;
    u32 saved = G("SaveDC", {dc});
    G("SelectObject", {dc, w->font ? w->font : def_font()});
    GBuf b({type, type == ODT_MENU ? 0 : w->id, item, action, state, h, dc, (u32)r.l, (u32)r.t, (u32)r.r, (u32)r.b, data});
    send(to ? to : w->parent, WM_DRAWITEM, type == ODT_MENU ? 0 : w->id, b);
    if (saved) G("RestoreDC", {dc, saved});
}
void blit(u32 dc, int x, int y, int w, int h, u32 bmp, int sx, int sy, int sw, int sh) {
    if (w <= 0 || h <= 0 || !bmp) return;
    if (sw < 0) sw = w; if (sh < 0) sh = h;
    u32 m = G("CreateCompatibleDC", {dc});
    if (!m) { gdi_blit_bitmap(dc, x - sx, y - sy, bmp); return; }
    u32 o = G("SelectObject", {m, bmp});
    if (sw == w && sh == h) G("BitBlt", {dc, (u32)x, (u32)y, (u32)w, (u32)h, m, (u32)sx, (u32)sy, 0xcc0020});
    else G("StretchBlt", {dc, (u32)x, (u32)y, (u32)w, (u32)h, m, (u32)sx, (u32)sy, (u32)sw, (u32)sh, 0xcc0020});
    G("SelectObject", {m, o}); G("DeleteDC", {m});
}

void draw_frame_control(const Gfx& g, Rc r, u32 type, u32 st) {
    bool dis = st & DFCS_INACTIVE, pushed = st & DFCS_PUSHED;
    u32 fg = dis ? syscolor(COLOR_BTNSHADOW) : syscolor(COLOR_BTNTEXT);
    int cx = (r.l + r.r) / 2 + pushed, cy = (r.t + r.b) / 2 + pushed;
    auto btn = [&] { g.fill(r, syscolor(COLOR_BTNFACE)); if (pushed) g.frame(r, syscolor(COLOR_BTNSHADOW)); else g.edge(r, EDGE_RAISED, BF_RECT | BF_SOFT); };
    switch (type) {
    case DFC_CAPTION:
        btn();
        switch (st & 0xff) {
        case DFCS_CAPTIONCLOSE: glyph(g, cx - 4, cy - 3, g_close, 7, fg); break;
        case DFCS_CAPTIONMIN: g.fill(cx - 4, cy + 2, cx + 2, cy + 4, fg); break;
        case DFCS_CAPTIONMAX: g.frame({cx - 5, cy - 5, cx + 4, cy + 4}, fg); g.fill(cx - 5, cy - 4, cx + 4, cy - 3, fg); break;
        case DFCS_CAPTIONRESTORE: g.frame({cx - 2, cy - 5, cx + 4, cy}, fg); g.fill(cx - 4, cy - 2, cx + 2, cy + 3, syscolor(COLOR_BTNFACE)); g.frame({cx - 4, cy - 2, cx + 2, cy + 3}, fg); break;
        case DFCS_CAPTIONHELP: g.draw("?", r, DT_CENTER | DT_VCENTER | DT_SINGLELINE, fg); break;
        }
        break;
    case DFC_MENU: case DFC_POPUPMENU:
        if ((st & 0xff) == DFCS_MENUCHECK) glyph(g, cx - 3, cy - 3, g_check, 7, fg);
        else if ((st & 0xff) == DFCS_MENUBULLET) { g.fill(cx - 1, cy - 2, cx + 2, cy + 3, fg); g.fill(cx - 2, cy - 1, cx + 3, cy + 2, fg); }
        else g.arrow(cx, cy, 3, fg);
        break;
    case DFC_SCROLL: {
        u32 k = st & 0xff;
        if (k == DFCS_SCROLLSIZEGRIP || k == DFCS_SCROLLSIZEGRIPRIGHT) {
            g.fill(r, syscolor(COLOR_BTNFACE));
            for (int i = 2; i < std::min(r.w(), 14); i += 4) { g.line(r.r - 1 - i, r.b - 1, r.r - 1, r.b - 1 - i, syscolor(COLOR_BTNHIGHLIGHT)); g.line(r.r - i, r.b - 1, r.r - 1, r.b - i, syscolor(COLOR_BTNSHADOW)); }
            break;
        }
        btn(); g.arrow(cx, cy, k == DFCS_SCROLLCOMBOBOX ? 1 : k & 3, fg, std::clamp(std::min(r.w(), r.h()) / 4, 2, 5));
        break;
    }
    case DFC_BUTTON: {
        u32 k = st & 0xff;
        if (k & DFCS_BUTTONPUSH) { btn(); break; }
        g.check(r.l + (r.w() - 13) / 2, r.t + (r.h() - 13) / 2, (st & DFCS_CHECKED) ? ((k & DFCS_BUTTON3STATE) ? 2 : 1) : 0, k & 7, dis, pushed);
        break;
    }
    }
}
void draw_caption(const Gfx& g, Rc r, const std::string& t, bool active, u32 icon, u32 flags) {
    u32 c0 = syscolor(active ? COLOR_ACTIVECAPTION : COLOR_INACTIVECAPTION), c1 = syscolor(active ? COLOR_GRADIENTACTIVECAPTION : COLOR_GRADIENTINACTIVECAPTION);
    if (flags & DC_GRADIENT) {
        int n = std::max(1, std::min(48, r.w() / 4));
        for (int i = 0; i < n; i++) {
            u32 c = 0; for (int s = 0; s < 24; s += 8) c |= ((((c0 >> s) & 255) * (n - i) + ((c1 >> s) & 255) * i) / n) << s;
            g.fill(r.l + r.w() * i / n, r.t, r.l + r.w() * (i + 1) / n, r.b, c);
        }
    } else g.fill(r, c0);
    int x = r.l + 3;
    if ((flags & DC_ICON) && icon) { draw_icon(g.dc, r.l + 2, r.t + (r.h() - 16) / 2, icon, 16, 16); x = r.l + 21; }
    if (flags & DC_TEXT) { Gfx b = g; b.font = bold_font(); b.draw(t, {x, r.t, r.r - 2, r.b}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, syscolor(active ? COLOR_CAPTIONTEXT : COLOR_INACTIVECAPTIONTEXT)); }
}

// ---------- scroll bars ----------
Scroll* scroll_of(u32 h, int bar) { Win* w = W(h); return w && bar >= 0 && bar < 3 ? &w->sb[bar] : nullptr; }
static int sb_max(const Scroll& s) { return std::max(s.lo, s.hi - std::max(s.page - 1, 0)); }
struct SbGeo { int len, btn, t0, t1; };
static SbGeo sb_geo(const Rc& r, const Scroll& s, bool vert) {
    SbGeo g; g.len = vert ? r.h() : r.w(); g.btn = std::min(vert ? r.w() : r.h(), g.len / 2);
    int track = g.len - 2 * g.btn, range = s.hi - s.lo + 1;
    int th = s.page > 0 && range > 0 ? std::max(8, muldiv(track, s.page, range)) : g.btn;
    th = std::min(th, std::max(track, 0));
    int span = sb_max(s) - s.lo;
    g.t0 = g.btn + (span > 0 ? muldiv(track - th, std::clamp(s.pos, s.lo, sb_max(s)) - s.lo, span) : 0); g.t1 = g.t0 + th;
    return g;
}
void draw_scroll(const Gfx& g, const Rc& r, const Scroll& s, bool vert, bool dis) {
    if (r.empty()) return;
    SbGeo q = sb_geo(r, s, vert);
    auto seg = [&](int a, int b) { return vert ? Rc{r.l, r.t + a, r.r, r.t + b} : Rc{r.l + a, r.t, r.l + b, r.b}; };
    g.fill(seg(q.btn, q.len - q.btn), 0xe0e0e0);
    dis = dis || (s.flags & 3) == 3;
    draw_frame_control(g, seg(0, q.btn), DFC_SCROLL, (vert ? DFCS_SCROLLUP : DFCS_SCROLLLEFT) | (dis ? DFCS_INACTIVE : 0));
    draw_frame_control(g, seg(q.len - q.btn, q.len), DFC_SCROLL, (vert ? DFCS_SCROLLDOWN : DFCS_SCROLLRIGHT) | (dis ? DFCS_INACTIVE : 0));
    if (!dis && q.t1 - q.t0 >= 6) g.edge(seg(q.t0, q.t1), EDGE_RAISED, BF_RECT | BF_MIDDLE);
}
static void sb_redraw(u32 h, int bar) { if (!g_ui || !visible(h)) return; if (bar == SB_CTL) invalidate(h); else nc_paint(h); }
void track_scroll(u32 h, int bar, const Rc& scr, bool vert, int x, int y) {
    Win* w = W(h); if (!w) return;
    Scroll* s = &w->sb[bar];
    u32 to = bar == SB_CTL ? w->parent : h, msg = vert ? WM_VSCROLL : WM_HSCROLL, lp = bar == SB_CTL ? h : 0;
    SbGeo q = sb_geo(scr, *s, vert);
    int p = vert ? y - scr.t : x - scr.l;
    auto emit = [&](u32 code, int pos) { send(to, msg, mklong(code, pos), lp); };
    if (p >= q.t0 && p < q.t1) {
        int grab = p - q.t0, span = sb_max(*s) - s->lo, track = q.len - 2 * q.btn - (q.t1 - q.t0);
        s->track = s->pos;
        Msg m;
        while (W(h) && get_msg(m)) {
            if (m.msg == WM_MOUSEMOVE || m.msg == WM_NCMOUSEMOVE) {
                int np = (vert ? g_my - scr.t : g_mx - scr.l) - grab - q.btn;
                int v = s->lo + (track > 0 ? muldiv(std::clamp(np, 0, track), span, track) : 0);
                if (v != s->track) { s->track = v; emit(SB_THUMBTRACK, v); }
                continue;
            }
            if (m.msg == WM_LBUTTONUP || m.msg == WM_NCLBUTTONUP) break;
            if ((m.msg >= WM_MOUSEFIRST && m.msg <= WM_MOUSELAST) || is_key_msg(m.msg)) continue;
            dispatch(m);
        }
        if (!W(h)) return;
        emit(SB_THUMBPOSITION, s->track);
    } else {
        u32 code = p < q.btn ? SB_LINEUP : p >= q.len - q.btn ? SB_LINEDOWN : p < q.t0 ? SB_PAGEUP : SB_PAGEDOWN;
        emit(code, 0);
        u32 next = now_ms() + 350;
        while (W(h) && keydown(VK_LBUTTON)) {
            Msg m;
            if (peek_msg(m, 0, 0, 0, true)) {
                if (m.msg == WM_QUIT) { post(0, WM_QUIT, m.wp, 0); break; }
                if (m.msg == WM_LBUTTONUP || m.msg == WM_NCLBUTTONUP) break;
                if (m.msg < WM_MOUSEFIRST || m.msg > WM_MOUSELAST) dispatch(m);
                continue;
            }
            if ((s32)(now_ms() - next) >= 0) {
                q = sb_geo(scr, *s, vert); p = vert ? g_my - scr.t : g_mx - scr.l;
                if (code < SB_PAGEUP || (code == SB_PAGEUP && p < q.t0) || (code == SB_PAGEDOWN && p >= q.t1)) emit(code, 0);
                next = now_ms() + 50;
            }
            wait_msg(20);
        }
    }
    if (W(h)) emit(SB_ENDSCROLL, 0);
}
static void sb_show(u32 h, int bar, bool on) {
    Win* w = W(h); if (!w) return;
    if (bar == SB_CTL) { show(h, on ? SW_SHOW : SW_HIDE); return; }
    u32 bits = bar == SB_HORZ ? WS_HSCROLL : bar == SB_VERT ? WS_VSCROLL : (WS_HSCROLL | WS_VSCROLL);
    u32 ns = on ? (w->style | bits) : (w->style & ~bits);
    if (ns == w->style) return;
    w->style = ns;
    setpos(h, 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
static int sb_set(u32 h, int bar, u32 mask, int lo, int hi, int page, int pos, bool redraw) {
    Scroll* s = scroll_of(h, bar); if (!s) return 0;
    Scroll old = *s; s->set = true;
    if (mask & SIF_PAGE) s->page = std::max(page, 0);
    if (mask & SIF_RANGE) { if (lo > hi || (u32)(hi - lo) >= 0x7fffffff) lo = hi = 0; s->lo = lo; s->hi = hi; }
    s->page = std::min(s->page, s->hi - s->lo + 1);
    if (mask & SIF_POS) s->pos = pos;
    s->pos = std::clamp(s->pos, s->lo, sb_max(*s));
    int res = s->pos;
    if (bar != SB_CTL && (mask & (SIF_RANGE | SIF_PAGE))) {
        bool hide = s->lo >= sb_max(*s);
        if (hide && (mask & SIF_DISABLENOSCROLL)) s->flags = 3;
        else { s->flags = 0; sb_show(h, bar, !hide); }
    } else if (bar == SB_CTL && (mask & (SIF_RANGE | SIF_PAGE)) && (mask & SIF_DISABLENOSCROLL)) s->flags = s->lo >= sb_max(*s) ? 3 : 0;
    if (redraw && W(h) && (old.pos != s->pos || old.lo != s->lo || old.hi != s->hi || old.page != s->page)) sb_redraw(h, bar);
    return res;
}
void set_scroll(u32 h, int bar, int lo, int hi, int page, int pos) { sb_set(h, bar, SIF_RANGE | SIF_PAGE | SIF_POS, lo, hi, page, pos, true); }
U(SetScrollInfo, 4) { u32 p = a[2]; if (!okp(p)) return 0; return sb_set(a[0], a[1], r32(p + 4), r32(p + 8), r32(p + 12), r32(p + 16), r32(p + 20), a[3]); }
U(GetScrollInfo, 3) {
    Scroll* s = scroll_of(a[0], a[1]); u32 p = a[2]; if (!s || !okp(p)) return 0;
    u32 m = r32(p + 4);
    if (m & SIF_RANGE) { w32(p + 8, s->lo); w32(p + 12, s->hi); }
    if (m & SIF_PAGE) w32(p + 16, s->page);
    if (m & SIF_POS) w32(p + 20, s->pos);
    if (m & SIF_TRACKPOS) w32(p + 24, s->track);
    return 1;
}
U(SetScrollPos, 4) { Scroll* s = scroll_of(a[0], a[1]); if (!s) return 0; int o = s->pos; sb_set(a[0], a[1], SIF_POS, 0, 0, 0, a.i(2), a[3]); return o; }
U(GetScrollPos, 2) { Scroll* s = scroll_of(a[0], a[1]); return s ? s->pos : 0; }
U(SetScrollRange, 5) { if (!scroll_of(a[0], a[1])) return 0; sb_set(a[0], a[1], SIF_RANGE, a.i(2), a.i(3), 0, 0, a[4]); return 1; }
U(GetScrollRange, 4) { Scroll* s = scroll_of(a[0], a[1]); if (!s) return 0; if (a[2]) w32(a[2], s->lo); if (a[3]) w32(a[3], s->hi); return 1; }
U(ShowScrollBar, 3) { if (!W(a[0])) return 0; sb_show(a[0], a[1], a[2]); return 1; }
U(EnableScrollBar, 3) {
    Win* w = W(a[0]); if (!w) return 0;
    if (a[1] == SB_BOTH) { w->sb[0].flags = w->sb[1].flags = a[2]; sb_redraw(a[0], 0); }
    else if (Scroll* s = scroll_of(a[0], a[1])) { s->flags = a[2]; sb_redraw(a[0], a[1]); }
    return 1;
}

// ---------- non-client ----------
struct Nc { Rc all, cl, cap, menu, vs, hs, close, max, min; int b = 0; bool hascap = false; };
static Nc nc_layout(Win* w) {
    Nc n; n.all = {0, 0, w->wr.w(), w->wr.h()}; n.cl = w->cr.off(-w->wr.l, -w->wr.t);
    Rc a = nc_adjust(w->style, w->exstyle & ~WS_EX_CLIENTEDGE, false);
    n.b = a.l;
    int y = n.b;
    if ((w->style & WS_CAPTION) == WS_CAPTION) {
        n.hascap = true; int ch = (w->exstyle & WS_EX_TOOLWINDOW) ? 15 : 18;
        n.cap = {n.b, y, n.all.r - n.b, y + ch}; y += ch + 1;
        if (w->style & WS_SYSMENU) {
            int bw = (w->exstyle & WS_EX_TOOLWINDOW) ? 12 : 16, bh = ch - 4, x = n.cap.r - 2 - bw;
            n.close = xywh(x, n.cap.t + 2, bw, bh);
            if (!(w->exstyle & WS_EX_TOOLWINDOW) && (w->style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX))) {
                n.max = xywh(x - 2 - bw, n.cap.t + 2, bw, bh); n.min = xywh(x - 2 - 2 * bw, n.cap.t + 2, bw, bh);
            }
        }
    }
    if (!w->child() && w->menu && is_menu(w->menu)) n.menu = {n.b, y, n.all.r - n.b, y + menubar_height(w->menu, n.all.w() - 2 * n.b)};
    if (w->kind != K_SCROLL) {
        if ((w->style & WS_VSCROLL) && n.all.r - n.cl.r >= 16) n.vs = {n.cl.r, n.cl.t, n.cl.r + 16, n.cl.b};
        if ((w->style & WS_HSCROLL) && n.all.b - n.cl.b >= 16) n.hs = {n.cl.l, n.cl.b, n.cl.r, n.cl.b + 16};
    }
    return n;
}
void nc_paint(u32 h) {
    Win* w = W(h); if (!w || !g_ui || w->flat || w->wr == w->cr || !visible(h) || w->wr.empty()) return;
    Rc s = screen_rect(h);
    Gfx g(gdi_window_dc(h, s.l, s.t, s.w(), s.h()), def_font());
    Nc n = nc_layout(w);
    u32 face = syscolor(COLOR_BTNFACE);
    // Fill the frame ring without touching the client area.
    g.fill(0, 0, n.all.r, n.cl.t, face); g.fill(0, n.cl.b, n.all.r, n.all.b, face);
    g.fill(0, n.cl.t, n.cl.l, n.cl.b, face); g.fill(n.cl.r, n.cl.t, n.all.r, n.cl.b, face);
    if (n.b >= 2) g.edge(n.all, EDGE_RAISED);
    else if (n.b == 1) { if (w->exstyle & WS_EX_STATICEDGE) g.edge(n.all, BDR_SUNKENOUTER); else g.frame(n.all, syscolor(COLOR_WINDOWFRAME)); }
    if (n.hascap) {
        bool act = toplevel(h) == g_active;
        u32 ic = w->iconsm ? w->iconsm : w->icon ? w->icon : w->cls->iconsm ? w->cls->iconsm : w->cls->icon;
        bool showic = (w->style & WS_SYSMENU) && !(w->exstyle & (WS_EX_DLGMODALFRAME | WS_EX_TOOLWINDOW)) && ic;
        draw_caption(g, n.cap, "", act, 0, DC_GRADIENT);
        Rc tr = n.cap; if (!n.close.empty()) tr.r = (n.min.empty() ? n.close.l : n.min.l) - 2;
        int x = tr.l + 3;
        if (showic) { draw_icon(g.dc, tr.l + 2, tr.t + 1, ic, 16, 16); x = tr.l + 21; }
        Gfx b = g; b.font = bold_font();
        b.draw(w->title, {x, tr.t, tr.r, tr.b}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, syscolor(act ? COLOR_CAPTIONTEXT : COLOR_INACTIVECAPTIONTEXT));
        if (!n.close.empty()) draw_frame_control(g, n.close, DFC_CAPTION, DFCS_CAPTIONCLOSE);
        if (!n.max.empty()) {
            draw_frame_control(g, n.max, DFC_CAPTION, ((w->style & WS_MAXIMIZE) ? DFCS_CAPTIONRESTORE : DFCS_CAPTIONMAX) | ((w->style & WS_MAXIMIZEBOX) ? 0 : DFCS_INACTIVE));
            draw_frame_control(g, n.min, DFC_CAPTION, ((w->style & WS_MINIMIZE) ? DFCS_CAPTIONRESTORE : DFCS_CAPTIONMIN) | ((w->style & WS_MINIMIZEBOX) ? 0 : DFCS_INACTIVE));
        }
    }
    if (!n.menu.empty()) draw_menubar(g, h, n.menu);
    Rc inner = n.cl;
    if (!n.vs.empty()) { draw_scroll(g, n.vs, w->sb[1], true, !w->enabled()); inner.r = n.vs.r; }
    if (!n.hs.empty()) { draw_scroll(g, n.hs, w->sb[0], false, !w->enabled()); inner.b = n.hs.b; }
    if ((w->exstyle & WS_EX_CLIENTEDGE) && inner.l >= 2 && inner.t >= 2) g.edge(inner.inf(2, 2), EDGE_SUNKEN);
    win_dc_release(g.dc);
}
int nc_hit(u32 h, int x, int y) {
    Win* w = W(h); if (!w) return HTNOWHERE;
    Rc s = screen_rect(h);
    if (w->flat || !g_ui) { if (s.in(x, y) || w->flat) return HTCLIENT; }
    if (!s.in(x, y)) return HTNOWHERE;
    if (screen_client(h).in(x, y)) return HTCLIENT;
    Nc n = nc_layout(w); x -= s.l; y -= s.t;
    if (n.close.in(x, y)) return HTCLOSE;
    if (n.max.in(x, y)) return HTMAXBUTTON;
    if (n.min.in(x, y)) return HTMINBUTTON;
    if (n.cap.in(x, y)) return HTCAPTION;
    if (n.menu.in(x, y)) return HTMENU;
    if (n.vs.in(x, y)) return HTVSCROLL;
    if (n.hs.in(x, y)) return HTHSCROLL;
    return HTBORDER;
}
static void drag_window(u32 h, int x, int y) {
    Win* w = W(h); if (!w || w->child() || (w->style & WS_MAXIMIZE)) return;
    Rc o = w->wr; Msg m;
    send(h, WM_ENTERSIZEMOVE);
    while (W(h) && keydown(VK_LBUTTON) && get_msg(m)) {
        if (m.msg == WM_MOUSEMOVE || m.msg == WM_NCMOUSEMOVE) {
            int ny = std::clamp(o.t + g_my - y, 0, g_screen_h - 20);
            setpos(h, 0, o.l + g_mx - x, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            continue;
        }
        if (m.msg == WM_LBUTTONUP || m.msg == WM_NCLBUTTONUP) break;
        if (m.msg >= WM_MOUSEFIRST && m.msg <= WM_MOUSELAST) continue;
        dispatch(m);
    }
    send(h, WM_EXITSIZEMOVE);
}
void nc_click(u32 h, int hit, int x, int y) {
    Win* w = W(h); if (!w) return;
    Rc s = screen_rect(h); Nc n = nc_layout(w);
    switch (hit) {
    case HTCAPTION: set_active(h); if (w->style & WS_MINIMIZE) send(h, WM_SYSCOMMAND, SC_RESTORE); else drag_window(h, x, y); break;
    case HTCLOSE: send(h, WM_SYSCOMMAND, SC_CLOSE, mklong(x, y)); break;
    case HTMINBUTTON: if (w->style & WS_MINIMIZEBOX) send(h, WM_SYSCOMMAND, (w->style & WS_MINIMIZE) ? SC_RESTORE : SC_MINIMIZE); break;
    case HTMAXBUTTON: if (w->style & WS_MAXIMIZEBOX) send(h, WM_SYSCOMMAND, (w->style & WS_MAXIMIZE) ? SC_RESTORE : SC_MAXIMIZE); break;
    case HTMENU: send(h, WM_SYSCOMMAND, SC_MOUSEMENU + HTMENU, mklong(x, y)); break;
    case HTVSCROLL: track_scroll(h, SB_VERT, n.vs.off(s.l, s.t), true, x, y); break;
    case HTHSCROLL: track_scroll(h, SB_HORZ, n.hs.off(s.l, s.t), false, x, y); break;
    }
}

}  // namespace ui

// comctl32: progress, trackbar, up-down, status bar, toolbar, tab and misc controls.
#include "uiint.h"

namespace ui {

template <class T> static std::shared_ptr<T> st(Win* w) {
    auto p = std::dynamic_pointer_cast<T>(w->ctl);
    if (!p) { p = std::make_shared<T>(); w->ctl = p; }
    return p;
}
static bool common(Win* w, u32 m, u32 wp, u32 lp, u32& r) {
    r = 0;
    switch (m) {
    case WM_SETFONT: w->font = wp; invalidate(w->hwnd); return true;
    case WM_GETFONT: r = w->font; return true;
    case WM_ENABLE: invalidate(w->hwnd); return true;
    case CCM_SETUNICODEFORMAT: case CCM_GETUNICODEFORMAT: return true;
    case CCM_SETVERSION: r = 5; return true;
    case CCM_GETVERSION: r = 5; return true;
    }
    return false;
}
static u32 col(u32 c, int def) { return c == CLR_DEFAULT || c == CLR_NONE ? syscolor(def) : c; }
static void dock(Win* w, int hgt, bool bottom_default) {
    Win* p = W(w->parent); if (!p || (w->style & CCS_NORESIZE)) return;
    u32 al = w->style & 3; if (!al) al = bottom_default ? CCS_BOTTOM : CCS_TOP;
    int x = 0, y = 0, cw = p->cw();
    if (w->style & CCS_NOPARENTALIGN) { x = w->wr.l; y = w->wr.t; cw = w->wr.w(); }
    else if (al == CCS_BOTTOM) y = p->ch() - hgt;
    else if (al == CCS_NOMOVEY) { x = w->wr.l; y = w->wr.t; cw = w->wr.w(); }
    if (w->wr != xywh(x, y, cw, hgt)) setpos(w->hwnd, 0, x, y, cw, hgt, SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------- progress ----------
struct Prog : Ctl { int lo = 0, hi = 100, pos = 0, step = 10; u32 bar = CLR_DEFAULT, bk = CLR_DEFAULT; };
static u32 prog_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto p = st<Prog>(w);
    auto set = [&](int v) { int o = p->pos; p->pos = std::clamp(v, p->lo, std::max(p->lo, p->hi)); if (o != p->pos) { invalidate(h); if (g_ui) update_now(h); } return o; };
    switch (m) {
    case WM_NCCREATE: w->exstyle |= WS_EX_STATICEDGE; break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp); Rc c = w->client(); g.fill(c, col(p->bk, COLOR_BTNFACE));
        bool v = w->style & PBS_VERTICAL; int len = (v ? c.h() : c.w()) - 2, th = (v ? c.w() : c.h()) - 2;
        int fill = p->hi > p->lo ? muldiv(len, p->pos - p->lo, p->hi - p->lo) : 0; u32 bc = col(p->bar, COLOR_HIGHLIGHT);
        auto seg = [&](int a, int b) { b = std::min(b, len); if (v) g.fill(1, c.b - 1 - b, c.r - 1, c.b - 1 - a, bc); else g.fill(1 + a, 1, 1 + b, c.b - 1, bc); };
        if (w->style & PBS_SMOOTH) seg(0, fill);
        else { int blk = std::max(4, th * 2 / 3); for (int i = 0; i < fill; i += blk + 2) seg(i, i + blk); }
        end_paint(h, g); return 0;
    }
    case PBM_SETRANGE: { u32 o = mklong(p->lo, p->hi); p->lo = ulo16(lp); p->hi = uhi16(lp); set(p->pos); invalidate(h); return o; }
    case PBM_SETRANGE32: { u32 o = mklong(p->lo, p->hi); p->lo = wp; p->hi = lp; set(p->pos); invalidate(h); return o; }
    case PBM_SETPOS: return set(wp);
    case PBM_DELTAPOS: return set(p->pos + (int)wp);
    case PBM_SETSTEP: { int o = p->step; p->step = wp; return o; }
    case PBM_STEPIT: { int v = p->pos + p->step; if (v > p->hi) v = p->lo + (v - p->hi); return set(v); }
    case PBM_GETPOS: return p->pos;
    case PBM_GETRANGE: if (okp(lp)) { w32(lp, p->lo); w32(lp + 4, p->hi); } return wp ? p->lo : p->hi;
    case PBM_SETBARCOLOR: { u32 o = p->bar; p->bar = lp; invalidate(h); return o; }
    case PBM_SETBKCOLOR: { u32 o = p->bk; p->bk = lp; invalidate(h); return o; }
    }
    return defproc(h, m, wp, lp);
}

// ---------- trackbar ----------
struct Track : Ctl { int lo = 0, hi = 100, pos = 0, line = 1, page = -1, freq = 1, s0 = 0, s1 = 0, tlen = 20; bool drag = false; std::vector<int> tics; u32 gtics = 0, buddy[2] = {}; };
static bool tvert(Win* w) { return w->style & TBS_VERT; }
static Rc tchan(Win* w, Track* t) {
    int c = (w->style & TBS_BOTH) || (w->style & TBS_TOP) ? 20 : 12;
    if (tvert(w)) return {c - 2, 8, c + 2, w->ch() - 8};
    return {8, c - 2, w->cw() - 8, c + 2};
}
static int tpix(Win* w, Track* t, int v) {
    Rc c = tchan(w, t); int a = (tvert(w) ? c.t : c.l) + 5, len = (tvert(w) ? c.h() : c.w()) - 10;
    return a + (t->hi > t->lo ? muldiv(len, v - t->lo, t->hi - t->lo) : 0);
}
static int tval(Win* w, Track* t, int px) {
    Rc c = tchan(w, t); int a = (tvert(w) ? c.t : c.l) + 5, len = std::max(1, (tvert(w) ? c.h() : c.w()) - 10);
    return t->lo + muldiv(std::clamp(px - a, 0, len), t->hi - t->lo, len);
}
static Rc tthumb(Win* w, Track* t) {
    Rc c = tchan(w, t); int p = tpix(w, t, t->pos), L = t->tlen;
    return tvert(w) ? Rc{c.l + 2 - L / 2, p - 5, c.l + 2 + L / 2, p + 6} : Rc{p - 5, c.t + 2 - L / 2, p + 6, c.t + 2 + L / 2};
}
static u32 track_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto t = st<Track>(w);
    auto set = [&](int v) { t->pos = std::clamp(v, t->lo, std::max(t->lo, t->hi)); invalidate(h); };
    auto emit = [&](u32 code) { send(w->parent, tvert(w) ? WM_VSCROLL : WM_HSCROLL, mklong(code, code == TB_THUMBTRACK || code == TB_THUMBPOSITION ? t->pos : 0), h); };
    int pg = t->page >= 0 ? t->page : std::max(1, (t->hi - t->lo) / 5);
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp); Colors c = ctl_colors(h, g.dc, WM_CTLCOLORSTATIC);
        g.fill(w->client(), c.bg);
        Rc ch = tchan(w, t.get()); g.edge(ch, EDGE_SUNKEN, BF_RECT | BF_MIDDLE);
        if (!(w->style & TBS_NOTICKS)) {
            std::vector<int> tk = t->tics; tk.push_back(t->lo); tk.push_back(t->hi);
            if (w->style & TBS_AUTOTICKS) { int f = std::max(t->freq, (t->hi - t->lo) / 100); for (int v = t->lo + f; v < t->hi; v += std::max(1, f)) tk.push_back(v); }
            int L = t->tlen / 2 + 2;
            for (int v : tk) {
                int p = tpix(w, t.get(), v), n = (v == t->lo || v == t->hi) ? 4 : 3;
                bool a = w->style & (TBS_TOP | TBS_BOTH), b = !(w->style & TBS_TOP) || (w->style & TBS_BOTH);
                if (tvert(w)) { if (a) g.fill(ch.l + 2 - L - n, p, ch.l + 2 - L, p + 1, 0); if (b) g.fill(ch.l + 2 + L, p, ch.l + 2 + L + n, p + 1, 0); }
                else { if (a) g.fill(p, ch.t + 2 - L - n, p + 1, ch.t + 2 - L, 0); if (b) g.fill(p, ch.t + 2 + L, p + 1, ch.t + 2 + L + n, 0); }
            }
        }
        if (!(w->style & TBS_NOTHUMB)) { Rc th = tthumb(w, t.get()); g.edge(th, EDGE_RAISED, BF_RECT | BF_MIDDLE | BF_SOFT); if (t->drag) g.fill(th.inf(-2, -2), 0xe0e0e0); }
        if (g_focus == h) g.focus(w->client());
        end_paint(h, g); return 0;
    }
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(h); return 0;
    case TBM_GETPOS: return t->pos;
    case TBM_GETRANGEMIN: return t->lo;
    case TBM_GETRANGEMAX: return t->hi;
    case TBM_SETPOS: set(lp); return 0;
    case TBM_SETRANGE: t->lo = lo16(lp); t->hi = hi16(lp); set(t->pos); return 0;
    case TBM_SETRANGEMIN: t->lo = lp; set(t->pos); return 0;
    case TBM_SETRANGEMAX: t->hi = lp; set(t->pos); return 0;
    case TBM_SETTIC: t->tics.push_back(lp); invalidate(h); return 1;
    case TBM_GETTIC: return wp < t->tics.size() ? t->tics[wp] : -1;
    case TBM_GETTICPOS: return wp < t->tics.size() ? tpix(w, t.get(), t->tics[wp]) : -1;
    case TBM_GETNUMTICS: return (w->style & TBS_AUTOTICKS) ? (t->hi - t->lo) / std::max(1, t->freq) + 1 : t->tics.size() + 2;
    case TBM_GETPTICS: if (t->gtics) gfree(t->gtics); t->gtics = galloc(4 * t->tics.size() + 4); memcpy(gptr(t->gtics), t->tics.data(), 4 * t->tics.size()); return t->gtics;
    case TBM_CLEARTICS: t->tics.clear(); invalidate(h); return 0;
    case TBM_SETTICFREQ: t->freq = std::max<int>(1, wp); invalidate(h); return 0;
    case TBM_SETSEL: t->s0 = lo16(lp); t->s1 = hi16(lp); return 0;
    case TBM_SETSELSTART: t->s0 = lp; return 0;
    case TBM_SETSELEND: t->s1 = lp; return 0;
    case TBM_GETSELSTART: return t->s0;
    case TBM_GETSELEND: return t->s1;
    case TBM_CLEARSEL: t->s0 = t->s1 = 0; return 0;
    case TBM_SETPAGESIZE: { int o = pg; t->page = lp; return o; }
    case TBM_GETPAGESIZE: return pg;
    case TBM_SETLINESIZE: { int o = t->line; t->line = lp; return o; }
    case TBM_GETLINESIZE: return t->line;
    case TBM_GETTHUMBRECT: putrc(lp, tthumb(w, t.get())); return 0;
    case TBM_GETCHANNELRECT: { Rc c = tchan(w, t.get()); putrc(lp, tvert(w) ? Rc{c.t, c.l, c.b, c.r} : c); return 0; }
    case TBM_SETTHUMBLENGTH: if (w->style & TBS_FIXEDLENGTH) t->tlen = wp; return 0;
    case TBM_GETTHUMBLENGTH: return t->tlen;
    case TBM_SETBUDDY: { u32 o = t->buddy[!wp]; t->buddy[!wp] = lp; return o; }
    case TBM_GETBUDDY: return t->buddy[!wp];
    case WM_LBUTTONDOWN: {
        set_focus(h);
        int x = lo16(lp), y = hi16(lp);
        if (tthumb(w, t.get()).in(x, y)) { t->drag = true; set_capture(h); invalidate(h); }
        else { bool before = (tvert(w) ? y : x) < tpix(w, t.get(), t->pos); set(t->pos + (before ? -pg : pg)); emit(before ? TB_PAGEUP : TB_PAGEDOWN); emit(TB_ENDTRACK); }
        return 0;
    }
    case WM_MOUSEMOVE: if (t->drag) { int v = tval(w, t.get(), tvert(w) ? hi16(lp) : lo16(lp)); if (v != t->pos) { set(v); emit(TB_THUMBTRACK); } } return 0;
    case WM_LBUTTONUP: if (t->drag) { t->drag = false; release_capture(); invalidate(h); emit(TB_THUMBPOSITION); emit(TB_ENDTRACK); } return 0;
    case WM_CAPTURECHANGED: t->drag = false; return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT: case VK_UP: set(t->pos - t->line); emit(TB_LINEUP); break;
        case VK_RIGHT: case VK_DOWN: set(t->pos + t->line); emit(TB_LINEDOWN); break;
        case VK_PRIOR: set(t->pos - pg); emit(TB_PAGEUP); break;
        case VK_NEXT: set(t->pos + pg); emit(TB_PAGEDOWN); break;
        case VK_HOME: set(t->lo); emit(TB_TOP); break;
        case VK_END: set(t->hi); emit(TB_BOTTOM); break;
        default: return 0;
        }
        emit(TB_ENDTRACK); return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- up-down ----------
struct UpDown : Ctl { int lo = 100, hi = 0, pos = 0, base = 10, inc = 1, pressed = 0; u32 buddy = 0, oldproc = 0; };
static std::map<u32, u32> buddies;
static int ud_clamp(UpDown* u, int v) { return std::clamp(v, std::min(u->lo, u->hi), std::max(u->lo, u->hi)); }
static bool ud_read(Win* w, UpDown* u) {
    if (!(w->style & UDS_SETBUDDYINT) || !W(u->buddy)) return true;
    std::string s; for (char c : get_text(u->buddy)) if (c != ',') s += c;
    char* e; long v = strtol(s.c_str(), &e, u->base);
    if (e == s.c_str()) return false;
    u->pos = ud_clamp(u, v); return v == u->pos;
}
static void ud_write(Win* w, UpDown* u) {
    if (!(w->style & UDS_SETBUDDYINT) || !W(u->buddy)) return;
    char b[32];
    if (u->base == 16) snprintf(b, sizeof b, "0x%04X", u->pos); else snprintf(b, sizeof b, "%d", u->pos);
    set_text(u->buddy, b);
}
static void ud_step(u32 h, int dir) {
    Win* w = W(h); auto u = ctl<UpDown>(h); if (!u) return;
    ud_read(w, u.get());
    int d = dir * u->inc * (u->hi >= u->lo ? 1 : -1);
    if (notify(h, UDN_DELTAPOS, 8, [&](u32 p) { w32(p + 12, u->pos); w32(p + 16, d); }, [&](u32 p) { d = r32(p + 16); })) return;
    if (!W(h)) return;
    int v = u->pos + d, mn = std::min(u->lo, u->hi), mx = std::max(u->lo, u->hi);
    if (w->style & UDS_WRAP) { if (v > mx) v = mn; else if (v < mn) v = mx; }
    u->pos = ud_clamp(u.get(), v); ud_write(w, u.get());
    send(w->parent, (w->style & UDS_HORZ) ? WM_HSCROLL : WM_VSCROLL, mklong(SB_THUMBPOSITION, u->pos), h);
}
static u32 buddy_proc(u32 h, u32 m, u32 wp, u32 lp) {
    auto it = buddies.find(h); auto u = it == buddies.end() ? nullptr : ctl<UpDown>(it->second);
    if (!u) return defproc(h, m, wp, lp);
    if (m == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN)) { ud_step(it->second, wp == VK_UP ? 1 : -1); return 0; }
    if (m == WM_GETDLGCODE) return callproc(u->oldproc, h, m, wp, lp) | DLGC_WANTARROWS;
    if (m == WM_NCDESTROY) buddies.erase(h);
    return callproc(u->oldproc, h, m, wp, lp);
}
static void ud_buddy(Win* w, UpDown* u, u32 b) {
    if (Win* o = W(u->buddy); o && u->oldproc) { o->proc = u->oldproc; buddies.erase(u->buddy); }
    u->oldproc = 0; u->buddy = W(b) ? b : 0;
    Win* bw = W(b); if (!bw) return;
    if (w->style & UDS_ARROWKEYS) { static u32 th = native_thunk("UpDownBuddy", buddy_proc); u->oldproc = bw->proc; bw->proc = th; buddies[b] = w->hwnd; }
    if (w->style & (UDS_ALIGNLEFT | UDS_ALIGNRIGHT)) {
        int wd = std::max(12, std::min(w->wr.w() ? w->wr.w() : 16, 16)); Rc r = bw->wr;
        bool left = w->style & UDS_ALIGNLEFT;
        setpos(b, 0, left ? r.l + wd - 2 : r.l, r.t, r.w() - wd + 2, r.h(), SWP_NOZORDER | SWP_NOACTIVATE);
        setpos(w->hwnd, 0, left ? r.l : r.r - wd, r.t, wd, r.h(), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ud_read(w, u);
}
static u32 ud_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto u = st<UpDown>(w);
    bool hz = w->style & UDS_HORZ;
    switch (m) {
    case WM_CREATE:
        if (w->style & UDS_AUTOBUDDY) if (Win* p = W(w->parent)) { auto it = std::find(p->kids.begin(), p->kids.end(), h); if (it != p->kids.begin() && it != p->kids.end()) ud_buddy(w, u.get(), it[-1]); }
        return 0;
    case WM_DESTROY: ud_buddy(w, u.get(), 0); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp); Rc c = w->client(); u32 d = w->enabled() ? 0 : DFCS_INACTIVE;
        if (hz) { draw_frame_control(g, {0, 0, c.r / 2, c.b}, DFC_SCROLL, DFCS_SCROLLLEFT | d | (u->pressed < 0 ? DFCS_PUSHED : 0)); draw_frame_control(g, {c.r / 2, 0, c.r, c.b}, DFC_SCROLL, DFCS_SCROLLRIGHT | d | (u->pressed > 0 ? DFCS_PUSHED : 0)); }
        else { draw_frame_control(g, {0, 0, c.r, c.b / 2}, DFC_SCROLL, DFCS_SCROLLUP | d | (u->pressed > 0 ? DFCS_PUSHED : 0)); draw_frame_control(g, {0, c.b / 2, c.r, c.b}, DFC_SCROLL, DFCS_SCROLLDOWN | d | (u->pressed < 0 ? DFCS_PUSHED : 0)); }
        end_paint(h, g); return 0;
    }
    case UDM_SETRANGE: u->hi = lo16(lp); u->lo = hi16(lp); u->pos = ud_clamp(u.get(), u->pos); return 0;
    case UDM_SETRANGE32: u->lo = wp; u->hi = lp; u->pos = ud_clamp(u.get(), u->pos); return 0;
    case UDM_GETRANGE: return mklong(u->hi, u->lo);
    case UDM_GETRANGE32: if (wp) w32(wp, u->lo); if (lp) w32(lp, u->hi); return 0;
    case UDM_SETPOS: case UDM_SETPOS32: { int o = u->pos; u->pos = ud_clamp(u.get(), m == UDM_SETPOS ? lo16(lp) : (int)lp); ud_write(w, u.get()); return o; }
    case UDM_GETPOS: { bool ok = ud_read(w, u.get()); return mklong(u->pos, !ok); }
    case UDM_GETPOS32: { bool ok = ud_read(w, u.get()); if (lp) w32(lp, !ok); return u->pos; }
    case UDM_SETBUDDY: { u32 o = u->buddy; ud_buddy(w, u.get(), wp); return o; }
    case UDM_GETBUDDY: return u->buddy;
    case UDM_SETBASE: { int o = u->base; if (wp != 10 && wp != 16) return 0; u->base = wp; ud_write(w, u.get()); return o; }
    case UDM_GETBASE: return u->base;
    case UDM_SETACCEL: if (wp && okp(lp)) u->inc = std::max<int>(1, r32(lp + 4)); return 1;
    case UDM_GETACCEL: if (wp && okp(lp)) { w32(lp, 0); w32(lp + 4, u->inc); } return 1;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        u->pressed = hz ? (lo16(lp) >= w->cw() / 2 ? 1 : -1) : (hi16(lp) < w->ch() / 2 ? 1 : -1);
        set_capture(h); invalidate(h); if (W(u->buddy)) set_focus(u->buddy);
        set_timer(h, 1, 400, 0, true); ud_step(h, u->pressed); return 0;
    case WM_SYSTIMER: if (u->pressed) { set_timer(h, 1, 80, 0, true); ud_step(h, u->pressed); } return 0;
    case WM_LBUTTONUP: case WM_CAPTURECHANGED:
        if (u->pressed) {
            u->pressed = 0; kill_timer(h, 1, true); invalidate(h);
            if (g_capture == h) release_capture();
            send(w->parent, hz ? WM_HSCROLL : WM_VSCROLL, mklong(SB_ENDSCROLL, u->pos), h);
        }
        return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- status bar ----------
struct Part { int right = -1; std::string s; u32 type = 0, data = 0, icon = 0; };
struct Status : Ctl { std::vector<Part> parts{Part{}}; Part simple; bool issimple = false; int minh = 0; u32 bk = CLR_DEFAULT; };
static Rc part_rc(Win* w, Status* s, int i) {
    if (s->issimple) return {0, 2, w->cw(), w->ch()};
    int l = i ? s->parts[i - 1].right + 2 : 0, r = s->parts[i].right < 0 ? w->cw() : s->parts[i].right;
    return {l, 2, r, w->ch()};
}
static void status_text(const Gfx& g, Rc r, const std::string& s, u32 type) {
    if (!(type & SBT_NOBORDERS)) g.edge(r, (type & SBT_POPOUT) ? BDR_RAISEDINNER : BDR_SUNKENOUTER);
    Rc t{r.l + 3, r.t, r.r - 2, r.b}; u32 f = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, c = syscolor(COLOR_BTNTEXT);
    size_t a = s.find('\t');
    g.draw(s.substr(0, a), t, f, c);
    if (a != s.npos) { size_t b = s.find('\t', a + 1); g.draw(s.substr(a + 1, b == s.npos ? b : b - a - 1), t, f | DT_CENTER, c); if (b != s.npos) g.draw(s.substr(b + 1), t, f | DT_RIGHT, c); }
}
static int status_h(Win* w, Status* s) { return std::max(s->minh, Gfx(measure_dc(), w->font).th()) + 8; }
static u32 status_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto s = st<Status>(w);
    auto part = [&](u32 i) -> Part* { i &= 0xff; return i == 0xff ? &s->simple : i < s->parts.size() ? &s->parts[i] : nullptr; };
    switch (m) {
    case WM_CREATE: s->parts[0].s = w->title; dock(w, status_h(w, s.get()), true); return 0;
    case WM_SIZE: dock(w, status_h(w, s.get()), true); invalidate(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: s->parts[0].s = S(lp); w->title = s->parts[0].s; invalidate(h); return 1;
    case WM_GETTEXT: return putstr(lp, s->parts[0].s, wp);
    case WM_GETTEXTLENGTH: return s->parts[0].s.size();
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp); g.fill(w->client(), col(s->bk, COLOR_BTNFACE));
        int n = s->issimple ? 1 : s->parts.size();
        for (int i = 0; i < n; i++) {
            Part p = s->issimple ? s->simple : s->parts[i]; Rc q = part_rc(w, s.get(), i);
            if (p.type & SBT_OWNERDRAW) { status_text(g, q, "", p.type); draw_item(h, 0, i, ODA_DRAWENTIRE, 0, g.dc, q.inf(-1, -1), p.data); continue; }
            if (p.icon) { status_text(g, q, "", p.type); draw_icon(g.dc, q.l + 2, q.t + 1, p.icon, 16, 16); status_text(g, {q.l + 18, q.t, q.r, q.b}, p.s, SBT_NOBORDERS); }
            else status_text(g, q, p.s, p.type);
        }
        if (w->style & SBARS_SIZEGRIP) draw_frame_control(g, {w->cw() - 13, w->ch() - 13, w->cw(), w->ch()}, DFC_SCROLL, DFCS_SCROLLSIZEGRIP);
        end_paint(h, g); return 0;
    }
    case SB_SETPARTS: if (!wp || wp > 256) return 0; s->parts.resize(wp); for (u32 i = 0; i < wp; i++) s->parts[i].right = r32(lp + 4 * i); invalidate(h); return 1;
    case SB_GETPARTS: if (okp(lp)) for (u32 i = 0; i < wp && i < s->parts.size(); i++) w32(lp + 4 * i, s->parts[i].right); return s->parts.size();
    case SB_SETTEXTA: { Part* p = part(wp); if (!p) return 0; p->type = wp & 0xff00; if (p->type & SBT_OWNERDRAW) { p->data = lp; p->s.clear(); } else p->s = S(lp); invalidate(h); return 1; }
    case SB_GETTEXTA: { Part* p = part(wp); if (!p) return 0; if (p->type & SBT_OWNERDRAW) return p->data; if (okp(lp)) putstr(lp, p->s, p->s.size() + 1); return mklong(p->s.size(), p->type); }
    case SB_GETTEXTLENGTHA: { Part* p = part(wp); return p ? mklong(p->s.size(), p->type) : 0; }
    case SB_GETRECT: if (wp >= s->parts.size()) return 0; putrc(lp, part_rc(w, s.get(), wp)); return 1;
    case SB_GETBORDERS: w32(lp, 0); w32(lp + 4, 2); w32(lp + 8, 2); return 1;
    case SB_SETMINHEIGHT: s->minh = wp; return 1;
    case SB_SIMPLE: s->issimple = wp; invalidate(h); return 0;
    case SB_ISSIMPLE: return s->issimple;
    case SB_SETICON: { Part* p = part(wp); if (!p) return 0; p->icon = lp; invalidate(h); return 1; }
    case SB_GETICON: { Part* p = part(wp); return p ? p->icon : 0; }
    case SB_SETBKCOLOR: { u32 o = s->bk; s->bk = lp; invalidate(h); return o; }
    case WM_LBUTTONUP: notify(h, NM_CLICK, 16, [&](u32 p) { w32(p + 12, 0); w32(p + 20, lo16(lp)); w32(p + 24, hi16(lp)); }); return 0;
    case WM_LBUTTONDBLCLK: notify(h, NM_DBLCLK, 16); return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- toolbar ----------
struct TBtn { int img = 0; u32 cmd = 0; u8 state = 0, style = 0; u32 data = 0; int str = -1; std::string text; Rc r; };
struct TBar : Ctl { std::vector<TBtn> b; std::vector<std::string> strs; u32 iml = 0, diml = 0, himl = 0, to = 0, ex = 0, tips = 0; bool owniml = false; int bw = 24, bh = 22, iw = 16, ih = 16, indent = 0, rows = 1, hot = -1, bss = 20; bool fixedsz = false; };
static std::string tb_text(TBar* t, const TBtn& b) { return !b.text.empty() ? b.text : b.str >= 0 && b.str < (int)t->strs.size() ? t->strs[b.str] : ""; }
static void tb_layout(Win* w, TBar* t) {
    Gfx g(measure_dc(), w->font);
    iml_size(t->iml, t->iw, t->ih);
    int bw = t->bw, bh = t->bh;
    if (!t->fixedsz) {
        int tw = 0; if (t->rows) for (auto& b : t->b) tw = std::max(tw, g.tw(strip_amp(tb_text(t, b))));
        bw = std::max(t->iw, tw) + 8; bh = t->ih + 7 + (tw ? g.th() : 0);
        t->bw = bw; t->bh = bh;
    }
    int x = t->indent, y = (w->style & CCS_NODIVIDER) ? 0 : 2;
    for (auto& b : t->b) {
        if (b.state & TBSTATE_HIDDEN) { b.r = {}; continue; }
        int cw = (b.style & BTNS_SEP) ? (b.img > 0 ? b.img : 8) : bw;
        b.r = xywh(x, y, cw, bh); x += cw;
        if (b.state & TBSTATE_WRAP) { x = t->indent; y += bh; }
    }
}
static void tb_size(Win* w, TBar* t) {
    tb_layout(w, t); int hgt = t->bh + 4;
    for (auto& b : t->b) hgt = std::max(hgt, b.r.b + 2);
    dock(w, hgt, false); invalidate(w->hwnd);
}
static TBtn tb_read(u32 p) {
    TBtn b; b.img = r32(p); b.cmd = r32(p + 4); b.state = r8(p + 8); b.style = r8(p + 9); b.data = r32(p + 12);
    u32 s = r32(p + 16); if (okp(s) && s != 0xffffffff) b.text = gstr(s); else b.str = s;
    return b;
}
static int tb_find(TBar* t, u32 cmd) { for (size_t i = 0; i < t->b.size(); i++) if (t->b[i].cmd == cmd && !(t->b[i].style & BTNS_SEP)) return i; return -1; }
static int tb_hit(TBar* t, int x, int y) { for (size_t i = 0; i < t->b.size(); i++) if (t->b[i].r.in(x, y)) return i; return -1; }
static int tb_addbmp(TBar* t, int n, u32 inst, u32 id) {
    if (!t->iml) { t->iml = iml_create(t->iw, t->ih, ILC_COLOR24 | ILC_MASK); t->owniml = true; }
    u32 bmp = inst == 0 ? id : inst == 0xffffffff ? 0 : load_bitmap(inst, id);
    if (!bmp) {
        Img im; im.w = t->iw * std::max(1, n); im.h = t->ih; im.px.assign(im.w * im.h, 0xffc0c0c0);
        for (int y = 4; y < im.h - 4; y++) for (int x = 0; x < im.w; x++) if (x % t->iw >= 4 && x % t->iw < t->iw - 4) im.px[y * im.w + x] = 0xff404080;
        bmp = make_bitmap(im); inst = 1;
    }
    int r = iml_add(t->iml, bmp, 0, 0xc0c0c0);
    if (inst) G("DeleteObject", {bmp});
    return r;
}
static u32 tb_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto t = st<TBar>(w);
    auto flag = [&](u8 f) -> u32 { int i = tb_find(t.get(), wp); if (i < 0) return 0; if (ulo16(lp)) t->b[i].state |= f; else t->b[i].state &= ~f; tb_layout(w, t.get()); invalidate(h); return 1; };
    auto has = [&](u8 f) -> u32 { int i = tb_find(t.get(), wp); return i >= 0 && (t->b[i].state & f); };
    u32 to = t->to ? t->to : w->parent;
    switch (m) {
    case WM_CREATE: tb_size(w, t.get()); return 0;
    case WM_DESTROY: if (t->owniml) guest_call(api_find("comctl32.dll", "ImageList_Destroy"), {t->iml}); return 0;
    case WM_SIZE: case TB_AUTOSIZE: tb_size(w, t.get()); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp); g.fill(w->client(), syscolor(COLOR_BTNFACE));
        if (!(w->style & CCS_NODIVIDER)) g.edge({0, 0, w->cw(), 2}, EDGE_ETCHED, BF_TOP);
        bool flat = w->style & TBSTYLE_FLAT;
        for (auto& b : t->b) {
            if (b.state & TBSTATE_HIDDEN) continue;
            if (b.style & BTNS_SEP) { if (flat) g.edge({b.r.l + b.r.w() / 2, b.r.t, b.r.l + b.r.w() / 2 + 2, b.r.b}, EDGE_ETCHED, BF_LEFT); continue; }
            bool down = b.state & (TBSTATE_PRESSED | TBSTATE_CHECKED), en = b.state & TBSTATE_ENABLED;
            if (down) { g.fill(b.r, (b.state & TBSTATE_CHECKED) ? 0xe0e0e0 : syscolor(COLOR_BTNFACE)); g.edge(b.r, flat ? BDR_SUNKENOUTER : EDGE_SUNKEN); }
            else if (!flat) g.edge(b.r, EDGE_RAISED, BF_RECT | BF_SOFT);
            std::string s = t->rows ? tb_text(t.get(), b) : "";
            int o = down ? 1 : 0;
            if (b.img >= 0) iml_draw(!en && t->diml ? t->diml : t->iml, b.img, g.dc, b.r.l + (b.r.w() - t->iw) / 2 + o, b.r.t + 3 + o);
            if (!s.empty()) g.draw(s, {b.r.l + o, b.r.t + t->ih + 3 + o, b.r.r + o, b.r.b}, DT_CENTER | DT_SINGLELINE, syscolor(en ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
        }
        end_paint(h, g); return 0;
    }
    case TB_BUTTONSTRUCTSIZE: t->bss = wp ? wp : 20; return 0;
    case TB_ADDBUTTONSA: for (u32 i = 0; i < wp; i++) t->b.push_back(tb_read(lp + t->bss * i)); tb_size(w, t.get()); return 1;
    case TB_INSERTBUTTONA: t->b.insert(t->b.begin() + ((int)wp < 0 || wp > t->b.size() ? t->b.size() : wp), tb_read(lp)); tb_size(w, t.get()); return 1;
    case TB_DELETEBUTTON: if (wp >= t->b.size()) return 0; t->b.erase(t->b.begin() + wp); tb_size(w, t.get()); return 1;
    case TB_GETBUTTON: {
        if (wp >= t->b.size()) return 0; auto& b = t->b[wp];
        w32(lp, b.img); w32(lp + 4, b.cmd); w8(lp + 8, b.state); w8(lp + 9, b.style); w16(lp + 10, 0); w32(lp + 12, b.data); w32(lp + 16, b.str); return 1;
    }
    case TB_BUTTONCOUNT: return t->b.size();
    case TB_COMMANDTOINDEX: return tb_find(t.get(), wp);
    case TB_ENABLEBUTTON: return flag(TBSTATE_ENABLED);
    case TB_CHECKBUTTON: return flag(TBSTATE_CHECKED);
    case TB_PRESSBUTTON: return flag(TBSTATE_PRESSED);
    case TB_HIDEBUTTON: return flag(TBSTATE_HIDDEN);
    case TB_INDETERMINATE: return flag(TBSTATE_INDETERMINATE);
    case TB_MARKBUTTON: return flag(TBSTATE_MARKED);
    case TB_ISBUTTONENABLED: return has(TBSTATE_ENABLED);
    case TB_ISBUTTONCHECKED: return has(TBSTATE_CHECKED);
    case TB_ISBUTTONPRESSED: return has(TBSTATE_PRESSED);
    case TB_ISBUTTONHIDDEN: return has(TBSTATE_HIDDEN);
    case TB_ISBUTTONINDETERMINATE: return has(TBSTATE_INDETERMINATE);
    case TB_ISBUTTONHIGHLIGHTED: return has(TBSTATE_MARKED);
    case TB_SETSTATE: { int i = tb_find(t.get(), wp); if (i < 0) return 0; t->b[i].state = lp; tb_layout(w, t.get()); invalidate(h); return 1; }
    case TB_GETSTATE: { int i = tb_find(t.get(), wp); return i < 0 ? -1 : t->b[i].state; }
    case TB_ADDBITMAP: return okp(lp) ? tb_addbmp(t.get(), wp, r32(lp), r32(lp + 4)) : -1;
    case TB_LOADIMAGES: return tb_addbmp(t.get(), 15, lp, wp);
    case TB_ADDSTRINGA: {
        int first = t->strs.size();
        if (lp < 0x10000) t->strs.push_back(load_string(wp, lp));
        else for (u32 p = lp; r8(p); p += strlen(gstr(p)) + 1) t->strs.push_back(gstr(p));
        return first;
    }
    case TB_GETBUTTONTEXTA: { int i = tb_find(t.get(), wp); if (i < 0) return -1; std::string s = tb_text(t.get(), t->b[i]); if (okp(lp)) putstr(lp, s, s.size() + 1); return s.size(); }
    case TB_GETITEMRECT: if (wp >= t->b.size()) return 0; putrc(lp, t->b[wp].r); return 1;
    case TB_GETRECT: { int i = tb_find(t.get(), wp); if (i < 0) return 0; putrc(lp, t->b[i].r); return 1; }
    case TB_SETBUTTONSIZE: t->bw = ulo16(lp); t->bh = uhi16(lp); t->fixedsz = true; tb_size(w, t.get()); return 1;
    case TB_GETBUTTONSIZE: return mklong(t->bw, t->bh);
    case TB_SETBITMAPSIZE: t->iw = std::max(1, ulo16(lp)); t->ih = std::max(1, uhi16(lp)); tb_size(w, t.get()); return 1;
    case TB_SETPARENT: { u32 o = to; t->to = wp; return o; }
    case TB_SETROWS: return 0;
    case TB_GETROWS: return 1;
    case TB_GETBITMAPFLAGS: return 0;
    case TB_SETCMDID: if (wp >= t->b.size()) return 0; t->b[wp].cmd = lp; return 1;
    case TB_CHANGEBITMAP: { int i = tb_find(t.get(), wp); if (i < 0) return 0; t->b[i].img = ulo16(lp); invalidate(h); return 1; }
    case TB_GETBITMAP: { int i = tb_find(t.get(), wp); return i < 0 ? 0 : t->b[i].img; }
    case TB_SETINDENT: t->indent = wp; tb_size(w, t.get()); return 1;
    case TB_SETIMAGELIST: { u32 o = t->iml; t->iml = lp; t->owniml = false; tb_size(w, t.get()); return o; }
    case TB_GETIMAGELIST: return t->iml;
    case TB_SETHOTIMAGELIST: { u32 o = t->himl; t->himl = lp; return o; }
    case TB_GETHOTIMAGELIST: return t->himl;
    case TB_SETDISABLEDIMAGELIST: { u32 o = t->diml; t->diml = lp; return o; }
    case TB_GETDISABLEDIMAGELIST: return t->diml;
    case TB_SETSTYLE: w->style = lp; invalidate(h); return 0;
    case TB_GETSTYLE: return w->style;
    case TB_SETMAXTEXTROWS: t->rows = wp; tb_size(w, t.get()); return 1;
    case TB_GETTEXTROWS: return t->rows;
    case TB_SETEXTENDEDSTYLE: { u32 o = t->ex; t->ex = lp; return o; }
    case TB_GETEXTENDEDSTYLE: return t->ex;
    case TB_SETTOOLTIPS: t->tips = wp; return 0;
    case TB_GETTOOLTIPS: return t->tips;
    case TB_HITTEST: return tb_hit(t.get(), r32(lp), r32(lp + 4));
    case TB_GETMAXSIZE: { int x = 0, y = 0; for (auto& b : t->b) { x = std::max(x, b.r.r); y = std::max(y, b.r.b); } w32(lp, x); w32(lp + 4, y); return 1; }
    case TB_GETBUTTONINFOA: case TB_SETBUTTONINFOA: {
        u32 mk = r32(lp + 4); int i = (mk & TBIF_BYINDEX) ? (int)wp : tb_find(t.get(), wp);
        if (i < 0 || i >= (int)t->b.size()) return m == TB_GETBUTTONINFOA ? -1 : 0;
        auto& b = t->b[i];
        if (m == TB_GETBUTTONINFOA) {
            if (mk & TBIF_COMMAND) w32(lp + 8, b.cmd); if (mk & TBIF_IMAGE) w32(lp + 12, b.img);
            if (mk & TBIF_STATE) w8(lp + 16, b.state); if (mk & TBIF_STYLE) w8(lp + 17, b.style);
            if (mk & TBIF_SIZE) w16(lp + 18, b.r.w()); if (mk & TBIF_LPARAM) w32(lp + 20, b.data);
            if (mk & TBIF_TEXT) putstr(r32(lp + 24), tb_text(t.get(), b), r32(lp + 28));
            return i;
        }
        if (mk & TBIF_COMMAND) b.cmd = r32(lp + 8); if (mk & TBIF_IMAGE) b.img = r32(lp + 12);
        if (mk & TBIF_STATE) b.state = r8(lp + 16); if (mk & TBIF_STYLE) b.style = r8(lp + 17);
        if (mk & TBIF_LPARAM) b.data = r32(lp + 20); if (mk & TBIF_TEXT) b.text = S(r32(lp + 24));
        tb_size(w, t.get()); return 1;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        int i = tb_hit(t.get(), lo16(lp), hi16(lp));
        if (i < 0 || (t->b[i].style & BTNS_SEP) || !(t->b[i].state & TBSTATE_ENABLED)) return 0;
        if (t->b[i].style & BTNS_DROPDOWN) { u32 c = t->b[i].cmd; notify(h, TBN_DROPDOWN, 40, [&](u32 p) { w32(p + 12, c); }, nullptr, to); return 0; }
        t->hot = i; t->b[i].state |= TBSTATE_PRESSED; set_capture(h); invalidate(h); return 0;
    }
    case WM_LBUTTONUP: {
        int i = t->hot; if (i < 0) return 0;
        t->hot = -1; release_capture(); invalidate(h);
        if (i >= (int)t->b.size()) return 0;
        auto& b = t->b[i]; b.state &= ~TBSTATE_PRESSED;
        if (tb_hit(t.get(), lo16(lp), hi16(lp)) != i) return 0;
        if ((b.style & BTNS_CHECKGROUP) == BTNS_CHECKGROUP) {
            for (int k = i; k >= 0 && (t->b[k].style & BTNS_GROUP); k--) t->b[k].state &= ~TBSTATE_CHECKED;
            for (int k = i; k < (int)t->b.size() && (t->b[k].style & BTNS_GROUP); k++) t->b[k].state &= ~TBSTATE_CHECKED;
            b.state |= TBSTATE_CHECKED;
        } else if (b.style & BTNS_CHECK) b.state ^= TBSTATE_CHECKED;
        send(to, WM_COMMAND, mklong(b.cmd, 0), h); return 0;
    }
    case WM_NOTIFY: return send(to, m, wp, lp);
    }
    return defproc(h, m, wp, lp);
}

// ---------- tab ----------
struct TabI { std::string s; int img = -1; u32 state = 0; std::vector<u8> extra; Rc r; };
struct Tab : Ctl { std::vector<TabI> it; int cur = -1, foc = -1, extra = 4, fw = 96, fh = 0, padx = 6, pady = 3, rows = 1, rowh = 20, minw = -1; u32 iml = 0, ex = 0, tips = 0; };
static void tab_layout(Win* w, Tab* t) {
    Gfx g(measure_dc(), w->font); int iw = 0, ih = 0; iml_size(t->iml, iw, ih);
    t->rowh = (w->style & TCS_FIXEDWIDTH) && t->fh ? t->fh : std::max(g.th(), ih) + 2 * t->pady + 2;
    int x = 2, row = 0; bool ml = w->style & TCS_MULTILINE;
    for (auto& i : t->it) {
        int tw = (w->style & TCS_FIXEDWIDTH) ? t->fw : std::max(t->minw, g.tw(strip_amp(i.s)) + 2 * t->padx + (i.img >= 0 && iw ? iw + 4 : 0) + 2);
        if (ml && x > 2 && x + tw > w->cw()) { x = 2; row++; }
        i.r = xywh(x, 2 + row * t->rowh, tw, t->rowh); x += tw + ((w->style & TCS_BUTTONS) ? 3 : 0);
    }
    t->rows = row + 1;
    if (w->style & TCS_BOTTOM) for (auto& i : t->it) i.r = i.r.off(0, w->ch() - t->rows * t->rowh - 4);
}
static void tab_set(Tab* t, TabI& i, u32 p) {
    u32 mk = r32(p);
    if (mk & TCIF_TEXT) i.s = S(r32(p + 12));
    if (mk & TCIF_IMAGE) i.img = r32(p + 20);
    if (mk & TCIF_STATE) i.state = (i.state & ~r32(p + 8)) | (r32(p + 4) & r32(p + 8));
    if (mk & TCIF_PARAM) { i.extra.resize(t->extra); memcpy(i.extra.data(), gptr(p + 24), t->extra); }
}
static int tab_hit(Tab* t, int x, int y) { for (size_t i = 0; i < t->it.size(); i++) if (t->it[i].r.in(x, y)) return i; return -1; }
static void tab_select(u32 h, Tab* t, int i) {
    if (i < 0 || i >= (int)t->it.size() || i == t->cur) return;
    if (notify(h, TCN_SELCHANGING)) return;
    t->cur = t->foc = i; invalidate(h); notify(h, TCN_SELCHANGE);
}
static u32 tab_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto t = st<Tab>(w); int i = wp; bool ok = i >= 0 && i < (int)t->it.size();
    switch (m) {
    case WM_NCCREATE: w->backdrop = true; break;
    case WM_SIZE: tab_layout(w, t.get()); invalidate(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        tab_layout(w, t.get());
        Gfx g = begin_paint(h, wp); Rc c = w->client(); g.fill(c, syscolor(COLOR_BTNFACE));
        bool btn = w->style & TCS_BUTTONS, bot = w->style & TCS_BOTTOM; int th = t->rows * t->rowh + 2;
        if (!btn) g.edge(bot ? Rc{0, 0, c.r, c.b - th} : Rc{0, th, c.r, c.b}, EDGE_RAISED, BF_RECT | BF_SOFT);
        int iw = 0, ih = 0; iml_size(t->iml, iw, ih);
        for (int pass = 0; pass < 2; pass++) for (int k = 0; k < (int)t->it.size(); k++) {
            if ((k == t->cur) != (pass == 1)) continue;
            auto& it = t->it[k]; Rc q = it.r;
            if (btn) g.button(q, k == t->cur);
            else {
                if (k == t->cur) q = bot ? Rc{q.l - 2, q.t - 2, q.r + 2, q.b + 2} : Rc{q.l - 2, q.t - 2, q.r + 2, q.b + 1};
                g.fill(q, syscolor(COLOR_BTNFACE));
                g.edge(q, EDGE_RAISED, BF_LEFT | BF_RIGHT | BF_SOFT | (bot ? BF_BOTTOM : BF_TOP));
            }
            if (w->style & TCS_OWNERDRAWFIXED) { draw_item(h, ODT_TAB, k, ODA_DRAWENTIRE, k == t->cur ? ODS_SELECTED : 0, g.dc, q.inf(-3, -3), it.extra.size() >= 4 ? *(u32*)it.extra.data() : 0); continue; }
            Rc tr = it.r;
            if (it.img >= 0 && iw) { iml_draw(t->iml, it.img, g.dc, tr.l + t->padx, tr.t + (tr.h() - ih) / 2); tr.l += iw + 4; }
            g.draw(it.s, tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE, syscolor(COLOR_BTNTEXT));
            if (k == t->cur && g_focus == h) g.focus(it.r.inf(-3, -3));
        }
        end_paint(h, g); return 0;
    }
    case TCM_GETIMAGELIST: return t->iml;
    case TCM_SETIMAGELIST: { u32 o = t->iml; t->iml = lp; invalidate(h); return o; }
    case TCM_GETITEMCOUNT: return t->it.size();
    case TCM_INSERTITEMA: {
        if (!okp(lp) || i < 0) return -1; i = std::min<int>(i, t->it.size());
        TabI n; n.extra.resize(t->extra); tab_set(t.get(), n, lp); t->it.insert(t->it.begin() + i, n);
        if (t->cur < 0) t->cur = t->foc = 0; else if (i <= t->cur) t->cur++;
        tab_layout(w, t.get()); invalidate(h); return i;
    }
    case TCM_SETITEMA: if (!ok) return 0; tab_set(t.get(), t->it[i], lp); tab_layout(w, t.get()); invalidate(h); return 1;
    case TCM_GETITEMA: {
        if (!ok) return 0; auto& it = t->it[i]; u32 mk = r32(lp);
        if (mk & TCIF_TEXT) putstr(r32(lp + 12), it.s, r32(lp + 16));
        if (mk & TCIF_IMAGE) w32(lp + 20, it.img);
        if (mk & TCIF_STATE) w32(lp + 4, it.state & r32(lp + 8));
        if ((mk & TCIF_PARAM) && !it.extra.empty()) memcpy(gptr(lp + 24), it.extra.data(), it.extra.size());
        return 1;
    }
    case TCM_DELETEITEM: if (!ok) return 0; t->it.erase(t->it.begin() + i); if (t->cur == i) t->cur = -1; else if (t->cur > i) t->cur--; tab_layout(w, t.get()); invalidate(h); return 1;
    case TCM_DELETEALLITEMS: t->it.clear(); t->cur = t->foc = -1; invalidate(h); return 1;
    case TCM_GETITEMRECT: if (!ok) return 0; tab_layout(w, t.get()); putrc(lp, t->it[i].r); return 1;
    case TCM_GETCURSEL: return t->cur;
    case TCM_SETCURSEL: { if (!ok && i != -1) return -1; int o = t->cur; t->cur = t->foc = i; invalidate(h); return o; }
    case TCM_GETCURFOCUS: return t->foc;
    case TCM_SETCURFOCUS: if (w->style & TCS_BUTTONS) t->foc = i; else tab_select(h, t.get(), i); return 0;
    case TCM_HITTEST: { tab_layout(w, t.get()); int k = tab_hit(t.get(), r32(lp), r32(lp + 4)); w32(lp + 8, k < 0 ? 1 : 6); return k; }
    case TCM_SETITEMEXTRA: if (!t->it.empty() || wp > 4096) return 0; t->extra = wp; return 1;
    case TCM_ADJUSTRECT: {
        tab_layout(w, t.get()); Rc q = getrc(lp); int th = t->rows * t->rowh + 2, d = wp ? -4 : 4, e = wp ? -th : th;
        q = {q.l + d, q.t + d, q.r - d, q.b - d};
        if (w->style & TCS_BOTTOM) q.b -= e; else q.t += e;
        putrc(lp, q); return 0;
    }
    case TCM_SETITEMSIZE: { u32 o = mklong(t->fw, t->rowh); t->fw = ulo16(lp); t->fh = uhi16(lp); tab_layout(w, t.get()); invalidate(h); return o; }
    case TCM_SETPADDING: t->padx = ulo16(lp); t->pady = uhi16(lp); return 0;
    case TCM_GETROWCOUNT: tab_layout(w, t.get()); return t->rows;
    case TCM_SETMINTABWIDTH: { int o = t->minw; t->minw = lp; return o; }
    case TCM_SETTOOLTIPS: t->tips = wp; return 0;
    case TCM_GETTOOLTIPS: return t->tips;
    case TCM_SETEXTENDEDSTYLE: { u32 o = t->ex; t->ex = wp ? (o & ~wp) | (lp & wp) : lp; return o; }
    case TCM_GETEXTENDEDSTYLE: return t->ex;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(h); return 0;
    case WM_LBUTTONDOWN: {
        int k = tab_hit(t.get(), lo16(lp), hi16(lp));
        if (k >= 0) { if (!(w->style & TCS_FOCUSNEVER)) set_focus(h); tab_select(h, t.get(), k); }
        return 0;
    }
    case WM_LBUTTONUP: notify(h, NM_CLICK); return 0;
    case WM_KEYDOWN:
        notify(h, TCN_KEYDOWN, 8, [&](u32 p) { w16(p + 12, wp); w32(p + 16, lp); });
        if (wp == VK_LEFT) tab_select(h, t.get(), t->cur - 1); else if (wp == VK_RIGHT) tab_select(h, t.get(), t->cur + 1);
        return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- hotkey, tooltips, animate ----------
struct Hot : Ctl { u32 key = 0; };
static u32 hot_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; u32 r;
    if (common(w, m, wp, lp, r)) return r;
    auto k = st<Hot>(w);
    switch (m) {
    case HKM_SETHOTKEY: k->key = wp & 0xffff; invalidate(h); return 0;
    case HKM_GETHOTKEY: return k->key;
    case HKM_SETRULES: return 0;
    case WM_GETDLGCODE: return DLGC_WANTCHARS | DLGC_WANTARROWS;
    case WM_SETFOCUS: case WM_KILLFOCUS: invalidate(h); return 0;
    case WM_LBUTTONDOWN: set_focus(h); return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        u32 f = (keydown(VK_SHIFT) ? 1 : 0) | (keydown(VK_CONTROL) ? 2 : 0) | (keydown(VK_MENU) ? 4 : 0) | ((lp & (1 << 24)) ? 8 : 0);
        k->key = (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU) ? f << 8 : (wp == VK_BACK || wp == VK_DELETE) && !f ? 0 : (wp & 255) | f << 8;
        invalidate(h); notify_cmd(h, EN_CHANGE); return 0;
    }
    case WM_PAINT: {
        Gfx g = begin_paint(h, wp); g.fill(w->client(), syscolor(COLOR_WINDOW)); g.edge(w->client(), EDGE_SUNKEN);
        std::string s; u32 f = k->key >> 8;
        if (f & 2) s += "Ctrl + "; if (f & 1) s += "Shift + "; if (f & 4) s += "Alt + ";
        if (k->key & 255) { GBuf b(64); guest_call(api_find("user32.dll", "GetKeyNameTextA"), {(u32)(vk_to_scan(k->key & 255) & 0x7f) << 16, b, 64}); s += gstr(b); }
        g.draw(s.empty() ? "None" : s, {4, 0, w->cw(), w->ch()}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, 0);
        end_paint(h, g); return 0;
    }
    }
    return defproc(h, m, wp, lp);
}
struct Tips : Ctl { int n = 0; };
static u32 tip_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; auto t = st<Tips>(w);
    switch (m) {
    case WM_NCCREATE: w->style = (w->style & ~(WS_CHILD | WS_VISIBLE)) | WS_POPUP; break;
    case TTM_ADDTOOLA: t->n++; return 1;
    case TTM_DELTOOLA: if (t->n) t->n--; return 0;
    case TTM_GETTOOLCOUNT: return t->n;
    case TTM_GETDELAYTIME: return 500;
    case TTM_GETMAXTIPWIDTH: return -1;
    case TTM_SETMAXTIPWIDTH: return -1;
    }
    if (m >= WM_USER && m < WM_USER + 100) return 0;
    return defproc(h, m, wp, lp);
}
static u32 anim_proc(u32 h, u32 m, u32 wp, u32 lp) {
    if (m == ACM_OPENA || m == ACM_PLAY || m == ACM_STOP) return 1;
    if (m == WM_PAINT) { Gfx g = begin_paint(h, wp); g.fill(W(h)->client(), syscolor(COLOR_BTNFACE)); end_paint(h, g); return 0; }
    return defproc(h, m, wp, lp);
}

// ---------- exports ----------
static u32 mk(const char* cls, const std::string& title, u32 style, int x, int y, int cx, int cy, u32 parent, u32 id) {
    CreateArgs c; c.cls = cls; c.title = title; c.style = style; c.x = x; c.y = y; c.w = cx; c.h = cy; c.parent = parent; c.menu = id;
    c.inst = g_exe ? g_exe->base : 0; return create_window(c);
}
CC(InitCommonControls, 0) { ensure_init(); return 0; }
CC(InitCommonControlsEx, 1) { ensure_init(); return 1; }
CC(DllGetVersion, 1) { u32 v[] = {4, 72, 3110, 1}; memcpy(gptr(a[0] + 4), v, 16); return 0; }
CC(CreateStatusWindowA, 4) { return mk("msctls_statusbar32", S(a[1]), a[0], 0, 0, 0, 0, a[2], a[3]); }
CC(DrawStatusTextA, 4) { Gfx g(a[0], G("GetCurrentObject", {a[0], 6})); Rc r = getrc(a[1]); g.fill(r, syscolor(COLOR_BTNFACE)); status_text(g, r, S(a[2]), a[3]); return 0; }
static u32 mk_toolbar(u32 parent, u32 style, u32 id, int nb, u32 inst, u32 bmp, u32 btns, int n, int bw, int bh, int iw, int ih, u32 sz) {
    u32 h = mk("ToolbarWindow32", "", style | WS_CHILD, 0, 0, 100, 30, parent, id); if (!h) return 0;
    send(h, TB_BUTTONSTRUCTSIZE, sz ? sz : 20);
    if (iw && ih) send(h, TB_SETBITMAPSIZE, 0, mklong(iw, ih));
    if (bw && bh) send(h, TB_SETBUTTONSIZE, 0, mklong(bw, bh));
    if (nb > 0) { GBuf b({inst, bmp}); send(h, TB_ADDBITMAP, nb, b); }
    if (n > 0 && btns) send(h, TB_ADDBUTTONSA, n, btns);
    return h;
}
CC(CreateToolbarEx, 13) { return mk_toolbar(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12]); }
CC(CreateToolbar, 8) { return mk_toolbar(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], 0, 0, 0, 0, 20); }
CC(CreateMappedBitmap, 5) { return load_bitmap(a[0], a[1], LR_LOADMAP3DCOLORS); }
CC(CreateUpDownControl, 12) {
    u32 h = mk("msctls_updown32", "", a[0] | WS_CHILD, a[1], a[2], a[3], a[4], a[5], a[6]); if (!h) return 0;
    send(h, UDM_SETBUDDY, a[8]); send(h, UDM_SETRANGE32, a[10], a[9]); send(h, UDM_SETPOS32, 0, a[11]); return h;
}
CC(MakeDragList, 1) { return 1; }
CC(LBItemFromPt, 4) {
    int x, y; client_org(a[0], x, y); x = a.i(1) - x; y = a.i(2) - y;
    Win* w = W(a[0]); if (!w || !w->client().in(x, y)) return -1;
    u32 r = send(a[0], LB_ITEMFROMPOINT, 0, mklong(x, y)); return uhi16(r) ? -1 : ulo16(r);
}
CC(DrawInsert, 3) { return 0; }
CC(MenuHelp, 7) { return 0; }
CC(ShowHideMenuCtl, 3) { return 0; }
CC(GetEffectiveClientRect, 3) {
    Win* w = W(a[0]); if (!w) return 0; Rc r = w->client();
    for (u32 p = a[2] + 8; okp(a[2]) && r32(p); p += 8) if (Win* c = W(dlg_item(a[0], r32(p + 4))); c && c->vis()) {
        if (c->wr.t <= r.t + 2) r.t = std::max(r.t, c->wr.b); else if (c->wr.b >= r.b - 2) r.b = std::min(r.b, c->wr.t);
    }
    putrc(a[1], r); return 0;
}
CC(_TrackMouseEvent, 1) { return guest_call(api_find("user32.dll", "TrackMouseEvent"), {a[0]}); }
CC(InitializeFlatSB, 1) { return 1; }
CC(UninitializeFlatSB, 1) { return 0; }
CC(FlatSB_GetScrollProp, 3) { return 0; }
CC(FlatSB_SetScrollProp, 4) { return 1; }
#define FWD(n, c, ...) CC(FlatSB_##n, c) { return guest_call(api_find("user32.dll", #n), {__VA_ARGS__}); }
FWD(GetScrollInfo, 3, a[0], a[1], a[2]) FWD(SetScrollInfo, 4, a[0], a[1], a[2], a[3])
FWD(GetScrollPos, 2, a[0], a[1]) FWD(SetScrollPos, 4, a[0], a[1], a[2], a[3])
FWD(GetScrollRange, 4, a[0], a[1], a[2], a[3]) FWD(SetScrollRange, 5, a[0], a[1], a[2], a[3], a[4])
FWD(ShowScrollBar, 3, a[0], a[1], a[2]) FWD(EnableScrollBar, 3, a[0], a[1], a[2])

// ---------- property sheets ----------
struct Page { u32 psp, tmpl, hwnd = 0; std::string title; };
struct Sheet : Ctl { std::vector<Page> pages; u32 tab = 0, flags = 0; int cur = -1; Rc area; bool changed = false; };
static u32 page_new(u32 p) {
    u32 n = r32(p); if (n < 40 || n > 256) n = 40;
    u32 c = galloc(n); memcpy(gptr(c), gptr(p), n);
    if ((r32(c + 4) & PSP_USECALLBACK) && r32(c + 32)) guest_call(r32(c + 32), {0, PSPCB_ADDREF, c});
    return c;
}
static void page_free(u32 c) { if ((r32(c + 4) & PSP_USECALLBACK) && r32(c + 32)) guest_call(r32(c + 32), {0, PSPCB_RELEASE, c}); gfree(c); }
CC(CreatePropertySheetPageA, 1) { return okp(a[0]) ? page_new(a[0]) : 0; }
ALIAS("comctl32.dll", CreatePropertySheetPage, 1, CreatePropertySheetPageA)
CC(DestroyPropertySheetPage, 1) { if (!okp(a[0])) return 0; page_free(a[0]); return 1; }
static std::string rstr(u32 inst, u32 v) { return v < 0x10000 ? (v ? load_string(inst, v) : "") : S(v); }
static u32 psn(u32 sheet, u32 page, int code, u32 lp = 0) { return notify(sheet, code, 4, [&](u32 p) { w32(p + 12, lp); }, nullptr, page); }
static bool sheet_sel(u32 h, Sheet* s, int i) {
    if (i < 0 || i >= (int)s->pages.size()) return false;
    if (s->cur >= 0 && s->cur != i && s->pages[s->cur].hwnd) { if (psn(h, s->pages[s->cur].hwnd, PSN_KILLACTIVE)) { send(s->tab, TCM_SETCURSEL, s->cur); return false; } show(s->pages[s->cur].hwnd, SW_HIDE); }
    Page& p = s->pages[i];
    if (!p.hwnd) {
        u32 c = p.psp;
        if ((r32(c + 4) & PSP_USECALLBACK) && r32(c + 32) && !guest_call(r32(c + 32), {0, PSPCB_CREATE, c})) return false;
        p.hwnd = create_dialog(r32(c + 8), p.tmpl, h, r32(c + 24), c, false);
        Win* w = W(p.hwnd); if (!w) return false;
        if (!w->child()) guest_call(api_find("user32.dll", "SetParent"), {p.hwnd, h});
        w->style = (w->style & ~(WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_POPUP | DS_MODALFRAME)) | WS_CHILD | DS_CONTROL;
        w->exstyle = (w->exstyle & ~WS_EX_DLGMODALFRAME) | WS_EX_CONTROLPARENT;
        setpos(p.hwnd, 0, s->area.l, s->area.t, s->area.w(), s->area.h(), SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    s->cur = i; send(s->tab, TCM_SETCURSEL, i);
    psn(h, p.hwnd, PSN_SETACTIVE);
    show(p.hwnd, SW_SHOWNA);
    return true;
}
static bool sheet_apply(u32 h, Sheet* s, bool close) {
    if (s->cur >= 0 && psn(h, s->pages[s->cur].hwnd, PSN_KILLACTIVE)) return false;
    for (auto& p : s->pages) if (p.hwnd && psn(h, p.hwnd, PSN_APPLY, close)) return false;
    s->changed = true; enable(dlg_item(h, 0x3021), false); return true;
}
static u32 sheet_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; auto s = ctl<Sheet>(h);
    if (!s) return defproc(h, m, wp, lp);
    auto done = [&](u32 r) { if (w->dlg) { w->dlg->result = r; w->dlg->ended = true; } post(h, WM_NULL); };
    switch (m) {
    case WM_NOTIFY:
        if (r32(lp) == s->tab && (int)r32(lp + 8) == TCN_SELCHANGING) return 0;
        if (r32(lp) == s->tab && (int)r32(lp + 8) == TCN_SELCHANGE) { sheet_sel(h, s.get(), send(s->tab, TCM_GETCURSEL)); return 0; }
        break;
    case WM_COMMAND:
        switch (ulo16(wp)) {
        case IDOK: if (sheet_apply(h, s.get(), true)) done(1); return 0;
        case IDCANCEL:
            for (auto& p : s->pages) if (p.hwnd && psn(h, p.hwnd, PSN_QUERYCANCEL)) return 0;
            for (auto& p : s->pages) if (p.hwnd) psn(h, p.hwnd, PSN_RESET);
            done(s->changed); return 0;
        case 0x3021: sheet_apply(h, s.get(), false); return 0;
        }
        break;
    case WM_CLOSE: return sheet_proc(h, WM_COMMAND, IDCANCEL, 0);
    case PSM_SETCURSEL: return sheet_sel(h, s.get(), wp);
    case PSM_CHANGED: enable(dlg_item(h, 0x3021), true); return 1;
    case PSM_UNCHANGED: enable(dlg_item(h, 0x3021), false); return 0;
    case PSM_APPLY: return sheet_apply(h, s.get(), false);
    case PSM_GETTABCONTROL: return s->tab;
    case PSM_GETCURRENTPAGEHWND: return s->cur >= 0 ? s->pages[s->cur].hwnd : 0;
    case PSM_QUERYSIBLINGS: for (auto& p : s->pages) if (p.hwnd) if (u32 r = send(p.hwnd, m, wp, lp)) return r; return 0;
    case PSM_SETTITLEA: set_text(h, S(lp)); return 0;
    case PSM_PRESSBUTTON: post(h, WM_COMMAND, wp == 5 ? IDCANCEL : wp == 4 ? 0x3021 : IDOK); return 0;
    case PSM_CANCELTOCLOSE: case PSM_RESTARTWINDOWS: case PSM_REBOOTSYSTEM: case PSM_SETWIZBUTTONS: return 0;
    case PSM_ISDIALOGMESSAGE: { Msg mm = get_msg_at(lp); return is_dialog_msg(h, mm); }
    }
    return defproc(h, m, wp, lp);
}
CC(PropertySheetA, 1) {
    u32 p = a[0]; if (!okp(p)) return -1;
    ensure_init();
    auto s = std::make_shared<Sheet>(); s->flags = r32(p + 4);
    u32 owner = r32(p + 8), inst = r32(p + 12), n = r32(p + 24), arr = r32(p + 32);
    int mw = 200, mh = 100;
    for (u32 i = 0; i < n && i < 100; i++) {
        u32 c;
        if (s->flags & PSH_PROPSHEETPAGE) { c = page_new(arr); arr += r32(arr); } else c = r32(arr + 4 * i);
        if (!okp(c)) continue;
        Page pg; pg.psp = c; u32 fl = r32(c + 4), pi = r32(c + 8);
        pg.tmpl = (fl & PSP_DLGINDIRECT) ? r32(c + 12) : res_find(pi, 5, r32(c + 12), nullptr);
        if (!okp(pg.tmpl)) continue;
        bool ex = r16(pg.tmpl) == 1 && r16(pg.tmpl + 2) == 0xffff;
        u32 q = pg.tmpl + (ex ? 18 : 10);
        mw = std::max(mw, muldiv(r16(q + 4), 6, 4)); mh = std::max(mh, muldiv(r16(q + 6), 13, 8));
        q += 8;
        std::string cap;
        for (int k = 0; k < 3; k++) { if (r16(q) == 0xffff) q += 4; else { cap = wstr(q); while (r16(q)) q += 2; q += 2; } }
        pg.title = (fl & PSP_USETITLE) ? rstr(pi, r32(c + 20)) : cap;
        s->pages.push_back(pg);
    }
    if (s->pages.empty()) return -1;
    int cw = mw + 24, ch = mh + 34 + 44;
    u32 style = WS_POPUP | WS_CAPTION | WS_SYSMENU; Rc adj = nc_adjust(style, WS_EX_DLGMODALFRAME, false);
    int W_ = cw + adj.l + adj.r, H_ = ch + adj.t + adj.b;
    fit_desktop(W_, H_);
    std::string title = rstr(inst, r32(p + 20)); if (s->flags & PSH_PROPTITLE) title = "Properties for " + title;
    u32 h = mk("W98PropSheet", title, style, std::max(0, (g_screen_w - W_) / 2), std::max(0, (g_screen_h - H_) / 2), W_, H_, owner, 0);
    Win* w = W(h); if (!w) return -1;
    w->exstyle |= WS_EX_DLGMODALFRAME; w->ctl = s; w->dlg = std::make_shared<Dlg>(); w->dlg->modal = true;
    setpos(h, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    s->tab = mk("SysTabControl32", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 6, 6, mw + 12, mh + 34, h, 0x3020);
    send(s->tab, WM_SETFONT, def_font());
    for (size_t i = 0; i < s->pages.size(); i++) { GStr t(s->pages[i].title); GBuf b({TCIF_TEXT, 0, 0, t, 0, 0, 0}); send(s->tab, TCM_INSERTITEMA, i, b); }
    GBuf rc({6, 6, (u32)(mw + 18), (u32)(mh + 40)}); send(s->tab, TCM_ADJUSTRECT, 0, rc); s->area = getrc(rc);
    bool apply = !(s->flags & PSH_NOAPPLYNOW); int bx = cw - 6 - (apply ? 3 : 2) * 81;
    mk("Button", "OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, bx, ch - 30, 75, 23, h, IDOK);
    mk("Button", "Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, bx + 81, ch - 30, 75, 23, h, IDCANCEL);
    if (apply) mk("Button", "&Apply", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED, bx + 162, ch - 30, 75, 23, h, 0x3021);
    sheet_sel(h, s.get(), r32(p + 28) < s->pages.size() ? r32(p + 28) : 0);
    if ((s->flags & PSH_USECALLBACK) && r32(p + 36)) guest_call(r32(p + 36), {h, PSCB_INITIALIZED, 0});
    show(h, SW_SHOW);
    if (s->flags & PSH_MODELESS) return h;
    u32 own = w->owner; bool reen = W(own) && W(own)->enabled();
    if (reen) enable(own, false);
    auto d = w->dlg; u32 t0 = now_ms(); bool autod = !auto_accept().empty();
    while (!d->ended && W(h)) {
        Msg m;
        if (!peek_msg(m, 0, 0, 0, true)) {
            if (autod && now_ms() - t0 > 700) { autod = false; post(h, WM_COMMAND, IDOK); }
            wait_msg(autod ? 200 : 0xffffffff); continue;
        }
        if (m.msg == WM_QUIT) { cur->msgs.push_back(m); break; }
        if (!is_dialog_msg(h, m)) { translate(m); dispatch(m); }
    }
    if (reen) enable(own, true);
    u32 r = d->result;
    destroy_window(h);
    for (auto& pg : s->pages) page_free(pg.psp);
    if (W(own)) set_active(own);
    return r;
}
ALIAS("comctl32.dll", PropertySheet, 1, PropertySheetA)

void init_listview();
void init_comctl() {
    u32 cs = CS_DBLCLKS | CS_VREDRAW | CS_HREDRAW;
    reg_builtin("msctls_progress32", prog_proc, K_COMMON, cs);
    reg_builtin("msctls_trackbar32", track_proc, K_COMMON, cs);
    reg_builtin("msctls_updown32", ud_proc, K_COMMON, cs);
    reg_builtin("msctls_statusbar32", status_proc, K_COMMON, cs);
    reg_builtin("ToolbarWindow32", tb_proc, K_COMMON, cs);
    reg_builtin("SysTabControl32", tab_proc, K_COMMON, cs);
    reg_builtin("msctls_hotkey32", hot_proc, K_COMMON, cs);
    reg_builtin("tooltips_class32", tip_proc, K_COMMON, cs);
    reg_builtin("SysAnimate32", anim_proc, K_COMMON, cs);
    reg_builtin("W98PropSheet", sheet_proc, K_INTERNAL, cs)->brush = COLOR_BTNFACE + 1;
    init_listview();
}

}  // namespace ui

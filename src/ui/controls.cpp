// BUTTON, STATIC and SCROLLBAR controls.
#include "uiint.h"

namespace ui {

struct Btn : Ctl { int check = 0; bool pushed = false, cap = false; u32 img = 0, imgtype = 0; };

static bool is_radio(u32 t) { return t == BS_RADIOBUTTON || t == BS_AUTORADIOBUTTON; }
static bool is_check(u32 t) { return t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_3STATE || t == BS_AUTO3STATE; }

static void text_state(const Gfx& g, const std::string& s, Rc r, u32 fmt, u32 c, bool dis) {
    if (dis) { g.draw(s, r.off(1, 1), fmt, syscolor(COLOR_BTNHIGHLIGHT)); g.draw(s, r, fmt, syscolor(COLOR_BTNSHADOW)); }
    else g.draw(s, r, fmt, c);
}
static void btn_label(const Gfx& g, Win* w, Btn* b, Rc r, u32 halign, u32 c) {
    if (b->img && (w->style & (BS_ICON | BS_BITMAP))) {
        int iw = 32, ih = 32;
        if (b->imgtype == IMAGE_ICON) { if (Icon* i = icon_get(b->img)) { iw = i->img.w; ih = i->img.h; } draw_icon(g.dc, r.l + (r.w() - iw) / 2, r.t + (r.h() - ih) / 2, b->img); }
        else if (gdi_bitmap_size(b->img, iw, ih)) gdi_blit_bitmap(g.dc, r.l + (r.w() - iw) / 2, r.t + (r.h() - ih) / 2, b->img);
        return;
    }
    u32 ha = w->style & BS_CENTER, va = w->style & BS_VCENTER;
    u32 fmt = ha == BS_LEFT ? DT_LEFT : ha == BS_RIGHT ? DT_RIGHT : ha == BS_CENTER ? DT_CENTER : halign;
    Rc m = r; draw_text_calc(g, w->title, m, fmt | DT_CALCRECT | ((w->style & BS_MULTILINE) ? DT_WORDBREAK : DT_SINGLELINE), 0);
    int y = va == BS_TOP ? r.t : va == BS_BOTTOM ? r.b - m.h() : r.t + (r.h() - m.h()) / 2;
    text_state(g, w->title, {r.l, y, r.r, y + m.h()}, fmt | DT_NOCLIP | ((w->style & BS_MULTILINE) ? DT_WORDBREAK : DT_SINGLELINE), c, !w->enabled());
}
static void btn_paint(u32 h, u32 wp) {
    Win* w = W(h); auto b = ctl<Btn>(h);
    Gfx g = begin_paint(h, wp);
    u32 t = w->style & BS_TYPEMASK; Rc r = w->client();
    bool foc = g_focus == h, dis = !w->enabled();
    if (t == BS_OWNERDRAW) {
        ctl_colors(h, g.dc, WM_CTLCOLORBTN);
        u32 st = (b->pushed ? ODS_SELECTED : 0) | (dis ? ODS_DISABLED : 0) | (foc ? ODS_FOCUS : 0);
        draw_item(h, ODT_BUTTON, 0, ODA_DRAWENTIRE, st, g.dc, r, 0);
    } else if (t == BS_GROUPBOX) {
        Colors c = ctl_colors(h, g.dc, WM_CTLCOLORSTATIC);
        int th = g.th();
        g.edge({0, th / 2, r.r, r.b}, EDGE_ETCHED);
        if (!w->title.empty()) {
            int tw = std::min(g.tw(strip_amp(w->title)), r.r - 10);
            g.fill(6, 0, 10 + tw, th, c.bg);
            text_state(g, w->title, {8, 0, 8 + tw + 2, th}, DT_SINGLELINE, c.fg, dis);
        }
    } else if (t <= BS_DEFPUSHBUTTON || (w->style & BS_PUSHLIKE)) {
        bool down = b->pushed || (t > 1 && b->check);
        g.button(r, down, t == BS_DEFPUSHBUTTON);
        Rc in = r.inf(-3, -2); if (down) in = in.off(1, 1);
        btn_label(g, w, b.get(), in, DT_CENTER, syscolor(COLOR_BTNTEXT));
        if (foc) g.focus(r.inf(-4, -4));
    } else if (is_check(t) || is_radio(t)) {
        Colors c = ctl_colors(h, g.dc, WM_CTLCOLORSTATIC);
        g.fill(r, c.bg);
        bool right = w->style & BS_LEFTTEXT;
        int bx = right ? r.r - 13 : 0, by = (r.h() - 13) / 2;
        if ((w->style & BS_VCENTER) == BS_TOP) by = 0;
        g.check(bx, by, b->check, is_radio(t), dis, b->pushed);
        Rc tr = right ? Rc{0, 0, r.r - 17, r.b} : Rc{17, 0, r.r, r.b};
        btn_label(g, w, b.get(), tr, DT_LEFT, c.fg);
        if (foc && !w->title.empty()) {
            int tw = std::min(g.tw(strip_amp(w->title)) + 2, tr.w()), th = g.th();
            g.focus(xywh(tr.l - 1, (r.h() - th) / 2 - 1, tw + 1, th + 2));
        }
    }
    end_paint(h, g);
}
static void radio_group(u32 h) {
    Win* w = W(h); Win* p = w ? W(w->parent) : nullptr; if (!p) return;
    auto v = p->kids; int n = v.size(), i = std::find(v.begin(), v.end(), h) - v.begin();
    if (i >= n) return;
    int s = i; while (s > 0 && !(W(v[s])->style & WS_GROUP)) s--;
    for (int j = s; j < n; j++) {
        Win* c = W(v[j]); if (!c) continue;
        if (j > s && (c->style & WS_GROUP)) break;
        if (v[j] != h && c->kind == K_BUTTON && is_radio(c->style & 15)) send(v[j], BM_SETCHECK, 0);
    }
}
static void btn_click(u32 h) {
    Win* w = W(h); auto b = ctl<Btn>(h); if (!b) return;
    u32 t = w->style & 15;
    if (t == BS_AUTOCHECKBOX) send(h, BM_SETCHECK, !b->check);
    else if (t == BS_AUTO3STATE) send(h, BM_SETCHECK, (b->check + 1) % 3);
    else if (t == BS_AUTORADIOBUTTON) { radio_group(h); send(h, BM_SETCHECK, 1); }
    notify_cmd(h, BN_CLICKED);
}
static u32 btn_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto b = ctl<Btn>(h);
    u32 t = w->style & 15;
    if (!b) { b = std::make_shared<Btn>(); w->ctl = b; if (t == BS_GROUPBOX) w->backdrop = true; }
    switch (m) {
    case WM_NCCREATE: w->style = (w->style & ~WS_BORDER); return defproc(h, m, wp, lp);
    case WM_ERASEBKGND:
        if (t == BS_OWNERDRAW && g_ui) { Colors c = ctl_colors(h, wp, WM_CTLCOLORBTN); fill_brush(wp, w->client(), c.brush, c.bg); }
        return 1;
    case WM_PAINT: case WM_PRINTCLIENT: btn_paint(h, wp); return 0;
    case WM_NCHITTEST: if (t == BS_GROUPBOX) return HTTRANSPARENT; break;
    case WM_GETDLGCODE:
        switch (t) {
        case BS_PUSHBUTTON: return DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON;
        case BS_DEFPUSHBUTTON: return DLGC_BUTTON | DLGC_DEFPUSHBUTTON;
        case BS_RADIOBUTTON: case BS_AUTORADIOBUTTON: return DLGC_BUTTON | DLGC_RADIOBUTTON;
        case BS_GROUPBOX: return DLGC_STATIC;
        }
        return DLGC_BUTTON;
    case WM_LBUTTONDBLCLK:
        if ((w->style & BS_NOTIFY) || is_radio(t) || t == BS_OWNERDRAW) { notify_cmd(h, BN_DOUBLECLICKED); return 0; }
        [[fallthrough]];
    case WM_LBUTTONDOWN:
        if (t == BS_GROUPBOX) return 0;
        b->cap = true; set_capture(h); set_focus(h);
        if (!W(h)) return 0;
        send(h, BM_SETSTATE, 1); return 0;
    case WM_MOUSEMOVE:
        if (b->cap) { bool in = w->client().in(lo16(lp), hi16(lp)); if (in != b->pushed) send(h, BM_SETSTATE, in); }
        return 0;
    case WM_LBUTTONUP:
        if (b->cap) {
            bool in = b->pushed; b->cap = false; send(h, BM_SETSTATE, 0);
            if (g_capture == h) release_capture();
            if (in) btn_click(h);
        }
        return 0;
    case WM_CAPTURECHANGED: case WM_CANCELMODE: if (b->cap) { b->cap = false; b->pushed = false; invalidate(h); } break;
    case WM_KEYDOWN: if (wp == VK_SPACE && !b->cap) { b->cap = true; set_capture(h); send(h, BM_SETSTATE, 1); } return 0;
    case WM_KEYUP:
        if (wp == VK_SPACE && b->cap) { b->cap = false; send(h, BM_SETSTATE, 0); if (g_capture == h) release_capture(); btn_click(h); }
        return 0;
    case WM_CHAR:
        if (is_check(t) && (wp == '+' || wp == '=' || wp == '-')) { bool want = wp != '-'; if ((bool)b->check != want) btn_click(h); }
        return 0;
    case WM_SETFOCUS: invalidate(h); if (w->style & BS_NOTIFY) notify_cmd(h, BN_SETFOCUS); return 0;
    case WM_KILLFOCUS:
        if (b->cap) { b->cap = false; if (g_capture == h) release_capture(); }
        b->pushed = false; invalidate(h);
        if (w->style & BS_NOTIFY) notify_cmd(h, BN_KILLFOCUS);
        return 0;
    case WM_ENABLE: case WM_SETFONT: if (m == WM_SETFONT) w->font = wp; invalidate(h); return 0;
    case WM_GETFONT: return w->font;
    case WM_SETTEXT: w->title = S(lp); invalidate(h); if (t == BS_GROUPBOX && w->parent) invalidate(w->parent, &w->wr); return 1;
    case BM_GETCHECK: return b->check;
    case BM_SETCHECK:
        if (t <= BS_DEFPUSHBUTTON || t == BS_GROUPBOX) return 0;
        if (t != BS_3STATE && t != BS_AUTO3STATE && wp > 1) wp = 1;
        if (is_radio(t)) { if (wp) w->style |= WS_TABSTOP; else w->style &= ~WS_TABSTOP; }
        if (b->check != (int)wp) { b->check = wp; invalidate(h); }
        return 0;
    case BM_GETSTATE: return b->check | (b->pushed ? 4 : 0) | (g_focus == h ? 8 : 0);
    case BM_SETSTATE: if (b->pushed != (wp != 0)) { b->pushed = wp != 0; invalidate(h); } return 0;
    case BM_SETSTYLE: w->style = (w->style & ~0xffffu) | (wp & 0xffff); if (lp) invalidate(h); return 0;
    case BM_CLICK: send(h, WM_LBUTTONDOWN, 0, 0); send(h, WM_LBUTTONUP, 0, 0); return 0;
    case BM_GETIMAGE: return b->img;
    case BM_SETIMAGE: { u32 o = b->img; b->img = lp; b->imgtype = wp; invalidate(h); return o; }
    }
    return defproc(h, m, wp, lp);
}

// ---------- STATIC ----------
struct Stat : Ctl { u32 img = 0; };
static void stat_size(u32 h) {
    Win* w = W(h); auto s = ctl<Stat>(h); if (!s || !s->img) return;
    u32 t = w->style & SS_TYPEMASK;
    if ((w->style & SS_CENTERIMAGE) || (w->style & SS_REALSIZECONTROL)) return;
    int iw = 0, ih = 0;
    if (t == SS_ICON) { if (Icon* i = icon_get(s->img)) { iw = i->img.w; ih = i->img.h; } }
    else if (t == SS_BITMAP) gdi_bitmap_size(s->img, iw, ih);
    if (iw <= 0 || ih <= 0) return;
    Rc a = nc_adjust(w->style, w->exstyle, false);
    iw += a.l + a.r; ih += a.t + a.b;
    if (iw != w->wr.w() || ih != w->wr.h()) setpos(h, 0, 0, 0, iw, ih, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void stat_paint(u32 h, u32 wp) {
    Win* w = W(h); auto s = ctl<Stat>(h);
    Gfx g = begin_paint(h, wp);
    u32 t = w->style & SS_TYPEMASK; Rc r = w->client();
    switch (t) {
    case SS_LEFT: case SS_CENTER: case SS_RIGHT: case SS_LEFTNOWORDWRAP: case SS_SIMPLE: {
        Colors c = ctl_colors(h, g.dc, WM_CTLCOLORSTATIC);
        if (t != SS_SIMPLE) fill_brush(g.dc, r, c.brush, c.bg);
        u32 fmt = t == SS_CENTER ? DT_CENTER : t == SS_RIGHT ? DT_RIGHT : DT_LEFT;
        fmt |= DT_EXPANDTABS;
        if (t <= SS_RIGHT) fmt |= DT_WORDBREAK;
        if (w->style & SS_NOPREFIX) fmt |= DT_NOPREFIX;
        if (w->style & SS_EDITCONTROL) fmt |= DT_EDITCONTROL;
        if ((w->style & SS_ELLIPSISMASK)) fmt = (fmt & ~DT_WORDBREAK) | DT_SINGLELINE | DT_END_ELLIPSIS;
        if (w->style & SS_CENTERIMAGE) fmt = (fmt & ~DT_WORDBREAK) | DT_SINGLELINE | DT_VCENTER;
        if (t == SS_SIMPLE) fmt = DT_SINGLELINE | DT_NOPREFIX;
        text_state(g, w->title, r, fmt, c.fg, !w->enabled());
        break;
    }
    case SS_ICON: if (Icon* i = icon_get(s->img)) {
        if (w->style & SS_CENTERIMAGE) draw_icon(g.dc, (r.w() - i->img.w) / 2, (r.h() - i->img.h) / 2, s->img); else draw_icon(g.dc, 0, 0, s->img);
    } break;
    case SS_BITMAP: if (s->img) {
        int iw = 0, ih = 0; gdi_bitmap_size(s->img, iw, ih);
        if (w->style & SS_CENTERIMAGE) {
            Colors c = ctl_colors(h, g.dc, WM_CTLCOLORSTATIC); g.fill(r, c.bg);
            gdi_blit_bitmap(g.dc, (r.w() - iw) / 2, (r.h() - ih) / 2, s->img);
        } else if ((w->style & SS_REALSIZECONTROL) && (iw != r.w() || ih != r.h())) blit(g.dc, 0, 0, r.w(), r.h(), s->img, 0, 0, iw, ih);
        else gdi_blit_bitmap(g.dc, 0, 0, s->img);
    } break;
    case SS_BLACKRECT: g.fill(r, syscolor(COLOR_3DDKSHADOW)); break;
    case SS_GRAYRECT: g.fill(r, syscolor(COLOR_3DSHADOW)); break;
    case SS_WHITERECT: g.fill(r, syscolor(COLOR_3DHIGHLIGHT)); break;
    case SS_BLACKFRAME: g.frame(r, syscolor(COLOR_3DDKSHADOW)); break;
    case SS_GRAYFRAME: g.frame(r, syscolor(COLOR_3DSHADOW)); break;
    case SS_WHITEFRAME: g.frame(r, syscolor(COLOR_3DHIGHLIGHT)); break;
    case SS_ETCHEDHORZ: g.edge(r, EDGE_ETCHED, BF_TOP); break;
    case SS_ETCHEDVERT: g.edge(r, EDGE_ETCHED, BF_LEFT); break;
    case SS_ETCHEDFRAME: g.edge(r, EDGE_ETCHED, BF_RECT); break;
    case SS_OWNERDRAW: ctl_colors(h, g.dc, WM_CTLCOLORSTATIC); draw_item(h, ODT_STATIC, 0, ODA_DRAWENTIRE, w->enabled() ? 0 : ODS_DISABLED, g.dc, r, 0); break;
    }
    end_paint(h, g);
}
static u32 stat_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto s = ctl<Stat>(h);
    if (!s) { s = std::make_shared<Stat>(); w->ctl = s; }
    u32 t = w->style & SS_TYPEMASK;
    switch (m) {
    case WM_NCCREATE: {
        if (w->style & SS_SUNKEN) w->exstyle |= WS_EX_STATICEDGE;
        if (t == SS_ICON || t == SS_BITMAP || t >= SS_BLACKRECT) w->backdrop = true;
        u32 nm = r32(lp + 36);
        if (t == SS_ICON || t == SS_BITMAP) {
            w->title.clear();
            if (okp(nm) && r8(nm) == 0xff) nm = r16(nm + 1);
            else if (okp(nm) && !r8(nm)) nm = 0;
            if (nm) s->img = t == SS_ICON ? load_icon(w->inst, nm, false) : load_bitmap(w->inst, nm);
            return 1;
        }
        break;
    }
    case WM_CREATE: stat_size(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: stat_paint(h, wp); return 0;
    case WM_NCHITTEST: return (w->style & SS_NOTIFY) ? HTCLIENT : HTTRANSPARENT;
    case WM_GETDLGCODE: return DLGC_STATIC;
    case WM_LBUTTONDOWN: if (w->style & SS_NOTIFY) notify_cmd(h, STN_CLICKED); return 0;
    case WM_LBUTTONDBLCLK: if (w->style & SS_NOTIFY) notify_cmd(h, STN_DBLCLK); return 0;
    case WM_ENABLE: invalidate(h); if (w->style & SS_NOTIFY) notify_cmd(h, wp ? STN_ENABLE : STN_DISABLE); return 0;
    case WM_SETTEXT: if (t != SS_ICON && t != SS_BITMAP) { w->title = S(lp); invalidate(h); if (t == SS_SIMPLE && w->parent) invalidate(w->parent, &w->wr); } return 1;
    case WM_SETFONT: w->font = wp; if (lp) invalidate(h); return 0;
    case WM_GETFONT: return w->font;
    case STM_SETICON: case STM_SETIMAGE: { u32 o = s->img; s->img = m == STM_SETICON ? wp : lp; stat_size(h); invalidate(h); return o; }
    case STM_GETICON: case STM_GETIMAGE: return s->img;
    }
    return defproc(h, m, wp, lp);
}

// ---------- SCROLLBAR ----------
static u32 sb_call(const char* n, std::initializer_list<u32> a) { return guest_call(api_find("user32.dll", n), a); }
static u32 sb_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    bool vert = w->style & SBS_VERT; Scroll& s = w->sb[SB_CTL];
    switch (m) {
    case WM_CREATE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: {
        Gfx g = begin_paint(h, wp);
        if (w->style & (SBS_SIZEBOX | SBS_SIZEGRIP)) draw_frame_control(g, w->client(), DFC_SCROLL, DFCS_SCROLLSIZEGRIP);
        else draw_scroll(g, w->client(), s, vert, !w->enabled());
        end_paint(h, g); return 0;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        if (w->style & WS_TABSTOP) set_focus(h);
        track_scroll(h, SB_CTL, screen_client(h), vert, g_mx, g_my); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_KEYDOWN: {
        int c = -1;
        switch (wp) { case VK_UP: case VK_LEFT: c = SB_LINEUP; break; case VK_DOWN: case VK_RIGHT: c = SB_LINEDOWN; break;
        case VK_PRIOR: c = SB_PAGEUP; break; case VK_NEXT: c = SB_PAGEDOWN; break; case VK_HOME: c = SB_TOP; break; case VK_END: c = SB_BOTTOM; break; }
        if (c >= 0) { send(w->parent, vert ? WM_VSCROLL : WM_HSCROLL, c, h); send(w->parent, vert ? WM_VSCROLL : WM_HSCROLL, SB_ENDSCROLL, h); }
        return 0;
    }
    case WM_ENABLE: invalidate(h); return 0;
    case SBM_SETPOS: return sb_call("SetScrollPos", {h, SB_CTL, wp, lp});
    case SBM_GETPOS: return s.pos;
    case SBM_SETRANGE: case SBM_SETRANGEREDRAW: { int o = s.pos; sb_call("SetScrollRange", {h, SB_CTL, wp, lp, 1}); return o; }
    case SBM_GETRANGE: if (wp) w32(wp, s.lo); if (lp) w32(lp, s.hi); return 0;
    case SBM_ENABLE_ARROWS: return sb_call("EnableScrollBar", {h, SB_CTL, wp});
    case SBM_SETSCROLLINFO: return sb_call("SetScrollInfo", {h, SB_CTL, lp, wp});
    case SBM_GETSCROLLINFO: return sb_call("GetScrollInfo", {h, SB_CTL, lp});
    }
    return defproc(h, m, wp, lp);
}

void init_controls() {
    reg_builtin("Button", btn_proc, K_BUTTON, CS_DBLCLKS | CS_PARENTDC | CS_VREDRAW | CS_HREDRAW, 4);
    reg_builtin("Static", stat_proc, K_STATIC, CS_DBLCLKS | CS_PARENTDC, 8);
    reg_builtin("ScrollBar", sb_proc, K_SCROLL, CS_DBLCLKS | CS_PARENTDC | CS_VREDRAW | CS_HREDRAW, 4);
}

}  // namespace ui

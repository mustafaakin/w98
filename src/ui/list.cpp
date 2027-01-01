// LISTBOX and COMBOBOX controls.
#include "uiint.h"

namespace ui {

struct Item { std::string s; u32 data = 0; bool sel = false; int h = 0; };
struct List : Ctl {
    std::vector<Item> it;
    int cur = -1, top = 0, anchor = 0, ih = 13, hext = 0, colw = 0;
    bool fixed = false, drag = false, vscroll = false;
    u32 combo = 0;
    std::vector<int> tabs;
    int n() const { return it.size(); }
    bool ok(int i) const { return i >= 0 && i < n(); }
};
struct Combo : Ctl { u32 edit = 0, list = 0; int droph = 100, dropw = 0, selh = 15, orig = -1; bool dropped = false, ext = false; };

static bool od(Win* w) { return w->style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE); }
static bool strs(Win* w) { return !od(w) || (w->style & LBS_HASSTRINGS); }
static bool msel(Win* w) { return w->style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL); }
static int itemh(Win* w, List* l, int i) { return (w->style & LBS_OWNERDRAWVARIABLE) && l->ok(i) && l->it[i].h > 0 ? l->it[i].h : std::max(1, l->ih); }
static int page(Win* w, List* l) { return std::max(1, w->ch() / std::max(1, l->ih)); }
static u32 owner_of(Win* w, List* l) { if (l->combo) { Win* c = W(l->combo); return c ? c->parent : 0; } return w->parent; }
static u32 id_of(Win* w, List* l) { if (l->combo) { Win* c = W(l->combo); return c ? c->id : 0; } return w->id; }
static void lnotify(Win* w, List* l, u32 code) {
    if (l->combo) send(l->combo, WM_COMMAND, mklong(1000, code), w->hwnd);
    else if ((w->style & LBS_NOTIFY) || code >= LBN_SETFOCUS) notify_cmd(w->hwnd, code);
}
static void lscroll(Win* w, List* l) {
    int pg = page(w, l);
    l->top = std::clamp(l->top, 0, std::max(0, l->n() - pg));
    if (l->vscroll && !(w->style & LBS_MULTICOLUMN)) set_scroll(w->hwnd, SB_VERT, 0, std::max(0, l->n() - 1), pg, l->top);
    invalidate(w->hwnd);
}
static void lshow(Win* w, List* l, int i) {
    if (!l->ok(i)) return;
    int pg = page(w, l);
    if (i < l->top) l->top = i; else if (i >= l->top + pg) l->top = i - pg + 1;
    lscroll(w, l);
}
static int measure(Win* w, List* l, u32 type, int i, u32 data, int def) {
    GBuf b({type, id_of(w, l), (u32)i, (u32)w->cw(), (u32)def, data});
    send(owner_of(w, l), WM_MEASUREITEM, id_of(w, l), b);
    return b[4] > 0 && b[4] < 2000 ? b[4] : def;
}
static void ldraw(Win* w, List* l, u32 dc, int i, u32 st, const Rc& r, u32 data) {
    if (l->combo) {
        Win* c = W(l->combo); if (!c) return;
        u32 saved = G("SaveDC", {dc});
        GBuf b({ODT_COMBOBOX, c->id, (u32)i, ODA_DRAWENTIRE, st, c->hwnd, dc, (u32)r.l, (u32)r.t, (u32)r.r, (u32)r.b, data});
        send(c->parent, WM_DRAWITEM, c->id, b);
        if (saved) G("RestoreDC", {dc, saved});
    } else draw_item(w->hwnd, ODT_LISTBOX, i, ODA_DRAWENTIRE, st, dc, r, data);
}
static void ltext(const Gfx& g, Win* w, List* l, int x, int y, const std::string& s, u32 c) {
    if (!(w->style & LBS_USETABSTOPS) || s.find('\t') == s.npos) { g.text(x, y, s, c); return; }
    size_t i = 0; int cx = x;
    for (;;) {
        size_t e = s.find('\t', i); std::string p = s.substr(i, e == s.npos ? e : e - i);
        g.text(cx, y, p, c); cx += g.tw(p);
        if (e == s.npos) break;
        int nx = -1;
        if (l->tabs.size() > 1) for (int t : l->tabs) if (t * 3 / 2 > cx - x) { nx = t * 3 / 2; break; }
        if (nx < 0) { int st = l->tabs.size() == 1 ? std::max(4, l->tabs[0] * 3 / 2) : 48; nx = ((cx - x) / st + 1) * st; }
        cx = x + nx; i = e + 1;
    }
}
static void lpaint(u32 h, u32 wp) {
    Win* w = W(h); auto sp = ctl<List>(h); List* l = sp.get();
    Gfx g = begin_paint(h, wp);
    Colors c;
    if (l->combo) { c = {syscolor(COLOR_WINDOWTEXT), syscolor(COLOR_WINDOW), 0}; c.brush = send(owner_of(w, l), WM_CTLCOLORLISTBOX, g.dc, h); c.bg = brush_color(c.brush, c.bg); }
    else c = ctl_colors(h, g.dc, WM_CTLCOLORLISTBOX);
    g.fill(w->client(), c.bg);
    bool foc = g_focus == h || (l->combo && w->kind == K_COMBOLBOX);
    int y = 0, x = 0, cw = (w->style & LBS_MULTICOLUMN) ? (l->colw ? l->colw : 100) : w->cw();
    for (int i = l->top; i < l->n(); i++) {
        int ih = itemh(w, l, i);
        if (y + ih > w->ch() && (w->style & LBS_MULTICOLUMN) && y > 0) { y = 0; x += cw; if (x >= w->cw()) break; }
        if (y >= w->ch()) break;
        Rc r = xywh(x, y, cw, ih);
        bool sel = msel(w) ? l->it[i].sel : i == l->cur;
        if (w->style & LBS_NOSEL) sel = false;
        if (od(w)) ldraw(w, l, g.dc, i, (sel ? ODS_SELECTED : 0) | (foc && i == l->cur ? ODS_FOCUS : 0) | (w->enabled() ? 0 : ODS_DISABLED), r, l->it[i].data);
        else {
            if (sel) g.fill(r, syscolor(COLOR_HIGHLIGHT));
            ltext(g, w, l, x + 2, y + (ih - g.th()) / 2, l->it[i].s, !w->enabled() ? syscolor(COLOR_GRAYTEXT) : sel ? syscolor(COLOR_HIGHLIGHTTEXT) : c.fg);
            if (foc && i == l->cur && msel(w)) g.focus(r);
        }
        y += ih;
    }
    end_paint(h, g);
}
static int lhit(Win* w, List* l, int x, int y) {
    if (w->style & LBS_MULTICOLUMN) return l->top + (x / (l->colw ? l->colw : 100)) * page(w, l) + y / std::max(1, l->ih);
    if (y < 0) return l->top - 1;
    int cy = 0;
    for (int i = l->top; i < l->n(); i++) { cy += itemh(w, l, i); if (y < cy) return i; }
    return l->n();
}
static int lfind(Win* w, List* l, int start, u32 what, bool exact) {
    int n = l->n(); if (!n) return -1;
    std::string k = strs(w) ? lower(S(what)) : "";
    for (int j = 1; j <= n; j++) {
        int i = ((start < 0 || start >= n ? -1 : start) + j) % n;
        if (!strs(w)) { if (l->it[i].data == what) return i; continue; }
        std::string s = lower(l->it[i].s);
        if (exact ? s == k : s.starts_with(k)) return i;
    }
    return -1;
}
static void ldel(Win* w, List* l, int i) {
    if (od(w)) {
        { GBuf b({l->combo ? ODT_COMBOBOX : ODT_LISTBOX, id_of(w, l), (u32)i, l->combo ? l->combo : w->hwnd, l->it[i].data}); send(owner_of(w, l), WM_DELETEITEM, id_of(w, l), b); }
    }
}
static int linsert(Win* w, List* l, int at, u32 p, bool sorted) {
    Item it;
    if (strs(w)) it.s = S(p); else it.data = p;
    if (sorted && (w->style & LBS_SORT)) {
        at = 0;
        if (strs(w)) { std::string k = lower(it.s); while (at < l->n() && lower(l->it[at].s) <= k) at++; }
        else for (; at < l->n(); at++) {
            GBuf b({l->combo ? ODT_COMBOBOX : ODT_LISTBOX, id_of(w, l), l->combo ? l->combo : w->hwnd, (u32)-1, p, (u32)at, l->it[at].data, 0x409});
            if ((s32)send(owner_of(w, l), WM_COMPAREITEM, id_of(w, l), b) < 0) break;
        }
    }
    if (at < 0 || at > l->n()) at = l->n();
    if (w->style & LBS_OWNERDRAWVARIABLE) it.h = measure(w, l, l->combo ? ODT_COMBOBOX : ODT_LISTBOX, at, it.data, l->ih);
    l->it.insert(l->it.begin() + at, it);
    if (l->cur >= at) l->cur++;
    lscroll(w, l);
    return at;
}
static void lselect(Win* w, List* l, int i, bool notify_, u32 keys = 0) {
    if (!l->ok(i)) return;
    int old = l->cur;
    if (w->style & LBS_EXTENDEDSEL) {
        if (keys & MK_SHIFT) { for (int k = 0; k < l->n(); k++) l->it[k].sel = k >= std::min(l->anchor, i) && k <= std::max(l->anchor, i); }
        else if (keys & MK_CONTROL) { l->it[i].sel = !l->it[i].sel; l->anchor = i; }
        else { for (auto& x : l->it) x.sel = false; l->it[i].sel = true; l->anchor = i; }
        l->cur = i;
    } else if (w->style & LBS_MULTIPLESEL) { l->cur = i; if (keys & MK_LBUTTON) l->it[i].sel = !l->it[i].sel; else notify_ = false; }
    else { l->cur = i; if (old == i) notify_ = false; }
    lshow(w, l, i);
    if (notify_) lnotify(w, l, LBN_SELCHANGE);
}
static void lfit(Win* w, List* l) {
    if ((w->style & (LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWVARIABLE)) || l->combo || l->ih <= 0) return;
    int extra = w->wr.h() - w->ch(), n = w->ch() / l->ih;
    if (n > 0 && n * l->ih != w->ch()) setpos(w->hwnd, 0, 0, 0, w->wr.w(), n * l->ih + extra, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void combo_close(u32 h, bool accept);

static u32 list_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto sp = ctl<List>(h);
    if (!sp) { sp = std::make_shared<List>(); w->ctl = sp; }
    List* l = sp.get(); int i = wp;
    switch (m) {
    case WM_NCCREATE:
        l->vscroll = w->style & WS_VSCROLL;
        if (w->style & LBS_COMBOBOX) l->combo = r32(lp);
        if (!(w->style & LBS_DISABLENOSCROLL)) w->style &= ~(WS_VSCROLL | WS_HSCROLL);
        if ((w->style & WS_BORDER) && !l->combo) { w->style &= ~WS_BORDER; w->exstyle |= WS_EX_CLIENTEDGE; }
        return 1;
    case WM_CREATE:
        l->ih = Gfx(measure_dc(), w->font).th();
        if (w->style & LBS_OWNERDRAWFIXED) { l->ih = measure(w, l, l->combo ? ODT_COMBOBOX : ODT_LISTBOX, 0, 0, l->ih); l->fixed = true; }
        lfit(w, l); return 0;
    case WM_DESTROY: for (int k = 0; k < l->n(); k++) ldel(w, l, k); l->it.clear(); return 0;
    case WM_SIZE: lscroll(w, l); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: lpaint(h, wp); return 0;
    case WM_SETFONT: w->font = wp; if (!l->fixed) { l->ih = Gfx(measure_dc(), wp).th(); lfit(w, l); } lscroll(w, l); return 0;
    case WM_GETFONT: return w->font;
    case WM_ENABLE: invalidate(h); return 0;
    case WM_SETFOCUS: invalidate(h); lnotify(w, l, LBN_SETFOCUS); return 0;
    case WM_KILLFOCUS: invalidate(h); lnotify(w, l, LBN_KILLFOCUS); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_MOUSEACTIVATE: if (l->combo) return MA_NOACTIVATE; break;
    case LB_ADDSTRING: return linsert(w, l, -1, lp, true);
    case LB_ADDFILE: return linsert(w, l, -1, lp, true);
    case LB_INSERTSTRING: if (i < -1 || i > l->n()) return LB_ERR; return linsert(w, l, i, lp, false);
    case LB_DELETESTRING:
        if (!l->ok(i)) return LB_ERR;
        ldel(w, l, i); if (!l->ok(i)) return LB_ERR;
        l->it.erase(l->it.begin() + i);
        if (l->cur == i) l->cur = -1; else if (l->cur > i) l->cur--;
        lscroll(w, l); return l->n();
    case LB_RESETCONTENT: for (int k = 0; k < l->n(); k++) ldel(w, l, k); l->it.clear(); l->cur = -1; l->top = 0; l->anchor = 0; lscroll(w, l); return 0;
    case LB_DIR: {
        std::string s = lower(S(lp)); int last = LB_ERR;
        for (auto& e : vfs_list(vfs_cwd())) {
            std::string n;
            if (e.dir) { if (!(wp & DDL_DIRECTORY)) continue; n = "[" + e.name + "]"; }
            else { if (wp & DDL_EXCLUSIVE) continue; if (s != "*.*" && s != "*" && s.size() > 1 && s[0] == '*' && !lower(e.name).ends_with(s.substr(1))) continue; n = e.name; }
            GStr g(n); last = linsert(w, l, -1, g, true);
        }
        return last;
    }
    case LB_GETCOUNT: return l->n();
    case LB_SETCOUNT: l->it.resize(std::min<u32>(wp, 100000)); lscroll(w, l); return 0;
    case LB_INITSTORAGE: return wp;
    case LB_GETCURSEL: return l->cur;
    case LB_SETCURSEL:
        if (msel(w)) return LB_ERR;
        if (!l->ok(i)) { l->cur = -1; invalidate(h); return LB_ERR; }
        l->cur = i; lshow(w, l, i); return i;
    case LB_GETSEL: if (!l->ok(i)) return LB_ERR; return msel(w) ? l->it[i].sel : l->cur == i;
    case LB_SETSEL:
        if (!msel(w)) return LB_ERR;
        if ((int)lp == -1) { for (auto& x : l->it) x.sel = wp != 0; invalidate(h); return 0; }
        if (!l->ok(lp)) return LB_ERR;
        l->it[lp].sel = wp != 0; if (wp) { l->cur = l->anchor = lp; lshow(w, l, lp); } invalidate(h); return 0;
    case LB_GETSELCOUNT: { if (!msel(w)) return LB_ERR; int n = 0; for (auto& x : l->it) n += x.sel; return n; }
    case LB_GETSELITEMS: { if (!msel(w)) return LB_ERR; int n = 0; for (int k = 0; k < l->n() && n < i; k++) if (l->it[k].sel) w32(lp + 4 * n++, k); return n; }
    case LB_SELITEMRANGE: case LB_SELITEMRANGEEX: {
        if (!msel(w)) return LB_ERR;
        int a = m == LB_SELITEMRANGE ? ulo16(lp) : (int)wp, b = m == LB_SELITEMRANGE ? uhi16(lp) : (int)lp;
        bool on = m == LB_SELITEMRANGE ? wp != 0 : a <= b; if (a > b) std::swap(a, b);
        for (int k = std::max(0, a); k <= b && k < l->n(); k++) l->it[k].sel = on;
        invalidate(h); return 0;
    }
    case LB_GETTEXT:
        if (!l->ok(i)) return LB_ERR;
        if (!strs(w)) { w32(lp, l->it[i].data); return 4; }
        return putstr(lp, l->it[i].s, l->it[i].s.size() + 1);
    case LB_GETTEXTLEN: if (!l->ok(i)) return LB_ERR; return strs(w) ? l->it[i].s.size() : 4;
    case LB_GETITEMDATA: return l->ok(i) ? l->it[i].data : LB_ERR;
    case LB_SETITEMDATA: if (!l->ok(i)) return LB_ERR; l->it[i].data = lp; return 1;
    case LB_FINDSTRING: return lfind(w, l, i, lp, false);
    case LB_FINDSTRINGEXACT: return lfind(w, l, i, lp, true);
    case LB_SELECTSTRING: { int k = lfind(w, l, i, lp, false); if (k >= 0) { l->cur = k; lshow(w, l, k); } return k; }
    case LB_GETTOPINDEX: return l->top;
    case LB_SETTOPINDEX: l->top = i; lscroll(w, l); return 0;
    case LB_GETITEMRECT: {
        if (!l->ok(i) && !(i == 0 && !l->n())) return LB_ERR;
        int y = 0;
        if (i >= l->top) for (int k = l->top; k < i; k++) y += itemh(w, l, k); else y = (i - l->top) * l->ih;
        putrc(lp, {0, y, w->cw(), y + itemh(w, l, i)}); return 1;
    }
    case LB_SETITEMHEIGHT: if (w->style & LBS_OWNERDRAWVARIABLE) { if (l->ok(i)) l->it[i].h = ulo16(lp); } else { l->ih = std::max(1, ulo16(lp)); l->fixed = true; } lscroll(w, l); return 0;
    case LB_GETITEMHEIGHT: return itemh(w, l, i);
    case LB_SETCARETINDEX: if (!l->ok(i)) return LB_ERR; l->cur = i; lshow(w, l, i); return 0;
    case LB_GETCARETINDEX: return std::max(0, l->cur);
    case LB_SETANCHORINDEX: l->anchor = i; return 0;
    case LB_GETANCHORINDEX: return l->anchor;
    case LB_SETTABSTOPS: l->tabs.clear(); for (int k = 0; k < i && okp(lp); k++) l->tabs.push_back(r32(lp + 4 * k)); return 1;
    case LB_GETHORIZONTALEXTENT: return l->hext;
    case LB_SETHORIZONTALEXTENT: l->hext = i; return 0;
    case LB_SETCOLUMNWIDTH: l->colw = i; invalidate(h); return 0;
    case LB_GETLOCALE: case LB_SETLOCALE: return 0x409;
    case LB_ITEMFROMPOINT: { int k = lhit(w, l, lo16(lp), hi16(lp)); bool out = !l->ok(k) || !w->client().in(lo16(lp), hi16(lp)); return mklong(std::clamp(k, 0, std::max(0, l->n() - 1)), out); }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        int x = lo16(lp), y = hi16(lp);
        if (w->kind == K_COMBOLBOX) {
            if (!w->client().in(x, y)) {
                Rc s = screen_rect(h);
                if (s.in(g_mx, g_my) && (w->style & WS_VSCROLL)) { release_capture(); track_scroll(h, SB_VERT, {s.r - 17, s.t + 1, s.r - 1, s.b - 1}, true, g_mx, g_my); if (W(h) && w->vis()) set_capture(h); }
                else combo_close(l->combo, false);
                return 0;
            }
            l->drag = true; int k = lhit(w, l, x, y); if (l->ok(k)) { l->cur = k; invalidate(h); }
            return 0;
        }
        if (g_focus != h) set_focus(h);
        if (!W(h)) return 0;
        int k = lhit(w, l, x, y);
        if (m == WM_LBUTTONDBLCLK) { if (l->ok(k)) lnotify(w, l, LBN_DBLCLK); return 0; }
        if (!l->ok(k)) return 0;
        l->drag = true; set_capture(h);
        lselect(w, l, k, true, wp | MK_LBUTTON); return 0;
    }
    case WM_MOUSEMOVE: {
        int x = lo16(lp), y = hi16(lp);
        if (w->kind == K_COMBOLBOX) { if (w->client().in(x, y)) { int k = lhit(w, l, x, y); if (l->ok(k) && k != l->cur) { l->cur = k; invalidate(h); } } return 0; }
        if (l->drag && !msel(w) && l->n()) lselect(w, l, std::clamp(lhit(w, l, x, y), 0, l->n() - 1), true);
        return 0;
    }
    case WM_LBUTTONUP:
        if (w->kind == K_COMBOLBOX) {
            if (w->client().in(lo16(lp), hi16(lp)) && l->ok(lhit(w, l, lo16(lp), hi16(lp)))) combo_close(l->combo, true);
            l->drag = false; return 0;
        }
        if (l->drag) { l->drag = false; release_capture(); }
        return 0;
    case WM_CAPTURECHANGED: l->drag = false; return 0;
    case WM_VSCROLL: {
        int pg = page(w, l);
        switch (ulo16(wp)) {
        case SB_LINEUP: l->top--; break; case SB_LINEDOWN: l->top++; break; case SB_PAGEUP: l->top -= pg; break; case SB_PAGEDOWN: l->top += pg; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: l->top = uhi16(wp); break; case SB_TOP: l->top = 0; break; case SB_BOTTOM: l->top = l->n(); break;
        }
        lscroll(w, l); return 0;
    }
    case WM_MOUSEWHEEL: l->top -= hi16(wp) / 40; lscroll(w, l); return 0;
    case WM_KEYDOWN: {
        if ((w->style & LBS_WANTKEYBOARDINPUT) && !l->combo) {
            int r = send(w->parent, WM_VKEYTOITEM, mklong(wp, std::max(0, l->cur)), h);
            if (r == -2) return 0;
            if (r >= 0) { lselect(w, l, r, true); return 0; }
        }
        if (!l->n()) return 0;
        int k = l->cur, pg = page(w, l);
        switch (wp) {
        case VK_UP: case VK_LEFT: k = std::max(0, k - 1); break;
        case VK_DOWN: case VK_RIGHT: k = std::min(l->n() - 1, k + 1); break;
        case VK_PRIOR: k = std::max(0, k - pg + 1); break;
        case VK_NEXT: k = std::min(l->n() - 1, std::max(0, k) + pg - 1); break;
        case VK_HOME: k = 0; break; case VK_END: k = l->n() - 1; break;
        case VK_SPACE: if ((w->style & LBS_MULTIPLESEL) && l->ok(k)) lselect(w, l, k, true, MK_LBUTTON); return 0;
        default: return 0;
        }
        lselect(w, l, k, true, keydown(VK_SHIFT) ? MK_SHIFT : 0); return 0;
    }
    case WM_CHAR:
        if (wp > 32 && strs(w)) { GStr s(std::string(1, (char)wp)); int k = lfind(w, l, l->cur, s, false); if (k >= 0) lselect(w, l, k, true); }
        return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- COMBOBOX ----------
static int ctype(Win* w) { return w->style & 3; }
static void combo_layout(Win* w, Combo* c) {
    int H = c->selh + 6;
    if (ctype(w) != CBS_SIMPLE && w->wr.h() != H) setpos(w->hwnd, 0, 0, 0, w->wr.w(), H, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (c->edit) setpos(c->edit, 0, 3, 3, w->cw() - 6 - (ctype(w) == CBS_SIMPLE ? 0 : 16), c->selh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (ctype(w) == CBS_SIMPLE && c->list) setpos(c->list, 0, 0, H + 2, w->cw(), std::max(0, w->ch() - H - 2), SWP_NOZORDER | SWP_NOACTIVATE);
}
static void combo_sync(Win* w, Combo* c) {
    auto l = ctl<List>(c->list); if (!l) return;
    if (l->ok(l->cur) && strs(W(c->list))) {
        w->title = l->it[l->cur].s;
        if (c->edit) { set_text(c->edit, w->title); if (g_focus == c->edit) send(c->edit, EM_SETSEL, 0, -1); }
    } else if (!l->ok(l->cur)) { w->title.clear(); if (c->edit) set_text(c->edit, ""); }
    invalidate(w->hwnd);
}
static void combo_open(u32 h) {
    Win* w = W(h); auto c = ctl<Combo>(h); if (!c || c->dropped || ctype(w) == CBS_SIMPLE) return;
    notify_cmd(h, CBN_DROPDOWN);
    auto l = ctl<List>(c->list); if (!l || !W(h)) return;
    Win* lw = W(c->list);
    c->orig = l->cur; c->dropped = true;
    Rc r = screen_rect(h);
    int width = std::max(r.w(), c->dropw);
    int want = std::max(1, l->n()) * l->ih + 2;
    int H = std::min(want, std::max(c->droph, l->ih * 5 + 2));
    if (H < want) H = std::max(1, (H - 2) / l->ih) * l->ih + 2;
    int y = r.b; if (y + H > g_screen_h && r.t - H >= 0) y = r.t - H;
    lw->wr = xywh(r.l, y, width, H); recalc(c->list);
    lw->style |= WS_VISIBLE;
    std::erase(tops, c->list); tops.insert(tops.begin(), c->list);
    l->top = std::max(0, l->cur); lscroll(lw, l.get());
    if (l->cur >= 0) lshow(lw, l.get(), l->cur);
    set_capture(c->list);
    invalidate(h);
}
static void combo_close(u32 h, bool accept) {
    Win* w = W(h); auto c = ctl<Combo>(h); if (!c || !c->dropped) return;
    auto l = ctl<List>(c->list);
    c->dropped = false;
    if (g_capture == c->list) release_capture();
    if (Win* lw = W(c->list)) { lw->style &= ~WS_VISIBLE; expose(lw->wr); }
    invalidate(h);
    if (!l) return;
    if (accept) {
        combo_sync(w, c.get());
        notify_cmd(h, CBN_SELENDOK);
        if (l->cur != c->orig) notify_cmd(h, CBN_SELCHANGE);
        notify_cmd(h, CBN_CLOSEUP);
    } else { l->cur = c->orig; notify_cmd(h, CBN_SELENDCANCEL); notify_cmd(h, CBN_CLOSEUP); }
}
static void combo_paint(u32 h, u32 wp) {
    Win* w = W(h); auto c = ctl<Combo>(h); auto l = ctl<List>(c->list);
    Gfx g = begin_paint(h, wp);
    int H = c->selh + 6; Rc r{0, 0, w->cw(), H};
    bool dis = !w->enabled();
    Colors col = ctl_colors(h, g.dc, dis ? WM_CTLCOLORSTATIC : WM_CTLCOLOREDIT);
    g.fill(r, col.bg); g.edge(r, EDGE_SUNKEN);
    if (ctype(w) != CBS_SIMPLE) draw_frame_control(g, {r.r - 18, 2, r.r - 2, H - 2}, DFC_SCROLL, DFCS_SCROLLCOMBOBOX | (dis ? DFCS_INACTIVE : 0) | (c->dropped ? DFCS_PUSHED : 0));
    if (ctype(w) == CBS_DROPDOWNLIST && l) {
        Rc t{3, 3, r.r - 19, H - 3};
        bool foc = g_focus == h && !c->dropped;
        Win* lw = W(c->list);
        if (od(lw)) ldraw(lw, l.get(), g.dc, l->cur, ODS_COMBOBOXEDIT | (foc ? ODS_SELECTED | ODS_FOCUS : 0) | (dis ? ODS_DISABLED : 0), t, l->ok(l->cur) ? l->it[l->cur].data : 0);
        else {
            if (foc) g.fill(t, syscolor(COLOR_HIGHLIGHT));
            g.draw(w->title, t.inf(-2, 0), DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, dis ? syscolor(COLOR_GRAYTEXT) : foc ? syscolor(COLOR_HIGHLIGHTTEXT) : col.fg);
        }
    }
    end_paint(h, g);
}
static u32 combo_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto c = ctl<Combo>(h);
    if (!c) { c = std::make_shared<Combo>(); w->ctl = c; }
    int ty = ctype(w);
    auto L = [&](u32 mm, u32 a = 0, u32 b = 0) { return send(c->list, mm, a, b); };
    switch (m) {
    case WM_NCCREATE: defproc(h, m, wp, lp); c->droph = w->wr.h(); w->style &= ~(WS_VSCROLL | WS_HSCROLL | WS_BORDER); w->exstyle &= ~WS_EX_CLIENTEDGE; return 1;
    case WM_CREATE: {
        u32 st = w->style;
        c->selh = Gfx(measure_dc(), w->font).th() + 2;
        if (st & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) {
            GBuf b({ODT_COMBOBOX, w->id, (u32)-1, (u32)w->cw(), (u32)c->selh, 0});
            send(w->parent, WM_MEASUREITEM, w->id, b);
            if (b[4] > 0 && b[4] < 500) c->selh = b[4];
        }
        CreateArgs k; k.inst = w->inst; k.param = h; k.w = w->wr.w(); k.h = c->droph;
        k.style = LBS_NOTIFY | LBS_COMBOBOX | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_BORDER | (st & 0x30) | ((st & CBS_SORT) ? LBS_SORT : 0) |
                  ((st & CBS_HASSTRINGS) ? LBS_HASSTRINGS : 0) | ((st & CBS_DISABLENOSCROLL) ? LBS_DISABLENOSCROLL : 0);
        if (ty == CBS_SIMPLE) { k.cls = "ListBox"; k.style |= WS_CHILD | WS_VISIBLE; k.parent = h; k.menu = 1000; k.exstyle = WS_EX_NOPARENTNOTIFY; }
        else { k.cls = "ComboLBox"; k.style |= WS_POPUP; k.exstyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST; k.internal = true; }
        c->list = create_window(k);
        c->droph = std::max(20, c->droph - c->selh - 6);
        if (ty != CBS_DROPDOWNLIST) {
            CreateArgs e; e.cls = "Edit"; e.title = w->title; e.parent = h; e.menu = 1001; e.inst = w->inst; e.exstyle = WS_EX_NOPARENTNOTIFY;
            e.style = WS_CHILD | WS_VISIBLE | ES_COMBO | ES_NOHIDESEL | ((st & CBS_AUTOHSCROLL) ? ES_AUTOHSCROLL : 0) | ((st & CBS_UPPERCASE) ? ES_UPPERCASE : 0) |
                      ((st & CBS_LOWERCASE) ? ES_LOWERCASE : 0) | (st & WS_DISABLED);
            c->edit = create_window(e);
        }
        combo_layout(w, c.get()); return 0;
    }
    case WM_DESTROY: if (c->dropped) { c->dropped = false; if (g_capture == c->list) g_capture = 0; } if (ty != CBS_SIMPLE && W(c->list)) destroy_window(c->list); return 0;
    case WM_WINDOWPOSCHANGING:
        if (ty != CBS_SIMPLE && !(r32(lp + 24) & SWP_NOSIZE) && c->list) {
            int H = c->selh + 6, nh = r32(lp + 20);
            if (nh > H + 10) c->droph = nh - H;
            w32(lp + 20, H);
        }
        return 0;
    case WM_SIZE: if (c->list) combo_layout(w, c.get()); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: combo_paint(h, wp); return 0;
    case WM_SETFONT:
        w->font = wp; L(WM_SETFONT, wp, lp);
        if (!(w->style & 0x30)) c->selh = Gfx(measure_dc(), wp).th() + 2;
        if (c->edit) send(c->edit, WM_SETFONT, wp, lp);
        combo_layout(w, c.get()); invalidate(h); return 0;
    case WM_GETFONT: return w->font;
    case WM_ENABLE: if (c->edit) enable(c->edit, wp); if (!wp) combo_close(h, false); invalidate(h); return 0;
    case WM_SETFOCUS: if (c->edit) { set_focus(c->edit); return 0; } invalidate(h); notify_cmd(h, CBN_SETFOCUS); return 0;
    case WM_KILLFOCUS: combo_close(h, false); invalidate(h); notify_cmd(h, CBN_KILLFOCUS); return 0;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORSTATIC: return send(w->parent, m, wp, h);
    case WM_GETDLGCODE: {
        u32 r = DLGC_WANTARROWS | DLGC_WANTCHARS;
        if (c->dropped && okp(lp) && (r32(lp + 8) == VK_RETURN || r32(lp + 8) == VK_ESCAPE)) r |= DLGC_WANTALLKEYS;
        return r;
    }
    case WM_SETTEXT: w->title = S(lp); if (c->edit) send(c->edit, m, wp, lp); invalidate(h); return 1;
    case WM_GETTEXT: case WM_GETTEXTLENGTH: if (c->edit) return send(c->edit, m, wp, lp); break;
    case WM_CUT: case WM_COPY: case WM_PASTE: case WM_CLEAR: return c->edit ? send(c->edit, m, wp, lp) : 0;
    case WM_COMMAND:
        if (lp == c->edit && lp) switch (uhi16(wp)) {
            case EN_CHANGE: notify_cmd(h, CBN_EDITCHANGE); break;
            case EN_UPDATE: notify_cmd(h, CBN_EDITUPDATE); break;
            case EN_SETFOCUS: notify_cmd(h, CBN_SETFOCUS); break;
            case EN_KILLFOCUS: combo_close(h, false); notify_cmd(h, CBN_KILLFOCUS); break;
        } else if (lp == c->list) {
            if (uhi16(wp) == LBN_SELCHANGE) { combo_sync(w, c.get()); notify_cmd(h, CBN_SELENDOK); notify_cmd(h, CBN_SELCHANGE); }
            else if (uhi16(wp) == LBN_DBLCLK) notify_cmd(h, CBN_DBLCLK);
        }
        return 0;
    case CB_ADDSTRING: return L(LB_ADDSTRING, wp, lp);
    case CB_INSERTSTRING: return L(LB_INSERTSTRING, wp, lp);
    case CB_DELETESTRING: { u32 r = L(LB_DELETESTRING, wp, lp); if ((int)L(LB_GETCURSEL) < 0 && !c->edit) combo_sync(w, c.get()); return r; }
    case CB_DIR: return L(LB_DIR, wp, lp);
    case CB_RESETCONTENT: L(LB_RESETCONTENT); combo_sync(w, c.get()); return 1;
    case CB_GETCOUNT: return L(LB_GETCOUNT);
    case CB_GETCURSEL: return L(LB_GETCURSEL);
    case CB_SETCURSEL: { u32 r = L(LB_SETCURSEL, wp); combo_sync(w, c.get()); return r; }
    case CB_GETLBTEXT: return L(LB_GETTEXT, wp, lp);
    case CB_GETLBTEXTLEN: return L(LB_GETTEXTLEN, wp);
    case CB_FINDSTRING: return L(LB_FINDSTRING, wp, lp);
    case CB_FINDSTRINGEXACT: return L(LB_FINDSTRINGEXACT, wp, lp);
    case CB_SELECTSTRING: { u32 r = L(LB_SELECTSTRING, wp, lp); if ((int)r >= 0) combo_sync(w, c.get()); return r; }
    case CB_GETITEMDATA: return L(LB_GETITEMDATA, wp);
    case CB_SETITEMDATA: return L(LB_SETITEMDATA, wp, lp);
    case CB_GETEDITSEL: return c->edit ? send(c->edit, EM_GETSEL, wp, lp) : CB_ERR;
    case CB_SETEDITSEL: return c->edit ? send(c->edit, EM_SETSEL, lo16(lp), hi16(lp)) : CB_ERR;
    case CB_LIMITTEXT: if (c->edit) send(c->edit, EM_LIMITTEXT, wp); return 1;
    case CB_SHOWDROPDOWN: if (wp) combo_open(h); else combo_close(h, false); return 1;
    case CB_GETDROPPEDSTATE: return c->dropped;
    case CB_GETDROPPEDCONTROLRECT: { Rc r = screen_rect(h); putrc(lp, {r.l, r.t, r.l + std::max(r.w(), c->dropw), r.b + c->droph}); return 1; }
    case CB_SETITEMHEIGHT: if ((int)wp == -1) { c->selh = lp; combo_layout(w, c.get()); return 0; } return L(LB_SETITEMHEIGHT, wp, lp);
    case CB_GETITEMHEIGHT: return (int)wp == -1 ? c->selh : L(LB_GETITEMHEIGHT, wp);
    case CB_SETEXTENDEDUI: c->ext = wp; return 0;
    case CB_GETEXTENDEDUI: return c->ext;
    case CB_GETTOPINDEX: return L(LB_GETTOPINDEX);
    case CB_SETTOPINDEX: return L(LB_SETTOPINDEX, wp);
    case CB_GETHORIZONTALEXTENT: return L(LB_GETHORIZONTALEXTENT);
    case CB_SETHORIZONTALEXTENT: return L(LB_SETHORIZONTALEXTENT, wp);
    case CB_GETDROPPEDWIDTH: return std::max(w->wr.w(), c->dropw);
    case CB_SETDROPPEDWIDTH: c->dropw = wp; return wp;
    case CB_INITSTORAGE: return wp;
    case CB_GETLOCALE: case CB_SETLOCALE: return 0x409;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        set_focus(c->edit ? c->edit : h);
        if (c->dropped) combo_close(h, false); else combo_open(h);
        return 0;
    case WM_SYSKEYDOWN: if (wp == VK_DOWN || wp == VK_UP) { if (c->dropped) combo_close(h, true); else combo_open(h); return 0; } break;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_F4: if (c->dropped) combo_close(h, true); else combo_open(h); return 0;
        case VK_RETURN: if (c->dropped) combo_close(h, true); return 0;
        case VK_ESCAPE: if (c->dropped) combo_close(h, false); return 0;
        case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END: {
            if (c->dropped) { auto l = ctl<List>(c->list); u32 cb = l->combo; l->combo = 0; u32 st = W(c->list)->style; W(c->list)->style &= ~LBS_NOTIFY; L(WM_KEYDOWN, wp, lp); W(c->list)->style = st; l->combo = cb; }
            else L(WM_KEYDOWN, wp, lp);
            return 0;
        }
        }
        return 0;
    case WM_CHAR: if (!c->edit) L(WM_CHAR, wp, lp); return 0;
    case WM_MOUSEWHEEL: L(WM_KEYDOWN, hi16(wp) > 0 ? VK_UP : VK_DOWN); return 0;
    }
    return defproc(h, m, wp, lp);
}

void init_list() {
    reg_builtin("ListBox", list_proc, K_LIST, CS_DBLCLKS | CS_PARENTDC, 4);
    reg_builtin("ComboLBox", list_proc, K_COMBOLBOX, CS_DBLCLKS | CS_SAVEBITS, 4);
    reg_builtin("ComboBox", combo_proc, K_COMBO, CS_DBLCLKS | CS_PARENTDC | CS_VREDRAW | CS_HREDRAW, 4);
}

}  // namespace ui

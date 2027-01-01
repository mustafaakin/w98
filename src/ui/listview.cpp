// comctl32 list view, header and a minimal tree view.
#include "uiint.h"

namespace ui {

template <class T> static std::shared_ptr<T> st(Win* w) {
    auto p = std::dynamic_pointer_cast<T>(w->ctl);
    if (!p) { p = std::make_shared<T>(); w->ctl = p; }
    return p;
}

// ---------- header ----------
struct Col { std::string s; int w = 100, fmt = 0, sub = 0; u32 lp = 0; };
struct Hdr : Ctl { std::vector<Col> c; };
static void hd_set(Col& c, u32 p) {
    u32 mk = r32(p);
    if (mk & HDI_WIDTH) c.w = r32(p + 4);
    if ((mk & HDI_TEXT) && okp(r32(p + 8))) c.s = gstr(r32(p + 8));
    if (mk & HDI_FORMAT) c.fmt = r32(p + 20);
    if (mk & HDI_LPARAM) c.lp = r32(p + 24);
}
static u32 hd_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; auto d = st<Hdr>(w); bool ok = wp < d->c.size();
    switch (m) {
    case HDM_GETITEMCOUNT: return d->c.size();
    case HDM_INSERTITEMA: { Col c; hd_set(c, lp); u32 i = std::min<u32>(wp, d->c.size()); d->c.insert(d->c.begin() + i, c); invalidate(w->parent); return i; }
    case HDM_DELETEITEM: if (!ok) return 0; d->c.erase(d->c.begin() + wp); return 1;
    case HDM_SETITEMA: if (!ok) return 0; hd_set(d->c[wp], lp); invalidate(w->parent); return 1;
    case HDM_GETITEMA: {
        if (!ok) return 0; auto& c = d->c[wp]; u32 mk = r32(lp);
        if (mk & HDI_WIDTH) w32(lp + 4, c.w); if (mk & HDI_TEXT) putstr(r32(lp + 8), c.s, r32(lp + 16));
        if (mk & HDI_FORMAT) w32(lp + 20, c.fmt); if (mk & HDI_LPARAM) w32(lp + 24, c.lp); return 1;
    }
    case HDM_GETITEMRECT: { if (!ok) return 0; int x = 0; for (u32 i = 0; i < wp; i++) x += d->c[i].w; putrc(lp, {x, 0, x + d->c[wp].w, 18}); return 1; }
    case HDM_LAYOUT: { Rc r = getrc(r32(lp)); u32 p = r32(lp + 4); u32 v[] = {h, 0, (u32)r.l, (u32)r.t, (u32)r.w(), 18, SWP_NOZORDER}; memcpy(gptr(p), v, 28); w32(r32(lp) + 4, r.t + 18); return 1; }
    case WM_PAINT: return 0;
    }
    return defproc(h, m, wp, lp);
}

// ---------- list view ----------
struct Sub { std::string s; bool cb = false; int img = -1; };
struct LItem { std::vector<Sub> sub{Sub{}}; u32 state = 0, lp = 0; int indent = 0; };
struct LV : Ctl {
    std::vector<LItem> it; u32 hdr = 0, iml[4] = {}, ex = 0, bk = 0xffffff, fg = 0, tbg = 0xffffff, cbmask = 0;
    int top = 0, xoff = 0, foc = -1, mark = -1, odh = 0;
    int n() const { return it.size(); }
    bool ok(int i) const { return i >= 0 && i < n(); }
};
static int view(Win* w) { return w->style & LVS_TYPEMASK; }
static std::vector<Col>& cols(LV* l) { static std::vector<Col> none; auto h = ctl<Hdr>(l->hdr); return h ? h->c : none; }
static Gfx lg(Win* w) { return Gfx(measure_dc(), w->font ? w->font : def_font()); }
static int hdr_h(Win* w, LV* l) { return view(w) == LVS_REPORT && !(w->style & LVS_NOCOLUMNHEADER) && !cols(l).empty() ? lg(w).th() + 5 : 0; }
static void cell(Win* w, LV* l, int& cw, int& ch) {
    int th = lg(w).th(), iw = 0, ih = 0;
    switch (view(w)) {
    case LVS_REPORT: iml_size(l->iml[1], iw, ih); cw = 0; for (auto& c : cols(l)) cw += c.w; if (!cw) cw = w->cw(); ch = l->odh ? l->odh : std::max(th, ih) + 1; break;
    case LVS_ICON: cw = 75; ch = 75; break;
    default: iml_size(l->iml[1], iw, ih); cw = 120; ch = std::max(th, ih) + 1;
    }
}
static int per(Win* w, LV* l) {  // items per line of scrolling
    int cw, ch; cell(w, l, cw, ch);
    switch (view(w)) { case LVS_REPORT: return 1; case LVS_LIST: return std::max(1, w->ch() / ch); default: return std::max(1, w->cw() / cw); }
}
static int page(Win* w, LV* l) {
    int cw, ch; cell(w, l, cw, ch);
    return view(w) == LVS_LIST ? std::max(1, w->cw() / cw) : std::max(1, (w->ch() - hdr_h(w, l)) / ch);
}
static Rc irc(Win* w, LV* l, int i) {
    int cw, ch; cell(w, l, cw, ch); int p = per(w, l);
    switch (view(w)) {
    case LVS_REPORT: return xywh(-l->xoff, hdr_h(w, l) + (i - l->top) * ch, cw, ch);
    case LVS_LIST: return xywh((i / p - l->top) * cw, (i % p) * ch, cw, ch);
    default: return xywh((i % p) * cw, (i / p - l->top) * ch, cw, ch);
    }
}
static int lhit(Win* w, LV* l, int x, int y) {
    if (y < hdr_h(w, l)) return -1;
    for (int i = std::max(0, l->top * per(w, l)); i < l->n(); i++) {
        Rc r = irc(w, l, i);
        if (r.t > w->ch() || (view(w) == LVS_LIST && r.l > w->cw())) break;
        if (r.in(x, y)) return i;
    }
    return -1;
}
static void lscroll(Win* w, LV* l) {
    int p = per(w, l), lines = (l->n() + p - 1) / p, pg = page(w, l);
    l->top = std::clamp(l->top, 0, std::max(0, lines - pg));
    if (!(w->style & LVS_NOSCROLL)) {
        int bar = view(w) == LVS_LIST ? SB_HORZ : SB_VERT;
        if (lines > pg || w->sb[bar].set) set_scroll(w->hwnd, bar, 0, std::max(0, lines - 1), pg, l->top);
        if (view(w) == LVS_REPORT) {
            int cw, ch; cell(w, l, cw, ch);
            l->xoff = std::clamp(l->xoff, 0, std::max(0, cw - w->cw()));
            if (cw > w->cw() || w->sb[0].set) set_scroll(w->hwnd, SB_HORZ, 0, std::max(0, cw - 1), std::max(1, w->cw()), l->xoff);
        }
    }
    invalidate(w->hwnd);
}
static void lshow(Win* w, LV* l, int i) {
    if (!l->ok(i)) return;
    int ln = i / per(w, l), pg = page(w, l);
    if (ln < l->top) l->top = ln; else if (ln >= l->top + pg) l->top = ln - pg + 1;
    lscroll(w, l);
}
static u32 lvn(u32 h, int code, int i, int sub = 0, u32 ns = 0, u32 os = 0, u32 chg = 0, int x = 0, int y = 0) {
    auto l = ctl<LV>(h); u32 lp = l && l->ok(i) ? l->it[i].lp : 0;
    return notify(h, code, 48, [&](u32 p) { u32 v[] = {(u32)i, (u32)sub, ns, os, chg, (u32)x, (u32)y, lp}; memcpy(gptr(p + 12), v, 32); });
}
static Sub& subof(LItem& it, int s) { if (s >= (int)it.sub.size()) it.sub.resize(s + 1); return it.sub[s]; }
static Sub disp(u32 h, LV* l, int i, int s) {
    if (!l->ok(i)) return {};
    bool own = W(h)->style & LVS_OWNERDATA;
    Sub r = s < (int)l->it[i].sub.size() ? l->it[i].sub[s] : Sub{};
    u32 mk = ((r.cb || own) ? LVIF_TEXT : 0) | ((r.img == -1 && s == 0 && (own || l->iml[0] || l->iml[1]) && r.cb) || (own && !s) ? LVIF_IMAGE : 0);
    if (!mk) return r;
    GBuf buf(512); u32 lp = l->it[i].lp;
    notify(h, LVN_GETDISPINFOA, 64, [&](u32 p) { u32 v[] = {mk, (u32)i, (u32)s, 0, 0, buf, 512, 0, lp}; memcpy(gptr(p + 12), v, 36); },
           [&](u32 p) { if (mk & LVIF_TEXT) r.s = S(r32(p + 32)); if (mk & LVIF_IMAGE) r.img = r32(p + 40); });
    return r;
}
static void setstate(u32 h, LV* l, int i, u32 s, u32 mask) {
    if (i == -1) { for (int k = 0; k < l->n(); k++) setstate(h, l, k, s, mask); return; }
    if (!l->ok(i)) return;
    u32 o = l->it[i].state, n = (o & ~mask) | (s & mask);
    if (o == n) return;
    Win* w = W(h);
    if ((n & LVIS_SELECTED) && !(o & LVIS_SELECTED) && (w->style & LVS_SINGLESEL))
        for (int k = 0; k < l->n(); k++) if (k != i && (l->it[k].state & LVIS_SELECTED)) setstate(h, l, k, 0, LVIS_SELECTED);
    if ((n & LVIS_FOCUSED) && l->foc != i && l->ok(l->foc)) setstate(h, l, l->foc, 0, LVIS_FOCUSED);
    if (!l->ok(i)) return;
    o = l->it[i].state; n = (o & ~mask) | (s & mask);
    if (lvn(h, LVN_ITEMCHANGING, i, 0, n, o, LVIF_STATE) || !l->ok(i)) return;
    l->it[i].state = n;
    if (n & LVIS_FOCUSED) l->foc = i; else if (l->foc == i) l->foc = -1;
    invalidate(h);
    lvn(h, LVN_ITEMCHANGED, i, 0, n, o, LVIF_STATE);
}
static void settext(Sub& s, u32 p) { if (p == 0xffffffff) { s.cb = true; s.s.clear(); } else { s.cb = false; s.s = S(p); } }
static void lv_set(u32 h, LV* l, int i, u32 p) {
    u32 mk = r32(p); int s = r32(p + 8); if (s < 0 || s > 256) return;
    auto& it = l->it[i];
    if (mk & LVIF_TEXT) settext(subof(it, s), r32(p + 20));
    if (mk & LVIF_IMAGE) subof(it, s).img = r32(p + 28);
    if (!s) {
        if (mk & LVIF_PARAM) it.lp = r32(p + 32);
        if (mk & LVIF_INDENT) it.indent = r32(p + 36);
        if (mk & LVIF_STATE) setstate(h, l, i, r32(p + 12), r32(p + 16));
    }
}
static void lv_get(u32 h, LV* l, int i, u32 p) {
    u32 mk = r32(p); int s = r32(p + 8);
    Sub d = (mk & (LVIF_TEXT | LVIF_IMAGE)) ? disp(h, l, i, s) : Sub{};
    if (!l->ok(i)) return;
    auto& it = l->it[i];
    if (mk & LVIF_TEXT) putstr(r32(p + 20), d.s, r32(p + 24));
    if (mk & LVIF_IMAGE) w32(p + 28, d.img);
    if (mk & LVIF_PARAM) w32(p + 32, it.lp);
    if (mk & LVIF_STATE) w32(p + 12, it.state & r32(p + 16));
    if (mk & LVIF_INDENT) w32(p + 36, it.indent);
}
static void lv_paint(u32 h, u32 wp) {
    Win* w = W(h); auto l = ctl<LV>(h);
    Gfx g = begin_paint(h, wp);
    if (l->bk != CLR_NONE) g.fill(w->client(), l->bk);
    int cw, ch, hh = hdr_h(w, l.get()); cell(w, l.get(), cw, ch);
    bool foc = g_focus == h; auto& C = cols(l.get());
    int iw = 0, ih = 0; u32 iml = view(w) == LVS_ICON ? l->iml[0] : l->iml[1]; iml_size(iml, iw, ih);
    for (int i = l->top * per(w, l.get()); i < l->n(); i++) {
        Rc r = irc(w, l.get(), i);
        if (r.t > w->ch() || (view(w) == LVS_LIST && r.l > w->cw())) break;
        u32 s = l->it[i].state; bool sel = (s & LVIS_SELECTED) && (foc || (w->style & LVS_SHOWSELALWAYS));
        if ((w->style & LVS_OWNERDRAWFIXED) && view(w) == LVS_REPORT) {
            draw_item(h, ODT_LISTVIEW, i, ODA_DRAWENTIRE, ((s & LVIS_SELECTED) ? ODS_SELECTED : 0) | (foc && i == l->foc ? ODS_FOCUS : 0), g.dc, r, l->it[i].lp); continue;
        }
        Sub d = disp(h, l.get(), i, 0);
        u32 sbg = syscolor(foc ? COLOR_HIGHLIGHT : COLOR_BTNFACE), fg = sel ? syscolor(foc ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT) : l->fg;
        if (view(w) == LVS_ICON) {
            if (d.img >= 0) iml_draw(iml, d.img, g.dc, r.l + (cw - iw) / 2, r.t + 4);
            Rc t{r.l + 2, r.t + ih + 8, r.r - 2, r.b};
            if (sel) g.fill(t.l, t.t, t.r, t.t + g.th(), sbg);
            g.draw(d.s, t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX, fg); continue;
        }
        int x = r.l + 2 + l->it[i].indent * 16;
        if (l->ex & LVS_EX_CHECKBOXES) { g.check(x, r.t + (ch - 13) / 2, ((s >> 12) & 15) == 2, false, false, false); x += 16; }
        if (d.img >= 0 && iw) { iml_draw(iml, d.img, g.dc, x, r.t + (ch - ih) / 2); x += iw + 2; }
        bool full = (l->ex & LVS_EX_FULLROWSELECT) && view(w) == LVS_REPORT;
        if (sel) g.fill(x, r.t, full ? r.r : std::min(r.r, x + g.tw(d.s) + 4), r.b, sbg);
        int right = view(w) == LVS_REPORT && !C.empty() ? r.l + C[0].w - 2 : r.r - 2;
        g.draw(d.s, {x + 2, r.t, right, r.b}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS, fg);
        if (view(w) == LVS_REPORT && !C.empty()) {
            int cx = r.l + C[0].w;
            for (size_t k = 1; k < C.size(); k++) {
                Sub e = disp(h, l.get(), i, k); int f = C[k].fmt & 3;
                g.draw(e.s, {cx + 6, r.t, cx + C[k].w - 6, r.b}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | (f == 1 ? DT_RIGHT : f == 2 ? DT_CENTER : 0), full ? fg : l->fg);
                cx += C[k].w;
            }
            if (l->ex & LVS_EX_GRIDLINES) g.fill(r.l, r.b - 1, r.r, r.b, syscolor(COLOR_BTNFACE));
        }
        if (foc && i == l->foc && !sel) g.focus({x, r.t, std::min(r.r, x + g.tw(d.s) + 4), r.b});
    }
    if (hh) {
        g.fill(0, 0, w->cw(), hh, syscolor(COLOR_BTNFACE)); int x = -l->xoff;
        for (auto& c : C) {
            Rc r{x, 0, x + c.w, hh}; g.edge(r, EDGE_RAISED); int f = c.fmt & 3;
            g.draw(c.s, {r.l + 6, 0, r.r - 6, hh}, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | (f == 1 ? DT_RIGHT : f == 2 ? DT_CENTER : 0), syscolor(COLOR_BTNTEXT));
            x += c.w;
        }
        g.edge({x, 0, w->cw() + 2, hh}, EDGE_RAISED);
    }
    end_paint(h, g);
}
static void lv_pick(u32 h, LV* l, int i, bool ext, bool tog) {
    Win* w = W(h); if (!l->ok(i)) return;
    bool single = w->style & LVS_SINGLESEL;
    if (ext && !single && l->ok(l->mark)) { for (int k = 0; k < l->n(); k++) setstate(h, l, k, k >= std::min(l->mark, i) && k <= std::max(l->mark, i) ? LVIS_SELECTED : 0, LVIS_SELECTED); }
    else if (tog && !single) { setstate(h, l, i, l->it[i].state ^ LVIS_SELECTED, LVIS_SELECTED); l->mark = i; }
    else {
        for (int k = 0; k < l->n(); k++) if (k != i && (l->it[k].state & LVIS_SELECTED)) setstate(h, l, k, 0, LVIS_SELECTED);
        setstate(h, l, i, LVIS_SELECTED, LVIS_SELECTED); l->mark = i;
    }
    setstate(h, l, i, LVIS_FOCUSED, LVIS_FOCUSED);
    if (W(h)) lshow(w, l, i);
}
static int autow(Win* w, LV* l, int c, bool hdr) {
    Gfx g = lg(w); int m = 20;
    for (int i = 0; i < std::min(l->n(), 500); i++) m = std::max(m, g.tw(disp(w->hwnd, l, i, c).s) + 14 + (c == 0 && l->iml[1] ? 18 : 0));
    if (hdr && c < (int)cols(l).size()) m = std::max(m, g.tw(cols(l)[c].s) + 14);
    return m;
}
static void col_set(Col& c, u32 p) {
    u32 mk = r32(p);
    if (mk & LVCF_FMT) c.fmt = r32(p + 4); if (mk & LVCF_WIDTH) c.w = r32(p + 8);
    if (mk & LVCF_TEXT) c.s = S(r32(p + 12)); if (mk & LVCF_SUBITEM) c.sub = r32(p + 20);
}
static u32 lv_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto sp = st<LV>(w); LV* l = sp.get(); int i = wp;
    switch (m) {
    case WM_NCCREATE: if (w->style & WS_BORDER) { w->style &= ~WS_BORDER; w->exstyle |= WS_EX_CLIENTEDGE; } break;
    case WM_CREATE: {
        CreateArgs c; c.cls = "SysHeader32"; c.style = WS_CHILD; c.parent = h; c.exstyle = WS_EX_NOPARENTNOTIFY; l->hdr = create_window(c);
        l->bk = l->tbg = syscolor(COLOR_WINDOW); l->fg = syscolor(COLOR_WINDOWTEXT);
        if (w->style & LVS_OWNERDRAWFIXED) { GBuf b({ODT_LISTVIEW, w->id, 0, (u32)w->cw(), (u32)lg(w).th() + 1, 0}); send(w->parent, WM_MEASUREITEM, w->id, b); l->odh = std::clamp<int>(b[4], 4, 500); }
        return 0;
    }
    case WM_DESTROY:
        if (l->n() && !lvn(h, LVN_DELETEALLITEMS, -1)) for (int k = 0; k < l->n(); k++) lvn(h, LVN_DELETEITEM, k);
        l->it.clear();
        if (!(w->style & LVS_SHAREIMAGELISTS)) for (u32 im : l->iml) if (im) guest_call(api_find("comctl32.dll", "ImageList_Destroy"), {im});
        return 0;
    case WM_SIZE: lscroll(w, l); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: lv_paint(h, wp); return 0;
    case WM_SETFONT: w->font = wp; lscroll(w, l); return 0;
    case WM_GETFONT: return w->font;
    case WM_SETFOCUS: invalidate(h); notify(h, NM_SETFOCUS); return 0;
    case WM_KILLFOCUS: invalidate(h); notify(h, NM_KILLFOCUS); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case LVM_GETBKCOLOR: return l->bk;
    case LVM_SETBKCOLOR: l->bk = lp; invalidate(h); return 1;
    case LVM_GETTEXTCOLOR: return l->fg;
    case LVM_SETTEXTCOLOR: l->fg = lp; invalidate(h); return 1;
    case LVM_GETTEXTBKCOLOR: return l->tbg;
    case LVM_SETTEXTBKCOLOR: l->tbg = lp; return 1;
    case LVM_GETIMAGELIST: return wp < 4 ? l->iml[wp] : 0;
    case LVM_SETIMAGELIST: { if (wp >= 4) return 0; u32 o = l->iml[wp]; l->iml[wp] = lp; lscroll(w, l); return o; }
    case LVM_GETITEMCOUNT: return l->n();
    case LVM_SETITEMCOUNT: if (w->style & LVS_OWNERDATA) { l->it.resize(std::min<u32>(wp, 1000000)); lscroll(w, l); } return 1;
    case LVM_INSERTITEMA: {
        if (!okp(lp)) return -1;
        int k = std::clamp<int>(r32(lp + 4), 0, l->n());
        LItem it; if (r32(lp) & LVIF_TEXT) settext(it.sub[0], r32(lp + 20));
        if (l->ex & LVS_EX_CHECKBOXES) it.state = 0x1000;
        if (w->style & (LVS_SORTASCENDING | LVS_SORTDESCENDING)) {
            std::string key = lower(it.sub[0].s); k = 0;
            while (k < l->n() && ((w->style & LVS_SORTASCENDING) ? lower(l->it[k].sub[0].s) <= key : lower(l->it[k].sub[0].s) >= key)) k++;
        }
        l->it.insert(l->it.begin() + k, it); if (l->foc >= k) l->foc++;
        lv_set(h, l, k, lp);
        lscroll(w, l); lvn(h, LVN_INSERTITEM, k); return k;
    }
    case LVM_DELETEITEM:
        if (!l->ok(i)) return 0;
        lvn(h, LVN_DELETEITEM, i); if (!l->ok(i)) return 0;
        l->it.erase(l->it.begin() + i); if (l->foc == i) l->foc = -1; else if (l->foc > i) l->foc--;
        lscroll(w, l); return 1;
    case LVM_DELETEALLITEMS:
        if (l->n() && !lvn(h, LVN_DELETEALLITEMS, -1)) for (int k = l->n() - 1; k >= 0; k--) lvn(h, LVN_DELETEITEM, k);
        l->it.clear(); l->foc = l->mark = -1; l->top = 0; lscroll(w, l); return 1;
    case LVM_GETITEMA: { int k = r32(lp + 4); if (!l->ok(k)) return 0; lv_get(h, l, k, lp); return 1; }
    case LVM_SETITEMA: { int k = r32(lp + 4); if (!l->ok(k)) return 0; lv_set(h, l, k, lp); invalidate(h); return 1; }
    case LVM_GETITEMTEXTA: { if (!l->ok(i)) return 0; return putstr(r32(lp + 20), disp(h, l, i, r32(lp + 8)).s, r32(lp + 24)); }
    case LVM_SETITEMTEXTA: { int s = r32(lp + 8); if (!l->ok(i) || s < 0 || s > 256) return 0; settext(subof(l->it[i], s), r32(lp + 20)); invalidate(h); return 1; }
    case LVM_SETITEMSTATE: if (i != -1 && !l->ok(i)) return 0; setstate(h, l, i, r32(lp + 12), r32(lp + 16)); return 1;
    case LVM_GETITEMSTATE: return l->ok(i) ? l->it[i].state & lp : 0;
    case LVM_GETCALLBACKMASK: return l->cbmask;
    case LVM_SETCALLBACKMASK: l->cbmask = wp; return 1;
    case LVM_GETNEXTITEM: {
        u32 f = lp & 0xffff, want = f & 15;
        for (int k = std::max(-1, i) + 1; k < l->n(); k++) if ((l->it[k].state & want) == want) return k;
        return -1;
    }
    case LVM_GETSELECTEDCOUNT: { int n = 0; for (auto& it : l->it) n += (it.state & LVIS_SELECTED) != 0; return n; }
    case LVM_GETSELECTIONMARK: return l->mark;
    case LVM_SETSELECTIONMARK: { int o = l->mark; l->mark = lp; return o; }
    case LVM_FINDITEMA: {
        u32 f = r32(lp); std::string key = (f & (LVFI_STRING | LVFI_PARTIAL)) ? lower(S(r32(lp + 4))) : "";
        int n = l->n(), cnt = (f & LVFI_WRAP) ? n : n - i - 1;
        for (int j = 1; j <= cnt && n; j++) {
            int k = ((i + j) % n + n) % n;
            if (f & LVFI_PARAM) { if (l->it[k].lp == r32(lp + 8)) return k; continue; }
            std::string s = lower(disp(h, l, k, 0).s);
            if ((f & (LVFI_PARTIAL | LVFI_SUBSTRING)) ? s.starts_with(key) : s == key) return k;
        }
        return -1;
    }
    case LVM_GETITEMRECT: {
        if (!l->ok(i)) return 0; Rc r = irc(w, l, i); int code = r32(lp);
        if (view(w) == LVS_REPORT && !cols(l).empty() && (code == LVIR_LABEL || code == LVIR_ICON)) { r.r = code == LVIR_ICON ? r.l + 18 : r.l + cols(l)[0].w; }
        putrc(lp, r); return 1;
    }
    case LVM_GETSUBITEMRECT: {
        if (!l->ok(i)) return 0; Rc r = irc(w, l, i); int s = r32(lp + 4); auto& C = cols(l);
        if (s > 0 && s < (int)C.size()) { for (int k = 0; k < s; k++) r.l += C[k].w; r.r = r.l + C[s].w; }
        putrc(lp, r); return 1;
    }
    case LVM_GETITEMPOSITION: { if (!l->ok(i)) return 0; Rc r = irc(w, l, i); w32(lp, r.l); w32(lp + 4, r.t); return 1; }
    case LVM_SETITEMPOSITION: case LVM_SETITEMPOSITION32: case LVM_ARRANGE: return 1;
    case LVM_GETORIGIN: w32(lp, 0); w32(lp + 4, 0); return view(w) != LVS_LIST;
    case LVM_GETSTRINGWIDTHA: return lg(w).tw(S(lp));
    case LVM_HITTEST: case LVM_SUBITEMHITTEST: {
        int x = r32(lp), y = r32(lp + 4), k = lhit(w, l, x, y); w32(lp + 8, k < 0 ? LVHT_NOWHERE : LVHT_ONITEMLABEL); w32(lp + 12, k);
        if (m == LVM_SUBITEMHITTEST) { int cx = -l->xoff, s = 0; for (auto& c : cols(l)) { if (x < cx + c.w) break; cx += c.w; s++; } w32(lp + 16, s); }
        return k;
    }
    case LVM_ENSUREVISIBLE: if (!l->ok(i)) return 0; lshow(w, l, i); return 1;
    case LVM_SCROLL: { int cw, ch; cell(w, l, cw, ch); l->xoff += i; l->top += (int)lp / ch; lscroll(w, l); return 1; }
    case LVM_REDRAWITEMS: case LVM_UPDATE: invalidate(h); return 1;
    case LVM_GETTOPINDEX: return l->top * per(w, l);
    case LVM_GETCOUNTPERPAGE: return page(w, l) * per(w, l);
    case LVM_GETEDITCONTROL: case LVM_EDITLABELA: return 0;
    case LVM_INSERTCOLUMNA: { auto& C = cols(l); if (i < 0 || !okp(lp)) return -1; i = std::min<int>(i, C.size()); Col c; c.w = 50; col_set(c, lp); C.insert(C.begin() + i, c); lscroll(w, l); return i; }
    case LVM_DELETECOLUMN: { auto& C = cols(l); if (i < 0 || i >= (int)C.size()) return 0; C.erase(C.begin() + i); lscroll(w, l); return 1; }
    case LVM_SETCOLUMNA: { auto& C = cols(l); if (i < 0 || i >= (int)C.size()) return 0; col_set(C[i], lp); lscroll(w, l); return 1; }
    case LVM_GETCOLUMNA: {
        auto& C = cols(l); if (i < 0 || i >= (int)C.size()) return 0; u32 mk = r32(lp);
        if (mk & LVCF_FMT) w32(lp + 4, C[i].fmt); if (mk & LVCF_WIDTH) w32(lp + 8, C[i].w);
        if (mk & LVCF_TEXT) putstr(r32(lp + 12), C[i].s, r32(lp + 16)); if (mk & LVCF_SUBITEM) w32(lp + 20, C[i].sub);
        if (mk & LVCF_ORDER) w32(lp + 28, i); return 1;
    }
    case LVM_GETCOLUMNWIDTH: { auto& C = cols(l); if (view(w) != LVS_REPORT) return 120; return i >= 0 && i < (int)C.size() ? C[i].w : 0; }
    case LVM_SETCOLUMNWIDTH: {
        auto& C = cols(l); if (view(w) != LVS_REPORT) return 1; if (i < 0 || i >= (int)C.size()) return 0;
        int v = lo16(lp); C[i].w = v < 0 ? autow(w, l, i, v == LVSCW_AUTOSIZE_USEHEADER) : v; lscroll(w, l); return 1;
    }
    case LVM_GETHEADER: return l->hdr;
    case LVM_SETEXTENDEDLISTVIEWSTYLE: {
        u32 o = l->ex; l->ex = wp ? (o & ~wp) | (lp & wp) : lp;
        if ((l->ex & LVS_EX_CHECKBOXES) && !(o & LVS_EX_CHECKBOXES)) for (auto& it : l->it) it.state = (it.state & ~0xf000u) | 0x1000;
        invalidate(h); return o;
    }
    case LVM_GETEXTENDEDLISTVIEWSTYLE: return l->ex;
    case LVM_SORTITEMS: case LVM_SORTITEMSEX: {
        std::vector<int> idx(l->n()); for (int k = 0; k < l->n(); k++) idx[k] = k;
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
            u32 x = m == LVM_SORTITEMS ? l->it[a].lp : a, y = m == LVM_SORTITEMS ? l->it[b].lp : b;
            return (s32)guest_call(lp, {x, y, wp}) < 0; });
        std::vector<LItem> n; int f = -1;
        for (size_t k = 0; k < idx.size(); k++) { if (idx[k] == l->foc) f = k; n.push_back(l->it[idx[k]]); }
        l->it = n; l->foc = f; invalidate(h); return 1;
    }
    case LVM_GETITEMSPACING: return wp ? mklong(120, 16) : mklong(75, 75);
    case LVM_SETICONSPACING: return mklong(75, 75);
    case LVM_GETCOLUMNORDERARRAY: for (u32 k = 0; k < wp; k++) w32(lp + 4 * k, k); return 1;
    case LVM_SETCOLUMNORDERARRAY: return 1;
    case LVM_APPROXIMATEVIEWRECT: { int cw, ch; cell(w, l, cw, ch); return mklong(cw, ch * ((int)wp < 0 ? l->n() : (int)wp) + hdr_h(w, l)); }
    case LVM_SETVIEW: w->style = (w->style & ~3u) | (wp & 3); lscroll(w, l); return 1;
    case LVM_GETVIEW: return view(w);
    case WM_VSCROLL: case WM_HSCROLL: {
        int cw, ch; cell(w, l, cw, ch);
        bool px = m == WM_HSCROLL && view(w) == LVS_REPORT;
        int& v = px ? l->xoff : l->top; int ln = px ? 16 : 1, pg = px ? w->cw() : page(w, l);
        switch (ulo16(wp)) { case SB_LINEUP: v -= ln; break; case SB_LINEDOWN: v += ln; break; case SB_PAGEUP: v -= pg; break; case SB_PAGEDOWN: v += pg; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: v = uhi16(wp); break; case SB_TOP: v = 0; break; case SB_BOTTOM: v = 1 << 30; break; }
        lscroll(w, l); return 0;
    }
    case WM_MOUSEWHEEL: l->top -= hi16(wp) / 40; lscroll(w, l); return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        int x = lo16(lp), y = hi16(lp);
        set_focus(h);
        if (y < hdr_h(w, l)) { int cx = -l->xoff; for (size_t k = 0; k < cols(l).size(); k++) { cx += cols(l)[k].w; if (x < cx) { lvn(h, LVN_COLUMNCLICK, -1, k); break; } } return 0; }
        int k = lhit(w, l, x, y);
        if (k < 0) { if (!(wp & (MK_SHIFT | MK_CONTROL))) setstate(h, l, -1, 0, LVIS_SELECTED); }
        else if ((l->ex & LVS_EX_CHECKBOXES) && x < irc(w, l, k).l + 16) setstate(h, l, k, ((l->it[k].state >> 12) & 15) == 2 ? 0x1000 : 0x2000, 0xf000);
        else if (m == WM_LBUTTONDOWN) lv_pick(h, l, k, wp & MK_SHIFT, wp & MK_CONTROL);
        if (m == WM_LBUTTONDBLCLK) { lvn(h, NM_DBLCLK, k, 0, 0, 0, 0, x, y); if (k >= 0) lvn(h, LVN_ITEMACTIVATE, k, 0, 0, 0, 0, x, y); }
        return 0;
    }
    case WM_LBUTTONUP: lvn(h, NM_CLICK, lhit(w, l, lo16(lp), hi16(lp)), 0, 0, 0, 0, lo16(lp), hi16(lp)); return 0;
    case WM_RBUTTONUP: if (lvn(h, NM_RCLICK, lhit(w, l, lo16(lp), hi16(lp)), 0, 0, 0, 0, lo16(lp), hi16(lp))) return 0; break;
    case WM_KEYDOWN: {
        notify(h, LVN_KEYDOWN, 8, [&](u32 p) { w16(p + 12, wp); w32(p + 16, lp); });
        if (!W(h) || !l->n()) return 0;
        int k = l->foc, p = per(w, l), pg = page(w, l) * p, dv = view(w) == LVS_LIST ? 1 : p, dh = view(w) == LVS_LIST ? p : 1;
        switch (wp) {
        case VK_UP: k -= dv; break; case VK_DOWN: k = k < 0 ? 0 : k + dv; break;
        case VK_LEFT: if (view(w) == LVS_REPORT) return 0; k -= dh; break;
        case VK_RIGHT: if (view(w) == LVS_REPORT) return 0; k += dh; break;
        case VK_PRIOR: k -= pg; break; case VK_NEXT: k += pg; break; case VK_HOME: k = 0; break; case VK_END: k = l->n() - 1; break;
        case VK_RETURN: notify(h, NM_RETURN); lvn(h, LVN_ITEMACTIVATE, k); return 0;
        case VK_SPACE: if (l->ok(k)) { if (l->ex & LVS_EX_CHECKBOXES) setstate(h, l, k, ((l->it[k].state >> 12) & 15) == 2 ? 0x1000 : 0x2000, 0xf000); else lv_pick(h, l, k, false, false); } return 0;
        default: return 0;
        }
        lv_pick(h, l, std::clamp(k, 0, l->n() - 1), keydown(VK_SHIFT), false); return 0;
    }
    }
    return defproc(h, m, wp, lp);
}

// ---------- tree view ----------
struct TNode { u32 id, parent; std::string s; u32 state = 0, lp = 0; int img = 0, simg = 0; std::vector<u32> kids; };
struct TV : Ctl { std::map<u32, TNode> n; std::vector<u32> roots; u32 next = 0x1000, sel = 0, iml = 0; int top = 0; };
static std::vector<u32>* tkids(TV* t, u32 p) { if (!p || p == 0xffff0000) return &t->roots; auto i = t->n.find(p); return i == t->n.end() ? nullptr : &i->second.kids; }
static void tflat(TV* t, const std::vector<u32>& v, int d, std::vector<std::pair<u32, int>>& o) {
    for (u32 k : v) { o.push_back({k, d}); if (t->n[k].state & TVIS_EXPANDED) tflat(t, t->n[k].kids, d + 1, o); }
}
static void tset(TNode& n, u32 p) {
    u32 mk = r32(p);
    if (mk & TVIF_TEXT) n.s = S(r32(p + 16));
    if (mk & TVIF_IMAGE) n.img = r32(p + 24); if (mk & TVIF_SELECTEDIMAGE) n.simg = r32(p + 28);
    if (mk & TVIF_PARAM) n.lp = r32(p + 36);
    if (mk & TVIF_STATE) n.state = (n.state & ~r32(p + 12)) | (r32(p + 8) & r32(p + 12));
}
static void tput(TV* t, u32 id, u32 p) { if (!t->n.count(id)) return; auto& n = t->n[id]; w32(p, 0x1c); w32(p + 4, id); w32(p + 8, n.state); w32(p + 36, n.lp); }
static u32 tvn(u32 h, TV* t, int code, u32 act, u32 o, u32 n) { return notify(h, code, 100, [&](u32 p) { w32(p + 12, act); tput(t, o, p + 16); tput(t, n, p + 56); }); }
static void tdel(u32 h, TV* t, u32 id) {
    if (!t->n.count(id)) return;
    for (u32 k : std::vector<u32>(t->n[id].kids)) tdel(h, t, k);
    tvn(h, t, TVN_DELETEITEMA, 0, id, 0); t->n.erase(id); if (t->sel == id) t->sel = 0;
}
static bool tsel(u32 h, TV* t, u32 id, u32 act) {
    if (id == t->sel) return true;
    if (tvn(h, t, TVN_SELCHANGINGA, act, t->sel, id)) return false;
    u32 o = t->sel; if (t->n.count(o)) t->n[o].state &= ~TVIS_SELECTED;
    t->sel = id; if (t->n.count(id)) t->n[id].state |= TVIS_SELECTED;
    invalidate(h); tvn(h, t, TVN_SELCHANGEDA, act, o, id); return true;
}
static void texp(u32 h, TV* t, u32 id, u32 act) {
    if (!t->n.count(id)) return; auto& n = t->n[id];
    bool e = act == TVE_TOGGLE ? !(n.state & TVIS_EXPANDED) : (act & 3) == TVE_EXPAND;
    if (tvn(h, t, TVN_ITEMEXPANDINGA, e ? TVE_EXPAND : TVE_COLLAPSE, 0, id) || !t->n.count(id)) return;
    auto& m = t->n[id]; m.state = e ? m.state | TVIS_EXPANDED | TVIS_EXPANDEDONCE : m.state & ~TVIS_EXPANDED;
    invalidate(h); tvn(h, t, TVN_ITEMEXPANDEDA, e ? TVE_EXPAND : TVE_COLLAPSE, 0, id);
}
static u32 tv_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0; auto sp = st<TV>(w); TV* t = sp.get();
    int rh = lg(w).th() + 3;
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_SETFONT: w->font = wp; return 0;
    case WM_GETFONT: return w->font;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_PAINT: {
        Gfx g = begin_paint(h, wp); g.fill(w->client(), syscolor(COLOR_WINDOW));
        std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f);
        for (int i = t->top; i < (int)f.size() && (i - t->top) * rh < w->ch(); i++) {
            auto& n = t->n[f[i].first]; int x = 4 + f[i].second * 19, y = (i - t->top) * rh;
            if (!n.kids.empty()) { g.frame(xywh(x, y + 4, 9, 9), 0x808080); g.fill(x + 2, y + 8, x + 7, y + 9, 0); if (!(n.state & TVIS_EXPANDED)) g.fill(x + 4, y + 6, x + 5, y + 11, 0); }
            x += 14; if (t->iml) { iml_draw(t->iml, n.img, g.dc, x, y); x += 18; }
            bool s = n.id == t->sel; if (s) g.fill(x, y, x + g.tw(n.s) + 4, y + rh, syscolor(COLOR_HIGHLIGHT));
            g.text(x + 2, y + 1, n.s, s ? 0xffffff : 0);
        }
        end_paint(h, g); return 0;
    }
    case TVM_INSERTITEMA: {
        u32 par = r32(lp), after = r32(lp + 4); auto* k = tkids(t, par); if (!k) return 0;
        TNode n; n.id = t->next += 4; n.parent = par == 0xffff0000 ? 0 : par; tset(n, lp + 8);
        auto at = k->end();
        if (after == 0xffff0001) at = k->begin();
        else if (after == 0xffff0003) { at = k->begin(); while (at != k->end() && lower(t->n[*at].s) < lower(n.s)) ++at; }
        else if (auto f = std::find(k->begin(), k->end(), after); f != k->end()) at = f + 1;
        k->insert(at, n.id); t->n[n.id] = n; invalidate(h); return n.id;
    }
    case TVM_DELETEITEM:
        if (!lp || lp == 0xffff0000) { for (u32 k : std::vector<u32>(t->roots)) tdel(h, t, k); t->roots.clear(); }
        else { if (!t->n.count(lp)) return 0; std::erase(*tkids(t, t->n[lp].parent), lp); tdel(h, t, lp); }
        invalidate(h); return 1;
    case TVM_EXPAND: texp(h, t, lp, wp); return 1;
    case TVM_GETCOUNT: return t->n.size();
    case TVM_GETINDENT: return 19;
    case TVM_SETIMAGELIST: { u32 o = t->iml; t->iml = lp; return o; }
    case TVM_GETIMAGELIST: return t->iml;
    case TVM_SELECTITEM: return (wp & 0xff) == TVGN_CARET ? tsel(h, t, lp, 0) : 1;
    case TVM_GETNEXTITEM: {
        if (wp == TVGN_ROOT) return t->roots.empty() ? 0 : t->roots[0];
        if (wp == TVGN_CARET) return t->sel;
        if (wp == TVGN_CHILD) { auto* k = tkids(t, lp); return k && !k->empty() ? (*k)[0] : 0; }
        if (wp == TVGN_FIRSTVISIBLE && !lp) return t->roots.empty() ? 0 : t->roots[0];
        if (!t->n.count(lp)) return 0;
        auto& n = t->n[lp]; if (wp == TVGN_PARENT) return n.parent;
        auto& k = *tkids(t, n.parent); auto it = std::find(k.begin(), k.end(), lp);
        if (wp == TVGN_NEXT) return it + 1 < k.end() ? it[1] : 0;
        if (wp == TVGN_PREVIOUS) return it > k.begin() ? it[-1] : 0;
        std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f);
        for (size_t i = 0; i < f.size(); i++) if (f[i].first == lp) {
            if (wp == TVGN_NEXTVISIBLE && i + 1 < f.size()) return f[i + 1].first;
            if (wp == TVGN_PREVIOUSVISIBLE && i) return f[i - 1].first;
        }
        return 0;
    }
    case TVM_GETITEMA: {
        u32 id = r32(lp + 4), mk = r32(lp); if (!t->n.count(id)) return 0; auto& n = t->n[id];
        if (mk & TVIF_TEXT) putstr(r32(lp + 16), n.s, r32(lp + 20));
        if (mk & TVIF_IMAGE) w32(lp + 24, n.img); if (mk & TVIF_SELECTEDIMAGE) w32(lp + 28, n.simg);
        if (mk & TVIF_PARAM) w32(lp + 36, n.lp); if (mk & TVIF_STATE) w32(lp + 8, n.state & r32(lp + 12));
        if (mk & TVIF_CHILDREN) w32(lp + 32, !n.kids.empty()); return 1;
    }
    case TVM_SETITEMA: { u32 id = r32(lp + 4); if (!t->n.count(id)) return 0; tset(t->n[id], lp); invalidate(h); return 1; }
    case TVM_GETITEMRECT: { u32 id = r32(lp); std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f); for (size_t i = 0; i < f.size(); i++) if (f[i].first == id) { putrc(lp, {wp ? 18 + f[i].second * 19 : 0, ((int)i - t->top) * rh, w->cw(), ((int)i - t->top + 1) * rh}); return 1; } return 0; }
    case TVM_HITTEST: { std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f); int i = t->top + (int)r32(lp + 4) / rh; u32 id = i >= 0 && i < (int)f.size() ? f[i].first : 0; w32(lp + 8, id ? TVHT_ONITEMLABEL : TVHT_NOWHERE); w32(lp + 12, id); return id; }
    case TVM_GETVISIBLECOUNT: return w->ch() / rh;
    case TVM_ENSUREVISIBLE: return 1;
    case TVM_GETITEMHEIGHT: return rh;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        set_focus(h); std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f); int i = t->top + hi16(lp) / rh;
        if (i < 0 || i >= (int)f.size()) return 0;
        if (lo16(lp) < 16 + f[i].second * 19 || m == WM_LBUTTONDBLCLK) texp(h, t, f[i].first, TVE_TOGGLE); else tsel(h, t, f[i].first, TVC_BYMOUSE);
        return 0;
    }
    case WM_LBUTTONUP: notify(h, NM_CLICK); return 0;
    case WM_MOUSEWHEEL: t->top = std::max(0, t->top - hi16(wp) / 40); invalidate(h); return 0;
    case WM_KEYDOWN: {
        std::vector<std::pair<u32, int>> f; tflat(t, t->roots, 0, f); if (f.empty()) return 0;
        int i = 0; while (i < (int)f.size() && f[i].first != t->sel) i++;
        if (wp == VK_UP || wp == VK_DOWN) { i = std::clamp(i + (wp == VK_UP ? -1 : 1), 0, (int)f.size() - 1); int pg = std::max(1, w->ch() / rh); if (i < t->top) t->top = i; if (i >= t->top + pg) t->top = i - pg + 1; tsel(h, t, f[i].first, TVC_BYKEYBOARD); }
        else if (wp == VK_RIGHT) texp(h, t, t->sel, TVE_EXPAND); else if (wp == VK_LEFT) texp(h, t, t->sel, TVE_COLLAPSE);
        return 0;
    }
    }
    return defproc(h, m, wp, lp);
}

void init_listview() {
    reg_builtin("SysListView32", lv_proc, K_COMMON, CS_DBLCLKS);
    reg_builtin("SysHeader32", hd_proc, K_COMMON, CS_DBLCLKS);
    reg_builtin("SysTreeView32", tv_proc, K_COMMON, CS_DBLCLKS);
}

}  // namespace ui

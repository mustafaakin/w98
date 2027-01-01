// Menus and accelerators.
#include "uiint.h"

namespace ui {

struct MItem { u32 type = 0, state = 0, id = 0, sub = 0, data = 0, chk = 0, unchk = 0, bmp = 0; std::string text; Rc r; int ow = 0, oh = 0; };
struct Menu { std::vector<MItem> it; bool popup = false, sys = false; u32 help = 0, data = 0, style = 0; int hot = -1; };
static std::map<u32, Menu> menus;
static u32 mnext = 0x50000;
static Menu* M(u32 h) { auto i = menus.find(h); return i == menus.end() ? nullptr : &i->second; }
static u32 mnew(bool popup) { menus[mnext += 4].popup = popup; return mnext; }
bool is_menu(u32 m) { return M(m) != nullptr; }
void destroy_menu(u32 m) {
    Menu* p = M(m); if (!p) return;
    auto v = p->it; menus.erase(m);
    for (auto& i : v) if (i.sub) destroy_menu(i.sub);
}
static bool sep(const MItem& i) { return i.type & MFT_SEPARATOR; }
static bool dis(const MItem& i) { return i.state & MFS_GRAYED; }
static MItem* find(u32 m, u32 id, u32 fl, Menu** owner = nullptr, int* idx = nullptr, int depth = 0) {
    Menu* p = M(m); if (!p || depth > 16) return nullptr;
    if (fl & MF_BYPOSITION) { if (id >= p->it.size()) return nullptr; if (owner) *owner = p; if (idx) *idx = id; return &p->it[id]; }
    MItem* fallback_ = nullptr; Menu* fo = nullptr; int fi = 0;
    for (size_t k = 0; k < p->it.size(); k++) {
        MItem& i = p->it[k];
        if (i.sub) {
            if (MItem* r = find(i.sub, id, fl, owner, idx, depth + 1)) return r;
            if (!fallback_ && (i.id == id || i.sub == id)) { fallback_ = &i; fo = p; fi = k; }
        } else if (i.id == id) { if (owner) *owner = p; if (idx) *idx = k; return &i; }
    }
    if (fallback_) { if (owner) *owner = fo; if (idx) *idx = fi; }
    return fallback_;
}
static const u32 TYPEMASK = MFT_BITMAP | MFT_MENUBARBREAK | MFT_MENUBREAK | MFT_OWNERDRAW | MFT_RADIOCHECK | MFT_SEPARATOR | MFT_RIGHTJUSTIFY;
static void from_flags(MItem& i, u32 fl, u32 id, u32 data) {
    i.type = fl & TYPEMASK; i.state = fl & MFS_MASK; i.text.clear(); i.bmp = 0;
    if (fl & MF_POPUP) { i.sub = id; i.id = id; if (Menu* s = M(id)) s->popup = true; } else { i.sub = 0; i.id = id; }
    if (fl & MF_BITMAP) i.bmp = data;
    else if (fl & MF_OWNERDRAW) i.data = data;
    else if (!(fl & MF_SEPARATOR)) { if (okp(data)) i.text = gstr(data); else if (!id && !(fl & MF_POPUP)) i.type |= MFT_SEPARATOR; }
}

// ---------- resources ----------
static std::string rdw(u32& p) { std::string s; while (r16(p)) { s += to_ansi(r16(p)); p += 2; } p += 2; return s; }
static void parse_std(u32 m, u32& p, int depth) {
    if (depth > 16) return;
    for (;;) {
        u32 fl = r16(p); p += 2; MItem i;
        i.type = fl & TYPEMASK; i.state = fl & MFS_MASK;
        if (fl & MF_POPUP) { i.text = rdw(p); i.sub = i.id = mnew(true); parse_std(i.sub, p, depth + 1); }
        else { i.id = r16(p); p += 2; i.text = rdw(p); if (!i.id && i.text.empty()) i.type |= MFT_SEPARATOR; }
        M(m)->it.push_back(i);
        if (fl & MF_END) return;
    }
}
static void parse_ex(u32 m, u32& p, u32 base, int depth) {
    if (depth > 16) return;
    for (;;) {
        p = base + ((p - base + 3) & ~3u);
        MItem i; i.type = r32(p); i.state = r32(p + 4); i.id = r32(p + 8); u32 res = r16(p + 12); p += 14;
        i.text = rdw(p);
        if (res & 1) { p = base + ((p - base + 3) & ~3u); i.sub = mnew(true); M(i.sub)->help = r32(p); p += 4; parse_ex(i.sub, p, base, depth + 1); }
        M(m)->it.push_back(i);
        if (res & 0x80) return;
    }
}
static u32 parse(u32 t) {
    if (!okp(t)) return 0;
    u32 ver = r16(t), off = r16(t + 2), m = mnew(false);
    if (ver == 0) { u32 p = t + 4 + off; parse_std(m, p, 0); }
    else if (ver == 1) { M(m)->help = r32(t + 4); u32 p = t + 4 + off; parse_ex(m, p, t, 0); }
    else { destroy_menu(m); return 0; }
    return m;
}
u32 load_menu(u32 inst, u32 name) { u32 r = res_find(inst, 4, name, nullptr); return r ? parse(r) : 0; }

// ---------- API ----------
U(LoadMenuA, 2) { return load_menu(a[0], a[1]); }
U(LoadMenuIndirectA, 1) { return parse(a[0]); }
U(CreateMenu, 0) { return mnew(false); }
U(CreatePopupMenu, 0) { return mnew(true); }
U(DestroyMenu, 1) { if (!M(a[0])) return 0; destroy_menu(a[0]); return 1; }
U(IsMenu, 1) { return is_menu(a[0]); }
static void touch(u32 m) { if (g_ui) for (u32 t : tops) if (Win* w = W(t); w && w->menu == m) nc_paint(t); }
U(AppendMenuA, 4) { Menu* p = M(a[0]); if (!p) return 0; MItem i; from_flags(i, a[1], a[2], a[3]); p->it.push_back(i); touch(a[0]); return 1; }
U(InsertMenuA, 5) {
    Menu* p = M(a[0]); if (!p) return 0; int idx = p->it.size();
    if (a[1] != 0xffffffff) { Menu* o; int k; if (find(a[0], a[1], a[2], &o, &k)) { p = o; idx = k; } else if (!(a[2] & MF_BYPOSITION)) return 0; }
    MItem i; from_flags(i, a[2], a[3], a[4]); p->it.insert(p->it.begin() + idx, i); touch(a[0]); return 1;
}
U(ModifyMenuA, 5) {
    MItem* i = find(a[0], a[1], a[2]); if (!i) return 0;
    u32 oldsub = i->sub, oldid = i->id; std::string oldtext = i->text; from_flags(*i, a[2], a[3], a[4]);
    if (oldsub && i->sub == oldsub) i->id = oldid;
    if (oldsub && !(a[2] & MF_POPUP)) i->sub = oldsub;  // without MF_POPUP the existing submenu stays attached
    if (a[2] & MF_OWNERDRAW) { i->text = oldtext; i->ow = 0; }
    touch(a[0]); return 1;
}
static u32 remove(u32 m, u32 id, u32 fl, bool del) {
    Menu* o; int k; MItem* i = find(m, id, fl, &o, &k); if (!i) return 0;
    u32 sub = i->sub; o->it.erase(o->it.begin() + k); if (del && sub) destroy_menu(sub); touch(m); return 1;
}
U(DeleteMenu, 3) { return remove(a[0], a[1], a[2], true); }
U(RemoveMenu, 3) { return remove(a[0], a[1], a[2], false); }
U(ChangeMenuA, 5) {
    u32 fl = a[4];
    if (fl & MF_APPEND) return guest_call(api_find("user32.dll", "AppendMenuA"), {a[0], fl & ~MF_APPEND, a[3], a[2]});
    if (fl & MF_DELETE) return remove(a[0], a[1], fl, true);
    if (fl & MF_REMOVE) return remove(a[0], a[1], fl, false);
    if (fl & MF_CHANGE) return guest_call(api_find("user32.dll", "ModifyMenuA"), {a[0], a[1], fl & ~MF_CHANGE, a[3], a[2]});
    return guest_call(api_find("user32.dll", "InsertMenuA"), {a[0], a[1], fl, a[3], a[2]});
}
U(CheckMenuItem, 3) { MItem* i = find(a[0], a[1], a[2]); if (!i) return -1; u32 o = i->state & MFS_CHECKED; i->state = (i->state & ~MFS_CHECKED) | (a[2] & MFS_CHECKED); return o; }
U(EnableMenuItem, 3) { MItem* i = find(a[0], a[1], a[2]); if (!i) return -1; u32 o = i->state & MFS_GRAYED; i->state = (i->state & ~MFS_GRAYED) | (a[2] & MFS_GRAYED); if (o != (a[2] & MFS_GRAYED)) touch(a[0]); return o; }
U(HiliteMenuItem, 4) { MItem* i = find(a[1], a[2], a[3]); if (!i) return 0; i->state = (i->state & ~MFS_HILITE) | (a[3] & MFS_HILITE); return 1; }
U(CheckMenuRadioItem, 5) {
    Menu* o; int k; if (!find(a[0], a[1], a[4], &o, &k)) return 0;
    for (int j = 0; j < (int)o->it.size(); j++) {
        u32 v = (a[4] & MF_BYPOSITION) ? j : o->it[j].id;
        if (v < a[1] || v > a[2]) continue;
        if (v == a[3]) { o->it[j].type |= MFT_RADIOCHECK; o->it[j].state |= MFS_CHECKED; } else o->it[j].state &= ~MFS_CHECKED;
    }
    return 1;
}
U(GetMenuItemCount, 1) { Menu* p = M(a[0]); return p ? p->it.size() : -1; }
U(GetMenuItemID, 2) { MItem* i = find(a[0], a[1], MF_BYPOSITION); return !i || i->sub ? -1 : i->id; }
U(GetSubMenu, 2) { MItem* i = find(a[0], a[1], MF_BYPOSITION); return i ? i->sub : 0; }
U(GetMenuState, 3) {
    MItem* i = find(a[0], a[1], a[2]); if (!i) return -1;
    u32 f = i->type | i->state;
    if (i->sub) return ((M(i->sub) ? M(i->sub)->it.size() : 0) << 8) | ((f | MF_POPUP) & 0xff);
    return f;
}
U(GetMenuStringA, 5) {
    MItem* i = find(a[0], a[1], a[4]); if (!i) return 0;
    if (!a[2] || !a[3]) return i->text.size();
    return putstr(a[2], i->text, a.i(3));
}
U(GetMenuCheckMarkDimensions, 0) { return mklong(13, 13); }
U(SetMenuItemBitmaps, 5) { MItem* i = find(a[0], a[1], a[2]); if (!i) return 0; i->unchk = a[3]; i->chk = a[4]; return 1; }
U(SetMenuDefaultItem, 3) {
    Menu* p = M(a[0]); if (!p) return 0;
    for (auto& i : p->it) i.state &= ~MFS_DEFAULT;
    if (a[1] == 0xffffffff) return 1;
    MItem* i = find(a[0], a[1], a[2] ? MF_BYPOSITION : 0); if (!i) return 0; i->state |= MFS_DEFAULT; return 1;
}
U(GetMenuDefaultItem, 3) {
    Menu* p = M(a[0]); if (!p) return -1;
    for (size_t k = 0; k < p->it.size(); k++) if (p->it[k].state & MFS_DEFAULT) return a[1] ? k : p->it[k].id;
    return -1;
}
U(SetMenuContextHelpId, 2) { Menu* p = M(a[0]); if (p) p->help = a[1]; return p != nullptr; }
U(GetMenuContextHelpId, 1) { Menu* p = M(a[0]); return p ? p->help : 0; }
static void set_info(MItem& i, u32 p) {
    u32 mk = r32(p + 4);
    if (mk & (MIIM_TYPE | MIIM_FTYPE)) i.type = r32(p + 8);
    if (mk & MIIM_STATE) i.state = r32(p + 12);
    if (mk & MIIM_ID) i.id = r32(p + 16);
    if (mk & MIIM_SUBMENU) { i.sub = r32(p + 20); if (Menu* s = M(i.sub)) s->popup = true; }
    if (mk & MIIM_CHECKMARKS) { i.chk = r32(p + 24); i.unchk = r32(p + 28); }
    if (mk & MIIM_DATA) i.data = r32(p + 32);
    if (mk & MIIM_STRING) i.text = S(r32(p + 36));
    else if (mk & MIIM_TYPE) { if (i.type & MFT_BITMAP) i.bmp = r32(p + 36); else if (!(i.type & (MFT_OWNERDRAW | MFT_SEPARATOR))) i.text = S(r32(p + 36)); }
    if ((mk & MIIM_BITMAP) && r32(p) >= 48) i.bmp = r32(p + 44);
}
U(GetMenuItemInfoA, 4) {
    MItem* i = find(a[0], a[1], a[2] ? MF_BYPOSITION : 0); u32 p = a[3]; if (!i || !okp(p)) return 0;
    u32 mk = r32(p + 4);
    if (mk & (MIIM_TYPE | MIIM_FTYPE)) w32(p + 8, i->type);
    if (mk & MIIM_STATE) w32(p + 12, i->state);
    if (mk & MIIM_ID) w32(p + 16, i->id);
    if (mk & MIIM_SUBMENU) w32(p + 20, i->sub);
    if (mk & MIIM_CHECKMARKS) { w32(p + 24, i->chk); w32(p + 28, i->unchk); }
    if (mk & MIIM_DATA) w32(p + 32, i->data);
    if ((mk & MIIM_TYPE) && (i->type & MFT_BITMAP)) w32(p + 36, i->bmp);
    else if ((mk & MIIM_STRING) || ((mk & MIIM_TYPE) && !(i->type & (MFT_OWNERDRAW | MFT_SEPARATOR)))) {
        u32 buf = r32(p + 36), cap = r32(p + 40);
        w32(p + 40, okp(buf) && cap ? putstr(buf, i->text, cap) : i->text.size());
    }
    if ((mk & MIIM_BITMAP) && r32(p) >= 48) w32(p + 44, i->bmp);
    return 1;
}
U(SetMenuItemInfoA, 4) { MItem* i = find(a[0], a[1], a[2] ? MF_BYPOSITION : 0); if (!i || !okp(a[3])) return 0; set_info(*i, a[3]); touch(a[0]); return 1; }
U(InsertMenuItemA, 4) {
    Menu* p = M(a[0]); if (!p || !okp(a[3])) return 0; int idx = p->it.size();
    Menu* o; int k; if (find(a[0], a[1], a[2] ? MF_BYPOSITION : 0, &o, &k)) { p = o; idx = k; }
    MItem i; set_info(i, a[3]); p->it.insert(p->it.begin() + idx, i); touch(a[0]); return 1;
}
U(GetMenuInfo, 2) { Menu* p = M(a[0]); if (!p) return 0; w32(a[1] + 8, p->style); w32(a[1] + 20, p->help); w32(a[1] + 24, p->data); return 1; }
U(SetMenuInfo, 2) { Menu* p = M(a[0]); if (!p) return 0; u32 mk = r32(a[1] + 4); if (mk & MIM_STYLE) p->style = r32(a[1] + 8); if (mk & MIM_HELPID) p->help = r32(a[1] + 20); if (mk & MIM_MENUDATA) p->data = r32(a[1] + 24); return 1; }
U(GetSystemMenu, 2) {
    Win* w = W(a[0]); if (!w) return 0;
    if (a[1]) { destroy_menu(w->sysmenu); w->sysmenu = 0; return 0; }
    if (!M(w->sysmenu)) {
        w->sysmenu = mnew(true); Menu* p = M(w->sysmenu); p->sys = true;
        auto add = [&](u32 id, const char* t, u32 st = 0) { MItem i; i.id = id; i.text = t; i.state = st; if (!id) i.type = MFT_SEPARATOR; p->it.push_back(i); };
        add(SC_RESTORE, "&Restore", MFS_GRAYED); add(SC_MOVE, "&Move"); add(SC_SIZE, "&Size", (w->style & WS_THICKFRAME) ? 0 : MFS_GRAYED);
        add(SC_MINIMIZE, "Mi&nimize", (w->style & WS_MINIMIZEBOX) ? 0 : MFS_GRAYED); add(SC_MAXIMIZE, "Ma&ximize", (w->style & WS_MAXIMIZEBOX) ? 0 : MFS_GRAYED);
        add(0, ""); add(SC_CLOSE, "&Close\tAlt+F4");
    }
    return w->sysmenu;
}

// ---------- layout and drawing ----------
static std::string label(const MItem& i) { return i.text.substr(0, i.text.find_first_of("\t\b")); }
static std::string accel(const MItem& i) { size_t k = i.text.find_first_of("\t\b"); return k == std::string::npos ? "" : i.text.substr(k + 1); }
static int bar_layout(Menu* p, int width) {
    Gfx g(measure_dc(), def_font()); int x = 0, y = 0;
    for (auto& i : p->it) {
        int w = ((i.type & MFT_OWNERDRAW) && i.ow > 0 ? i.ow : g.tw(strip_amp(label(i)))) + 12;
        if (x > 0 && x + w > width && width > 0) { x = 0; y += 18; }
        i.r = xywh(x, y, w, 18); x += w;
    }
    return y + 19;
}
int menubar_height(u32 m, int width) { Menu* p = M(m); return p && !p->it.empty() ? bar_layout(p, width) : 0; }
static u32 overlay;  // fullscreen window whose menu bar is drawn over the game
static Rc bar_origin(Win* w) {
    if (overlay && w->hwnd == overlay) return {0, 0, w->wr.w(), 19};
    Rc a = nc_adjust(w->style, w->exstyle & ~WS_EX_CLIENTEDGE, false);
    return {a.l, a.t, w->wr.w() - a.r, a.t + 19};
}
static bool owner_ok(u32 h) { Win* w = W(h); return w && cur && w->thr == cur && !w->destroying; }
static void bar_measure(u32 h, u32 m) {
    Menu* p = M(m);
    for (size_t k = 0; p && k < p->it.size(); k++) {
        MItem i = p->it[k];
        if (!(i.type & MFT_OWNERDRAW) || i.ow > 0 || !owner_ok(h)) continue;
        GBuf b({ODT_MENU, 0, i.id, 60, 18, i.data}); send(h, WM_MEASUREITEM, 0, b);
        p = M(m); if (!p || k >= p->it.size()) return;
        p->it[k].ow = std::clamp<int>(b[3], 1, 2000);
    }
}
void draw_menubar(const Gfx& g, u32 h, const Rc& r) {
    Win* w = W(h); Menu* p = w ? M(w->menu) : nullptr; if (!p) return;
    u32 hm = w->menu;
    bar_measure(h, hm);
    w = W(h); p = w && w->menu == hm ? M(hm) : nullptr; if (!p) return;
    bar_layout(p, r.w());
    g.fill(r, syscolor(COLOR_MENU));
    for (size_t k = 0; k < p->it.size(); k++) {
        MItem i = p->it[k]; Rc q = i.r.off(r.l, r.t);
        bool hot = (int)k == p->hot;
        if ((i.type & MFT_OWNERDRAW) && owner_ok(h)) {
            u32 saved = G("SaveDC", {g.dc});
            G("SelectObject", {g.dc, def_font()});
            G("SetTextColor", {g.dc, syscolor(dis(i) ? COLOR_GRAYTEXT : COLOR_MENUTEXT)});
            G("SetBkColor", {g.dc, syscolor(COLOR_MENU)});
            GBuf b({ODT_MENU, 0, i.id, ODA_DRAWENTIRE, (hot ? ODS_SELECTED : 0) | (dis(i) ? ODS_GRAYED : 0), hm, g.dc, (u32)q.l, (u32)q.t, (u32)q.r, (u32)q.b, i.data});
            send(h, WM_DRAWITEM, 0, b);
            if (saved) G("RestoreDC", {g.dc, saved});
            if (!(p = M(hm))) return;
            continue;
        }
        if (hot) g.fill(q, syscolor(COLOR_HIGHLIGHT));
        u32 c = dis(i) ? syscolor(COLOR_GRAYTEXT) : hot ? syscolor(COLOR_HIGHLIGHTTEXT) : syscolor(COLOR_MENUTEXT);
        g.draw(label(i), q, DT_CENTER | DT_VCENTER | DT_SINGLELINE, c);
    }
}
bool menu_overlay() {
    if (!overlay) return false;
    Win* w = W(overlay);
    if (w && g_ui) {
        int bh = menubar_height(w->menu, w->wr.w());
        Gfx g(gdi_window_dc(DESKTOP, 0, 0, g_screen_w, g_screen_h), def_font());
        draw_menubar(g, overlay, {0, 0, w->wr.w(), bh});
        gdi_window_release(g.dc); desk_touch();
    }
    return true;
}
struct Pop : Ctl { u32 menu, owner; int hot = -1; };
static void pop_layout(Menu* p, u32 owner, int& W_, int& H_) {
    Gfx g(measure_dc(), def_font()); int tw = 0, aw = 0, y = 3;
    for (size_t k = 0; k < p->it.size(); k++) {
        MItem i = p->it[k]; int ih = sep(i) ? 9 : 18;
        if (i.type & MFT_OWNERDRAW) {
            GBuf b({ODT_MENU, 0, i.id, 100, 18, i.data}); send(owner, WM_MEASUREITEM, 0, b);
            p->it[k].ow = b[3]; ih = p->it[k].oh = std::max<int>(4, b[4]); tw = std::max<int>(tw, b[3]);
        } else if (i.type & MFT_BITMAP) { int bw = 0, bh = 0; if (gdi_bitmap_size(i.bmp, bw, bh)) { tw = std::max(tw, bw); ih = bh + 4; } }
        else { tw = std::max(tw, g.tw(strip_amp(label(i)))); aw = std::max(aw, g.tw(accel(i))); }
        p->it[k].r = {3, y, 0, y + ih}; y += ih;
    }
    W_ = std::max(60, tw + (aw ? aw + 16 : 0) + 40); H_ = y + 3;
    for (auto& i : p->it) i.r.r = W_ - 3;
}
static u32 pop_proc(u32 h, u32 m, u32 wp, u32 lp) {
    auto s = ctl<Pop>(h); Win* w = W(h);
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_ERASEBKGND) return 1;
    if (m != WM_PAINT || !s) return defproc(h, m, wp, lp);
    Menu* p = M(s->menu); if (!p) return 0;
    Gfx g = begin_paint(h, wp);
    g.fill(w->client(), syscolor(COLOR_MENU)); g.edge(w->client(), EDGE_RAISED);
    for (size_t k = 0; k < p->it.size(); k++) {
        MItem i = p->it[k]; Rc r = i.r; bool hot = (int)k == s->hot;
        if (sep(i)) { g.edge({r.l + 1, r.t + 3, r.r - 1, r.t + 5}, EDGE_ETCHED, BF_TOP); continue; }
        if (i.type & MFT_OWNERDRAW) {
            GBuf b({ODT_MENU, 0, i.id, ODA_DRAWENTIRE, (hot ? ODS_SELECTED : 0) | (dis(i) ? ODS_GRAYED : 0) | ((i.state & MFS_CHECKED) ? ODS_CHECKED : 0), s->menu, g.dc, (u32)r.l, (u32)r.t, (u32)r.r, (u32)r.b, i.data});
            send(s->owner, WM_DRAWITEM, 0, b); continue;
        }
        if (hot) g.fill(r, syscolor(COLOR_HIGHLIGHT));
        u32 c = dis(i) ? syscolor(COLOR_GRAYTEXT) : hot ? syscolor(COLOR_HIGHLIGHTTEXT) : syscolor(COLOR_MENUTEXT);
        if (i.state & MFS_CHECKED) {
            if (i.type & MFT_RADIOCHECK) g.fill(r.l + 6, r.t + 7, r.l + 11, r.t + 12, c);
            else for (int d = 0; d < 3; d++) { g.line(r.l + 5, r.t + 8 + d, r.l + 7, r.t + 10 + d, c); g.line(r.l + 7, r.t + 10 + d, r.l + 11, r.t + 6 + d, c); }
        }
        if (i.type & MFT_BITMAP) gdi_blit_bitmap(g.dc, r.l + 18, r.t + 2, i.bmp);
        else {
            Gfx f = g; if (i.state & MFS_DEFAULT) f.font = bold_font();
            f.draw(label(i), {r.l + 18, r.t, r.r, r.b}, DT_VCENTER | DT_SINGLELINE, c);
            g.draw(accel(i), {r.l, r.t, r.r - 16, r.b}, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, c);
        }
        if (i.sub) g.arrow(r.r - 8, (r.t + r.b) / 2, 3, c);
    }
    end_paint(h, g); return 0;
}

// ---------- tracking ----------
struct Track { std::vector<u32> stack; u32 owner, flags; u32 result = 0; bool done = false; int bar = -1; };
static Track* tracking;
static void pop_close(Track& t, size_t keep) {
    while (t.stack.size() > keep) {
        u32 h = t.stack.back(); t.stack.pop_back();
        if (Win* w = W(h)) { Rc r = w->wr; destroy_window(h); expose(r); }
    }
}
static void pop_open(Track& t, u32 m, int idx, int x, int y, int alt = -1) {
    if (!(t.flags & TPM_NONOTIFY)) send(t.owner, WM_INITMENUPOPUP, m, mklong(idx, M(m) && M(m)->sys));
    Menu* p = M(m); if (!p || p->it.empty()) return;
    int w, h; pop_layout(p, t.owner, w, h);
    if (t.stack.empty()) {
        if (t.flags & TPM_CENTERALIGN) x -= w / 2; else if (t.flags & TPM_RIGHTALIGN) x -= w;
        if (t.flags & TPM_VCENTERALIGN) y -= h / 2; else if (t.flags & TPM_BOTTOMALIGN) y -= h;
    }
    if (x + w > g_screen_w) x = alt >= 0 ? alt - w : g_screen_w - w;
    if (y + h > g_screen_h) y = g_screen_h - h;
    CreateArgs c; c.cls = "#32768"; c.style = WS_POPUP | WS_VISIBLE; c.exstyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW; c.internal = true;
    c.x = std::max(0, x); c.y = std::max(0, y); c.w = w; c.h = h;
    u32 hw = create_window(c);
    auto s = std::make_shared<Pop>(); s->menu = m; s->owner = t.owner; W(hw)->ctl = s;
    t.stack.push_back(hw);
}
static void pop_hot(Track& t, size_t lvl, int k, bool open) {
    auto s = ctl<Pop>(t.stack[lvl]); Menu* p = s ? M(s->menu) : nullptr; if (!p) return;
    if (s->hot != k) {
        pop_close(t, lvl + 1); s->hot = k; invalidate(t.stack[lvl]);
        if (k >= 0 && !(t.flags & TPM_NONOTIFY)) { MItem i = p->it[k]; send(t.owner, WM_MENUSELECT, mklong(i.sub ? k : i.id, i.type | i.state | (i.sub ? MF_POPUP : 0) | MF_HILITE), s->menu); }
    }
    p = M(s->menu);
    if (open && p && k >= 0 && k < (int)p->it.size() && p->it[k].sub && !dis(p->it[k]) && t.stack.size() == lvl + 1) {
        Rc r = W(t.stack[lvl])->wr; pop_open(t, p->it[k].sub, k, r.r - 3, r.t + p->it[k].r.t - 3, r.l + 3);
    }
}
static int step_item(Menu* p, int k, int d) {
    int n = p->it.size(); if (!n) return -1;
    if (k < 0) k = d > 0 ? -1 : 0;
    for (int j = 0; j < n; j++) { k = (k + d + n) % n; if (!sep(p->it[k])) return k; }
    return -1;
}
static void choose(Track& t, size_t lvl, int k) {
    auto s = ctl<Pop>(t.stack[lvl]); Menu* p = M(s->menu);
    if (!p || k < 0 || k >= (int)p->it.size()) return;
    MItem i = p->it[k];
    if (dis(i) || sep(i)) return;
    if (i.sub) { pop_hot(t, lvl, k, true); if (t.stack.size() > lvl + 1) if (Menu* q = M(i.sub)) pop_hot(t, lvl + 1, step_item(q, -1, 1), false); return; }
    t.result = i.id; t.done = true;
}
static void bar_open(Track& t, int k, bool kb) {
    Win* w = W(t.owner); Menu* p = w ? M(w->menu) : nullptr; if (!p || k < 0 || k >= (int)p->it.size()) return;
    pop_close(t, 0); t.bar = p->hot = k; if (!menu_overlay()) nc_paint(t.owner);
    w = W(t.owner); p = w ? M(w->menu) : nullptr; if (!p || k >= (int)p->it.size()) return;
    MItem i = p->it[k];
    if (!i.sub) { if (!dis(i) && !kb) { t.result = i.id; t.done = true; } return; }
    Rc o = bar_origin(w), s = screen_rect(t.owner);
    pop_open(t, i.sub, k, s.l + o.l + i.r.l, s.t + o.t + i.r.b);
    if (kb && !t.stack.empty()) if (Menu* q = M(i.sub)) pop_hot(t, 0, step_item(q, -1, 1), false);
}
static int bar_hit(u32 h, int x, int y) {
    Win* w = W(h); Menu* p = w ? M(w->menu) : nullptr; if (!p) return -1;
    Rc o = bar_origin(w), s = screen_rect(h);
    for (size_t k = 0; k < p->it.size(); k++) if (p->it[k].r.in(x - s.l - o.l, y - s.t - o.t)) return k;
    return -1;
}
static u32 track(Track& t, bool bar) {
    tracking = &t; bool armed = !keydown(VK_LBUTTON) && !keydown(VK_RBUTTON);
    while (!t.done && W(t.owner)) {
        Msg m;
        if (!get_msg(m)) { cur->msgs.push_back(m); break; }
        if (msg_filter(m, MSGF_MENU)) continue;
        bool mouse = (m.msg >= WM_MOUSEFIRST && m.msg <= WM_MOUSELAST) || (m.msg >= WM_NCMOUSEMOVE && m.msg <= WM_NCMBUTTONDBLCLK);
        if (mouse) {
            u32 mm = m.msg < WM_MOUSEFIRST ? m.msg - WM_NCMOUSEMOVE + WM_MOUSEMOVE : m.msg;
            int lvl = -1, k = -1;
            for (int j = t.stack.size() - 1; j >= 0; j--) {
                Win* w = W(t.stack[j]); if (!w || !w->wr.in(g_mx, g_my)) continue;
                lvl = j; Menu* p = M(ctl<Pop>(t.stack[j])->menu);
                if (p) for (size_t q = 0; q < p->it.size(); q++) if (p->it[q].r.in(g_mx - w->wr.l, g_my - w->wr.t) && !sep(p->it[q])) k = q;
                break;
            }
            int bk = bar ? bar_hit(t.owner, g_mx, g_my) : -1;
            if (mm == WM_MOUSEMOVE) {
                if (lvl >= 0) pop_hot(t, lvl, k, true);
                else if (bk >= 0 && bk != t.bar) bar_open(t, bk, false);
            } else if (mm == WM_LBUTTONDOWN || mm == WM_RBUTTONDOWN || mm == WM_LBUTTONDBLCLK) {
                armed = true;
                if (lvl < 0) { if (bk >= 0 && bk != t.bar) bar_open(t, bk, false); else t.done = true; }
                else if (k >= 0) pop_hot(t, lvl, k, true);
            } else if (mm == WM_LBUTTONUP || mm == WM_RBUTTONUP) {
                if (lvl >= 0 && k >= 0) choose(t, lvl, k);
                else if (armed && lvl < 0 && bk < 0) t.done = true;
                armed = true;
            }
            continue;
        }
        if (m.msg == WM_KEYDOWN || m.msg == WM_SYSKEYDOWN) {
            size_t lvl = t.stack.empty() ? 0 : t.stack.size() - 1;
            auto s = t.stack.empty() ? nullptr : ctl<Pop>(t.stack[lvl]); Menu* p = s ? M(s->menu) : nullptr;
            Menu* bm = bar && W(t.owner) ? M(W(t.owner)->menu) : nullptr;
            switch (m.wp) {
            case VK_ESCAPE: if (t.stack.size() > 1) pop_close(t, lvl); else t.done = true; break;
            case VK_MENU: case VK_F10: t.done = true; break;
            case VK_F3: if (overlay) t.done = true; else translate(m); break;
            case VK_UP: if (p) pop_hot(t, lvl, step_item(p, s->hot, -1), false); break;
            case VK_DOWN: if (p) pop_hot(t, lvl, step_item(p, s->hot, 1), false); break;
            case VK_LEFT: if (t.stack.size() > 1) pop_close(t, lvl); else if (bm) bar_open(t, step_item(bm, t.bar, -1), true); break;
            case VK_RIGHT:
                if (p && s->hot >= 0 && p->it[s->hot].sub) choose(t, lvl, s->hot);
                else if (bm) bar_open(t, step_item(bm, t.bar, 1), true);
                break;
            case VK_RETURN: if (p) choose(t, lvl, s->hot); else t.done = true; break;
            default: translate(m);
            }
            continue;
        }
        if (m.msg == WM_CHAR || m.msg == WM_SYSCHAR) {
            if (t.stack.empty()) continue;
            size_t lvl = t.stack.size() - 1; Menu* p = M(ctl<Pop>(t.stack[lvl])->menu);
            if (p) for (size_t k = 0; k < p->it.size(); k++) if ((u8)mnemonic(p->it[k].text) == tolower(m.wp & 255) && m.wp) { choose(t, lvl, k); break; }
            continue;
        }
        if (is_key_msg(m.msg)) continue;
        dispatch(m);
    }
    pop_close(t, 0); tracking = nullptr;
    if (bar) if (Win* w = W(t.owner)) if (Menu* p = M(w->menu)) { p->hot = -1; nc_paint(t.owner); }
    if (!(t.flags & TPM_NONOTIFY)) { send(t.owner, WM_MENUSELECT, mklong(0, 0xffff), 0); send(t.owner, WM_EXITMENULOOP, !bar, 0); }
    return t.result;
}
u32 track_popup(u32 m, u32 flags, int x, int y, u32 owner) {
    Menu* p = M(m); if (!p || !W(owner) || tracking) return 0;
    if (!g_ui) return 0;
    Track t; t.owner = owner; t.flags = flags;
    if (!(flags & TPM_NONOTIFY)) { send(owner, WM_ENTERMENULOOP, 1, 0); send(owner, WM_INITMENU, m, 0); }
    pop_open(t, m, 0, x, y);
    if (t.stack.empty()) return 0;
    u32 r = track(t, false);
    if (flags & TPM_RETURNCMD) return r;
    if (r && !(flags & TPM_NONOTIFY)) post(owner, WM_COMMAND, r, 0);
    return 1;
}
static void bar_track(u32 h, int k, bool kb) {
    Win* w = W(h); if (!w || tracking || k < 0) return;
    Track t; t.owner = h; t.flags = 0;
    send(h, WM_ENTERMENULOOP, 0, 0); send(h, WM_INITMENU, w->menu, 0);
    bar_open(t, k, kb);
    if (u32 r = track(t, true)) post(h, WM_COMMAND, r, 0);
}
void track_menubar(u32 h, int x, int y) { bar_track(h, bar_hit(h, x, y), false); }
void menu_key(u32 h, int ch) {
    Win* w = W(h); Menu* p = w ? M(w->menu) : nullptr; if (!p) return;
    if (g_excl && w->flat && !ch && !tracking) {
        overlay = h; bar_layout(p, w->wr.w()); menu_overlay();
        bar_track(h, 0, true);
        overlay = 0; return;
    }
    Rc o = bar_origin(w); bar_layout(p, o.w());
    if (!ch) { bar_track(h, 0, true); return; }
    bool od = false;
    for (size_t k = 0; k < p->it.size(); k++) {
        if (p->it[k].type & MFT_OWNERDRAW) { od = true; continue; }
        if ((u8)mnemonic(p->it[k].text) == tolower(ch & 255)) { bar_track(h, k, true); return; }
    }
    if (od && !tracking) {  // owner-drawn items resolve mnemonics through WM_MENUCHAR
        u32 r = send(h, WM_MENUCHAR, ch & 0xffff, w->menu);
        if ((r >> 16) == 2 || (r >> 16) == 3) bar_track(h, r & 0xffff, true);
    }
}
U(TrackPopupMenu, 7) { return track_popup(a[0], a[1], a.i(2), a.i(3), a[5]); }
U(TrackPopupMenuEx, 6) { return track_popup(a[0], a[1], a.i(2), a.i(3), a[4]); }
U(EndMenu, 0) { if (tracking) tracking->done = true; return 1; }
U(GetMenuItemRect, 4) {
    Win* w = W(a[0]); MItem* i = find(a[1], a[2], MF_BYPOSITION); if (!w || !i) return 0;
    Rc o = bar_origin(w), s = screen_rect(a[0]);
    if (w->menu == a[1]) bar_layout(M(a[1]), o.w());
    putrc(a[3], i->r.off(s.l + o.l, s.t + o.t)); return 1;
}
U(MenuItemFromPoint, 4) { return bar_hit(a[0], a.i(2), a.i(3)); }

// ---------- accelerators ----------
struct Acc { u8 f; u16 key, cmd; };
static std::map<u32, std::vector<Acc>> accels;
static std::map<u32, u32> accache;
static u32 anext = 0x60000;
U(LoadAcceleratorsA, 2) {
    u32 n = 0, r = res_find(a[0], 9, a[1], &n); if (!r) return 0;
    if (accache.count(r)) return accache[r];
    auto& v = accels[anext += 4];
    for (u32 o = 0; o + 8 <= n; o += 8) { u16 f = r16(r + o); v.push_back({(u8)(f & 0x7f), r16(r + o + 2), r16(r + o + 4)}); if (f & 0x80) break; }
    return accache[r] = anext;
}
U(CreateAcceleratorTableA, 2) {
    if (!okp(a[0]) || a.i(1) <= 0) return 0;
    auto& v = accels[anext += 4];
    for (int i = 0; i < a.i(1); i++) { u32 p = a[0] + 6 * i; v.push_back({r8(p), r16(p + 2), r16(p + 4)}); }
    return anext;
}
U(CopyAcceleratorTableA, 3) {
    auto it = accels.find(a[0]); if (it == accels.end()) return 0;
    if (!a[1]) return it->second.size();
    int n = std::min<int>(a.i(2), it->second.size());
    for (int i = 0; i < n; i++) { u32 p = a[1] + 6 * i; auto& c = it->second[i]; w16(p, c.f); w16(p + 2, c.key); w16(p + 4, c.cmd); }
    return n;
}
U(DestroyAcceleratorTable, 1) { return accels.count(a[0]) ? 1 : 0; }
U(TranslateAcceleratorA, 3) {
    auto it = accels.find(a[1]); Win* w = W(a[0]); if (it == accels.end() || !w) return 0;
    Msg m = get_msg_at(a[2]);
    if (m.msg != WM_KEYDOWN && m.msg != WM_SYSKEYDOWN && m.msg != WM_CHAR && m.msg != WM_SYSCHAR) return 0;
    bool virt = m.msg == WM_KEYDOWN || m.msg == WM_SYSKEYDOWN;
    u8 mods = (keydown(VK_SHIFT) ? FSHIFT : 0) | (keydown(VK_CONTROL) ? FCONTROL : 0) | (keydown(VK_MENU) ? FALT : 0);
    for (Acc c : it->second) {
        if (c.key != m.wp || ((c.f & FVIRTKEY) != 0) != virt) continue;
        if (virt ? (c.f & (FSHIFT | FCONTROL | FALT)) != mods : ((c.f ^ mods) & FALT) != 0) continue;
        if (w->menu && find(w->menu, c.cmd, 0)) {
            send(a[0], WM_INITMENU, w->menu, 0);
            // Give the owner a chance to update the item's state.
            std::function<void(u32, int)> init = [&](u32 mm, int d) {
                Menu* p = M(mm); if (!p || d > 8) return;
                for (size_t k = 0; k < p->it.size(); k++) if (u32 s = p->it[k].sub; s && find(s, c.cmd, 0)) { send(a[0], WM_INITMENUPOPUP, s, k); init(s, d + 1); return; }
            };
            init(w->menu, 0);
            MItem* i = find(w->menu, c.cmd, 0);
            if (i && dis(*i)) return 1;
        }
        send(a[0], WM_COMMAND, mklong(c.cmd, 1), 0);
        return 1;
    }
    return 0;
}
U(TranslateMDISysAccel, 2) { return 0; }

void reset_menus() { menus.clear(); accels.clear(); accache.clear(); tracking = nullptr; }
void init_menu() { reg_builtin("#32768", pop_proc, K_MENU, CS_SAVEBITS | CS_DBLCLKS, 4); }

}  // namespace ui

// Win16 USER: message translation between the 16-bit and 32-bit layouts, and the message queue calls.
#include "user16.h"

namespace u16w {

// A translation in flight, so that a round trip (32->16->32 or 16->32->16) reuses the original arguments.
struct Xlat { Thread* t; bool up; u32 h, m32, w32, l32, m16, w16, l16; };
static std::vector<Xlat> inflight;
static Xlat* find_x(bool up, u32 h, u32 m, u32 wp, u32 lp) {
    for (auto it = inflight.rbegin(); it != inflight.rend(); ++it) {
        if (it->t != cur || it->up != up || it->h != h) continue;
        if (up ? (it->m32 == m && it->w32 == wp && it->l32 == lp) : (it->m16 == m && it->w16 == wp && it->l16 == lp)) return &*it;
    }
    return nullptr;
}
struct Push {
    Push(bool up, u32 h, u32 m32, u32 w32, u32 l32, u32 m16, u32 w16, u32 l16) { inflight.push_back({cur, up, h, m32, w32, l32, m16, w16, l16}); }
    ~Push() { for (auto it = inflight.end(); it != inflight.begin();) if ((--it)->t == cur) { inflight.erase(it); break; } }
};

// ---------------- structures ----------------
static void wp_to16(u32 d, u32 s) { w16(d, to16(r32(s))); w16(d + 2, after16(r32(s + 4))); l2i(d + 4, s + 8, 4); w16(d + 12, r32(s + 24)); }
static void wp_to32(u32 d, u32 s) { w32(d, to32(r16(s))); w32(d + 4, after32(r16(s + 2))); i2l(d + 8, s + 4, 4); w32(d + 24, r16(s + 12)); }

static void mdi_to16(Frame& f, u32 d, u32 s) {
    w32(d, f.str(r32(s))); w32(d + 4, f.str(r32(s + 4))); w16(d + 8, inst16(r32(s + 8)));
    l2i(d + 10, s + 12, 4); w32(d + 18, r32(s + 28)); w32(d + 22, r32(s + 32));
}
static void mdi_to32(u32 d, u32 s) {
    w32(d, idres(r32(s))); w32(d + 4, lin(r32(s + 4))); w32(d + 8, inst32(r16(s + 8)));
    for (int i = 0; i < 4; i++) w32(d + 12 + 4 * i, cw32(r16(s + 10 + 2 * i)));
    w32(d + 28, r32(s + 18)); w32(d + 32, r32(s + 22));
}
static bool mdichild(u32 h) { Win* w = W(h); return w && (w->exstyle & WS_EX_MDICHILD); }

static void cs_fields16(u32 d, u32 s) {
    w16(d + 4, inst16(r32(s + 4))); w16(d + 6, idmenu16(r32(s + 8))); w16(d + 8, to16(r32(s + 12)));
    l2i(d + 10, s + 16, 4); w32(d + 18, r32(s + 32)); w32(d + 30, r32(s + 44));
}
// Identify the dialog window of the innermost creation and attach its menu.
void dlg_created(u32 h, u32 cs) {
    if (dlgctx.empty()) return;
    DlgCtx* x = dlgctx.back(); Win* w = W(h);
    if (x->h || !w || !w->dlg) return;
    x->h = h;
    if (x->menu && !w->child()) {
        w->menu = w->id = x->menu; w32(cs + 8, x->menu);
        int mh = menubar_height(x->menu, w->wr.w());
        w->wr.b += mh; w32(cs + 16, r32(cs + 16) + mh);
        recalc(h);
    }
}
u32 cs_to16(Frame& f, u32 h, u32 s) {
    Tmp16 t = f.alloc(36); u32 d = t.lin;
    cs_fields16(d, s);
    u32 param = r32(s), title = r32(s + 36), cls = r32(s + 40), t16 = 0, c16 = 0;
    bool have_t = false, have_c = false;
    for (auto it = creating.rbegin(); it != creating.rend(); ++it) {
        Creating* c = *it;
        if (c->mdi) {
            if (c->param == param && mdichild(h)) { param = c->param16; t16 = c->title16; c16 = c->cls16; have_t = have_c = true; break; }
            continue;
        }
        if ((!c->h || c->h == h) && c->cls == cls && c->title == title) {
            c->h = h; t16 = c->title16; c16 = c->cls16; have_t = have_c = true; break;
        }
    }
    if (!have_c && mdichild(h) && okp(param)) { Tmp16 m = f.alloc(28); mdi_to16(f, m.lin, param); param = m.seg; }
    if (!have_c && !dlgctx.empty()) {
        dlg_created(h, s); cs_fields16(d, s);
        Win* w = W(h);
        for (auto it = dlgctx.rbegin(); it != dlgctx.rend(); ++it) {
            DlgCtx* x = *it;
            if (x->h == h) { param = 0; break; }  // Win16 passes the init parameter only with WM_INITDIALOG
            if (x->h && w && w->parent == x->h) { auto k = x->data.find(param); param = k != x->data.end() ? k->second : 0; break; }
        }
    }
    w32(d, param);
    w32(d + 22, have_t ? t16 : f.str(title));
    w32(d + 26, have_c ? c16 : f.str(cls));
    return t.seg;
}
void cs_back(u32 s, u32 seg) {
    u32 d = lin(seg); if (!d) return;
    i2l(s + 16, d + 10, 4); w32(s + 32, r32(d + 18)); w32(s + 44, r32(d + 30));
}
void cs_to32(Frame& f, u32 h, u32 s, u32 d) {
    u32 param = r32(s), style = r32(s + 18);
    if (mdichild(h) && lin(param)) { u32 m = f.buf(36); mdi_to32(m, lin(param)); param = m; }
    w32(d, param); w32(d + 4, inst32(r16(s + 4))); w32(d + 8, idmenu32(r16(s + 6), style)); w32(d + 12, to32(r16(s + 8)));
    i2l(d + 16, s + 10, 4); w32(d + 32, style); w32(d + 36, idres(r32(s + 22))); w32(d + 40, idres(r32(s + 26))); w32(d + 44, r32(s + 30));
}

// Generic field lists: u unsigned word, i signed word, h handle, l long.
static void f_to16(const char* f, u32 d, u32 s) {
    for (; *f; f++, s += 4) {
        u32 v = r32(s);
        if (*f == 'l') { w32(d, v); d += 4; continue; }
        w16(d, *f == 'h' ? to16(v) : v); d += 2;
    }
}
static void f_to32(const char* f, u32 d, u32 s) {
    for (; *f; f++, d += 4) {
        if (*f == 'l') { w32(d, r32(s)); s += 4; continue; }
        u32 v = r16(s); s += 2;
        w32(d, *f == 'h' ? to32(v) : *f == 'i' ? sx(v) : v);
    }
}
static const char* fields(u32 m) {
    switch (m) {
    case WM_DRAWITEM: return "uuiuuhhiiiil";
    case WM_MEASUREITEM: return "uuiiil";
    case WM_DELETEITEM: return "uuihl";
    case WM_COMPAREITEM: return "uuhilil";
    }
    return nullptr;
}

// ---------------- classification ----------------
enum Cls { RAW, WH, LH, WRET, PACK, PACK2, DROP };
static Cls classify(u32 m) {
    switch (m) {
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ERASEBKGND: case WM_ICONERASEBKGND: case WM_SETCURSOR:
    case WM_MOUSEACTIVATE: case WM_SETFONT: case WM_INITDIALOG: case WM_INITMENU: case WM_INITMENUPOPUP:
    case WM_PAINTCLIPBOARD: case WM_SIZECLIPBOARD: case WM_VSCROLLCLIPBOARD: case WM_HSCROLLCLIPBOARD:
    case WM_PALETTEISCHANGING: case WM_PALETTECHANGED: case WM_MDIDESTROY: case WM_MDIRESTORE:
    case WM_MDIMAXIMIZE: case WM_MDINEXT: case WM_CONTEXTMENU: case WM_COPYDATA: case WM_PAINT:
    case WM_PRINT: case WM_PRINTCLIENT: case WM_NOTIFYFORMAT: case WM_DRAWCLIPBOARD:
        return WH;
    case WM_ENTERIDLE: case WM_NCACTIVATE: case WM_SETICON: return LH;
    case WM_GETFONT: case WM_QUERYDRAGICON: case WM_GETICON: case WM_MDIREFRESHMENU: return WRET;
    case WM_ACTIVATE: case WM_CHARTOITEM: case WM_COMMAND: case WM_VKEYTOITEM: return PACK;
    case WM_HSCROLL: case WM_VSCROLL: case WM_MENUCHAR: return PACK2;
    case WM_SIZING: case WM_MOVING: case WM_CAPTURECHANGED: case WM_STYLECHANGING: case WM_STYLECHANGED:
    case WM_NOTIFY: case WM_HELP: case WM_GETOBJECT:
        return DROP;
    }
    if (m >= 0x3e0 && m <= 0x3e8) return WH;  // DDE
    return RAW;
}
static bool is_str(u32 m) { return m == WM_SETTEXT || m == WM_WININICHANGE || m == WM_DEVMODECHANGE; }
static bool is_ctl(u32 m) { return (m >= 0xb0 && m <= 0xff) || (m >= 0x140 && m < 0x1c0); }
static bool hasstrs(u32 h) {
    Win* w = W(h); if (!w) return true;
    if (!(w->style & 0x30)) return true;
    return w->style & (w->kind == K_COMBO ? CBS_HASSTRINGS : LBS_HASSTRINGS);
}
static u32 ctl16(u32 m) {
    if (m >= EM_GETSEL && m <= EM_GETPASSWORDCHAR) return m - EM_GETSEL + WM_USER;
    if (m >= SBM_SETPOS && m <= SBM_ENABLE_ARROWS) return m - SBM_SETPOS + WM_USER;
    if (m == SBM_SETRANGEREDRAW) return WM_USER + 2;
    if (m >= BM_GETCHECK && m <= BM_SETSTYLE) return m - BM_GETCHECK + WM_USER;
    if (m >= CB_GETEDITSEL && m <= CB_FINDSTRINGEXACT) return m - CB_GETEDITSEL + WM_USER;
    if (m == STM_SETICON || m == STM_GETICON) return m - STM_SETICON + WM_USER;
    if (m >= LB_ADDSTRING && m <= LB_CARETOFF) return m - LB_ADDSTRING + WM_USER + 1;
    return 0;
}
static u32 ctl32(Kind k, u32 m) {
    int i = m - WM_USER;
    switch (k) {
    case K_BUTTON: return i <= 4 ? BM_GETCHECK + i : 0;
    case K_STATIC: return i <= 1 ? STM_SETICON + i : 0;
    case K_EDIT: return i <= 34 ? EM_GETSEL + i : 0;
    case K_LIST: case K_COMBOLBOX: return i >= 1 && i <= 37 ? LB_ADDSTRING + i - 1 : 0;
    case K_COMBO: return i <= 24 ? CB_GETEDITSEL + i : 0;
    case K_SCROLL: return i <= 4 ? SBM_SETPOS + i : 0;
    default: return 0;
    }
}

// ---------------- edit control state ----------------
struct EditX { u16 hloc = 0, ds = 0; u32 wb = 0; std::string text; };
static std::map<u32, EditX> edits;
void forget_window(u32 h) {
    auto it = edits.find(h); if (it == edits.end()) return;
    if (it->second.hloc) kern16(7, "w", {it->second.hloc}, it->second.ds);
    edits.erase(it);
}
static u32 lock_local(EditX& e) {
    u32 r = kern16(8, "w", {e.hloc}, e.ds);
    if (!(r & 0xffff)) return 0;
    return lin16(mkseg(e.ds, r & 0xffff));
}
static void edit_pull(u32 h, const Sink& sink) {
    auto it = edits.find(h); if (it == edits.end() || !it->second.hloc) return;
    EditX& e = it->second;
    u32 p = lock_local(e); if (!p) return;
    std::string s(gstr(p), strnlen(gstr(p), kern16(10, "w", {e.hloc}, e.ds) & 0xffff));
    kern16(9, "w", {e.hloc}, e.ds);
    if (s != e.text) { e.text = s; GStr g(s); sink(h, WM_SETTEXT, 0, g); }
}
static void edit_push(u32 h, const Sink& sink) {
    auto it = edits.find(h); if (it == edits.end() || !it->second.hloc) return;
    EditX& e = it->second;
    u32 n = std::min<u32>(sink(h, WM_GETTEXTLENGTH, 0, 0), 0xff00);
    GBuf b(n + 2); sink(h, WM_GETTEXT, n + 1, b);
    std::string s = gstr(b);
    if (s == e.text) return;
    if ((kern16(10, "w", {e.hloc}, e.ds) & 0xffff) < s.size() + 1) {
        u16 nh = kern16(6, "www", {e.hloc, u32(s.size() + 1), 0x42}, e.ds);
        if (!nh) return;
        e.hloc = nh;
    }
    if (u32 p = lock_local(e)) { gstrcpy(p, s, s.size() + 1); kern16(9, "w", {e.hloc}, e.ds); e.text = s; }
}

// ---------------- 16 -> 32 ----------------
static u32 ret_to16(u32 m, u32 r) {
    switch (classify(m)) {
    case WRET: return to16(r);
    default: break;
    }
    if ((m >= WM_CTLCOLORMSGBOX && m <= WM_CTLCOLORSTATIC) || m == WM_SETICON || m == WM_MDICREATE || m == WM_MDISETMENU ||
        m == STM_SETICON || m == STM_GETICON) return to16(r);
    return r;
}
static u32 ret_to32(u32 m, u32 r) {
    if (classify(m) == WRET || (m >= WM_CTLCOLORMSGBOX && m <= WM_CTLCOLORSTATIC) || m == WM_SETICON || m == WM_GETICON ||
        m == WM_MDICREATE || m == WM_MDISETMENU || m == STM_SETICON || m == STM_GETICON) return to32(r);
    return r;
}

static u32 ctl_to32(u32 h, u32 m, u32 wp, u32 lp, const Sink& sink) {
    auto P = [&] { return lin(lp); };
    switch (m) {
    case EM_GETSEL: case CB_GETEDITSEL: return sink(h, m, 0, 0);
    case EM_SETSEL:
        if ((lp & 0xffff) == 0xffff) return sink(h, m, 0xffffffff, 0);
        return sink(h, m, lp & 0xffff, (lp >> 16) >= 0x7fff ? 0xffffffff : lp >> 16);
    case EM_LINESCROLL: return sink(h, m, sx(lp >> 16), sx(lp));
    case EM_LINEINDEX: case EM_LINELENGTH: case EM_LINEFROMCHAR: return sink(h, m, sxm1(wp), lp);
    case EM_REPLACESEL: case EM_GETLINE: case LB_GETTEXT: case CB_GETLBTEXT: return sink(h, m, sx(wp), P());
    case EM_GETRECT: case EM_SETRECT: case EM_SETRECTNP: case LB_GETITEMRECT: case CB_GETDROPPEDCONTROLRECT: {
        X32 x(P()); return sink(h, m, sx(wp), x);
    }
    case EM_SETTABSTOPS: case LB_SETTABSTOPS: case LB_GETSELITEMS: {
        int n = std::max<int>(0, (s16)wp); X32 x(P(), n); return sink(h, m, n, x);
    }
    case EM_GETFIRSTVISIBLELINE: { Win* w = W(h); return w && (w->style & ES_MULTILINE) ? sink(h, m, 0, 0) : 0; }
    case EM_SETWORDBREAKPROC: { u32 o = edits[h].wb; edits[h].wb = lp; return o; }
    case EM_GETWORDBREAKPROC: return edits.count(h) ? edits[h].wb : 0;
    case EM_GETHANDLE: {
        Win* w = W(h); if (!w) return 0;
        EditX& e = edits[h];
        if (e.hloc) return e.hloc;
        e.ds = inst16(w->inst); if (!seg_get(e.ds)) e.ds = w16_hinst();
        u32 n = std::min<u32>(sink(h, WM_GETTEXTLENGTH, 0, 0), 0xff00);
        e.hloc = kern16(5, "ww", {0x42, n + 1}, e.ds);
        if (!e.hloc) { kern16(4, "www", {e.ds, 0, std::min<u32>(gmem_size(e.ds), 0xffff)}, e.ds); e.hloc = kern16(5, "ww", {0x42, n + 1}, e.ds); }
        if (e.hloc) edit_push(h, sink);
        return e.hloc;
    }
    case EM_SETHANDLE: {
        Win* w = W(h); if (!w || !wp) return 0;
        EditX& e = edits[h];
        e.ds = inst16(w->inst); if (!seg_get(e.ds)) e.ds = w16_hinst();
        e.hloc = wp; e.text = "\x01";
        edit_pull(h, sink);
        return 0;
    }
    case SBM_SETPOS: return sink(h, m, sx(wp), lp);
    case SBM_SETRANGE: return sink(h, wp ? SBM_SETRANGEREDRAW : SBM_SETRANGE, sx(lp), sx(lp >> 16));
    case SBM_GETRANGE: { GBuf b(8); sink(h, m, b, b + 4); return mklong(b[0], b[1]); }
    case STM_SETICON: return to16(sink(h, m, to32(wp), 0));
    case STM_GETICON: return to16(sink(h, m, 0, 0));
    case LB_ADDSTRING: case LB_ADDFILE: case LB_INSERTSTRING: case LB_FINDSTRING: case LB_FINDSTRINGEXACT: case LB_SELECTSTRING:
    case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRING: case CB_FINDSTRINGEXACT: case CB_SELECTSTRING:
        return sink(h, m, sx(wp), hasstrs(h) ? P() : lp);
    case LB_DIR: case CB_DIR: return sink(h, m, wp & DDL_DRIVES ? wp | DDL_EXCLUSIVE : wp, P());
    case LB_SETSEL: return sink(h, m, wp, sxm1(lp));
    case LB_SETITEMHEIGHT: case CB_SETITEMHEIGHT: return sink(h, m, sx(wp), lp & 0xffff);
    case LB_SELITEMRANGE: case LB_SELITEMRANGEEX: case CB_SETEDITSEL: case CB_LIMITTEXT: case EM_LIMITTEXT:
        return sink(h, m, wp, lp);
    }
    if (m >= LB_ADDSTRING || (m >= CB_GETEDITSEL && m <= CB_FINDSTRINGEXACT)) return sink(h, m, sx(wp), lp);
    return sink(h, m, wp, lp);
}

static int find_sub(u32& menu, u32 target, int depth = 0) {
    if (depth > 8) return -1;
    int n = ua("GetMenuItemCount", {menu});
    for (int i = 0; i < n; i++) {
        u32 s = ua("GetSubMenu", {menu, (u32)i}); if (!s) continue;
        if (s == target) return i;
        int k = find_sub(s, target, depth + 1);
        if (k >= 0) { menu = s; return k; }
    }
    return -1;
}

// Value-only repacking shared by sent and posted messages. Returns false for pointer messages.
static bool pack32(u32, u32& m, u32& wp, u32& lp) {
    switch (m) {
    case WM_CTLCOLOR: if ((lp >> 16) > 6) return false; m = WM_CTLCOLORMSGBOX + (lp >> 16); wp = to32(wp); lp = to32(lp); return true;
    case WM_MENUSELECT: {
        u32 fl = lp & 0xffff, menu = to32(lp >> 16);
        if ((fl & MF_POPUP) && fl != 0xffff) { int k = find_sub(menu, to32(wp)); wp = std::max(k, 0); }
        wp = mklong(wp, fl); lp = menu; return true;
    }
    case WM_PARENTNOTIFY: if (wp == WM_CREATE || wp == WM_DESTROY) { wp = mklong(wp, lp >> 16); lp = to32(lp); } return true;
    case WM_NEXTDLGCTL: if (lp & 0xffff) wp = to32(wp); return true;
    case WM_CHANGECBCHAIN: wp = to32(wp); lp = to32(lp); return true;
    case WM_ACTIVATEAPP: if (lp) lp = task32(lp); return true;
    case WM_TIMER: case WM_SYSTIMER: if (lp) lp = lin(lp) ? proc32(lp) : 0; return true;
    case WM_MDIACTIVATE: if (lp) { wp = to32(lp >> 16); lp = to32(lp); } else wp = to32(wp); return true;
    case WM_MDISETMENU: m = wp ? WM_MDIREFRESHMENU : WM_MDISETMENU; wp = to32(lp); lp = to32(lp >> 16); return true;
    case WM_NCPAINT: if (wp > 1) wp = to32(wp); return true;
    case WM_PAINTICON: m = WM_PAINT; wp = 0; return true;
    }
    if (m >= WM_NCMOUSEMOVE && m <= WM_NCMBUTTONDBLCLK) { wp = sx(wp); return true; }
    switch (classify(m)) {
    case WH: if (m == WM_COPYDATA) return false; wp = to32(wp); return true;
    case LH: lp = to32(lp); return true;
    case PACK: wp = mklong(wp, lp >> 16); lp = to32(lp); return true;
    case PACK2: wp = mklong(wp, lp); lp = to32(lp >> 16); return true;
    default: return true;
    }
}
static bool pack16(u32 h, u32& m, u32& wp, u32& lp) {
    if (m >= WM_CTLCOLORMSGBOX && m <= WM_CTLCOLORSTATIC) { lp = mklong(to16(lp), m - WM_CTLCOLORMSGBOX); wp = to16(wp); m = WM_CTLCOLOR; return true; }
    switch (m) {
    case WM_MENUSELECT: {
        u32 fl = wp >> 16, id = wp & 0xffff;
        if ((fl & MF_POPUP) && (fl != 0xffff || lp)) if (u32 s = ua("GetSubMenu", {lp, id})) id = to16(s);
        wp = id; lp = mklong(fl, to16(lp)); return true;
    }
    case WM_PARENTNOTIFY: if ((wp & 0xffff) == WM_CREATE || (wp & 0xffff) == WM_DESTROY) { lp = mklong(to16(lp), wp >> 16); wp &= 0xffff; } return true;
    case WM_NEXTDLGCTL: if (lp) wp = to16(wp); return true;
    case WM_CHANGECBCHAIN: wp = to16(wp); lp = to16(lp); return true;
    case WM_ACTIVATEAPP: lp = task16(lp); return true;
    case WM_TIMER: case WM_SYSTIMER: if (lp) lp = proc16(lp); return true;
    case WM_MDIACTIVATE:
        if (mdichild(h)) { u32 o = wp; wp = lp == h; lp = mklong(to16(lp), to16(o)); } else { wp = to16(wp); lp = 0; }
        return true;
    case WM_MDISETMENU: lp = mklong(to16(wp), to16(lp)); wp = 0; return true;
    case WM_MDIREFRESHMENU: m = WM_MDISETMENU; wp = 1; lp = 0; return true;
    case WM_NCPAINT: if (wp > 1) wp = to16(wp); return true;
    }
    switch (classify(m)) {
    case WH: if (m == WM_COPYDATA) return false; wp = to16(wp); return true;
    case LH: lp = to16(lp); return true;
    case PACK: lp = mklong(to16(lp), wp >> 16); wp &= 0xffff; return true;
    case PACK2: lp = mklong(wp >> 16, to16(lp)); wp &= 0xffff; return true;
    default: wp &= 0xffff; return true;
    }
}

static u32 x32(u32 h, u32 m, u32 wp, u32 lp, Kind kind, const Sink& sink) {
    u32 m0 = m, w0 = wp, l0 = lp;
    auto go = [&](u32 m2, u32 w2, u32 l2) { Push p(true, h, m2, w2, l2, m0, w0, l0); return sink(h, m2, w2, l2); };
    if (m >= WM_USER && m < WM_USER + 40) {
        if (u32 c = ctl32(kind, m)) return ctl_to32(h, c, wp, lp, [&](u32, u32 m2, u32 w2, u32 l2) { return go(m2, w2, l2); });
        return sink(h, m, wp, lp);
    }
    if (m >= WM_USER) return sink(h, m, wp, lp);
    u32 l = lin(lp);
    if (const char* f = fields(m)) {
        if (!l) return 0;
        GBuf b(64); f_to32(f, b, l);
        u32 r = go(m, wp, b);
        if (m == WM_MEASUREITEM) { w16(l + 6, b[3]); w16(l + 8, b[4]); }
        return r;
    }
    switch (m) {
    case WM_NCCREATE: case WM_CREATE: {
        if (!l) return 0;
        if (Xlat* x = find_x(false, h, m, wp, lp)) {
            u32 s = x->l32; cs_back(s, lp);
            u32 ot = r32(s + 36), nt = idres(r32(l + 22));
            bool swap = nt && ot && okp(nt) && okp(ot) && r8(ot) != 0xff && strcmp(gstr(nt), gstr(ot));
            if (swap) w32(s + 36, nt);
            u32 r = sink(h, m, wp, s);
            if (swap) w32(s + 36, ot);
            return r;
        }
        Frame f; u32 b = f.buf(48); cs_to32(f, h, l, b);
        return go(m, wp, b);
    }
    case WM_MDICREATE: {
        if (!l) return 0;
        GBuf b(36); mdi_to32(b, l);
        Creating c; c.mdi = true; c.param = b; c.param16 = lp; c.cls16 = r32(l); c.title16 = r32(l + 4);
        creating.push_back(&c);
        u32 r = go(m, wp, b);
        std::erase(creating, &c);
        return to16(r);
    }
    case WM_MDIGETACTIVE: { GBuf b(4); u32 r = sink(h, m, 0, b); return mklong(to16(r), b[0] ? 1 : 0); }
    case WM_GETMINMAXINFO: { if (!l) return 0; X32 x(l, 10); return go(m, wp, x); }
    case WM_WINDOWPOSCHANGING: case WM_WINDOWPOSCHANGED: {
        if (!l) return 0;
        GBuf b(28); wp_to32(b, l); u32 r = go(m, wp, b); wp_to16(l, b); return r;
    }
    case WM_NCCALCSIZE: {
        if (!l) return 0;
        GBuf b(52), p(28);
        i2l(b, l, 4);
        u32 pl = wp ? lin(r32(l + 24)) : 0;
        if (wp) { i2l(b + 16, l + 8, 8); if (pl) wp_to32(p, pl); b.set(12, p); }
        u32 r = go(m, wp, b);
        l2i(l, b, wp ? 12 : 4);
        if (pl) wp_to16(pl, p);
        return r;
    }
    case WM_COPYDATA: { if (!l) return 0; GBuf b({r32(l), r32(l + 4), lin(r32(l + 8))}); return go(m, to32(wp), b); }
    case WM_GETDLGCODE: {
        if (!l) return sink(h, m, wp, 0);
        GBuf b(28); msg_to32(b, l); return go(m, wp, b);
    }
    case WM_NEXTMENU: { GBuf b({to32(lp), 0, 0}); go(m, wp, b); return mklong(to16(b[1]), to16(b[2])); }
    case WM_GETTEXT: case WM_ASKCBFORMATNAME:
        if (!l) return 0;
        return go(m, wp, l);
    case WM_SETTEXT: case WM_WININICHANGE: case WM_DEVMODECHANGE: return go(m, wp, l);
    case WM_CTLCOLOR: if ((lp >> 16) > 6) return 0; break;
    }
    if (m >= 0x3e0 && m <= 0x3e8) return sink(h, m, to32(wp), lp);
    pack32(h, m, wp, lp);
    return ret_to16(m, sink(h, m, wp, lp));
}

u32 to_32(u32 h, u32 m, u32 wp, u32 lp, Kind kind, const Sink& sink) {
    wp &= 0xffff;
    if (kind == K_EDIT && !edits.empty() && edits.count(h)) {
        if (m == WM_NCDESTROY) { forget_window(h); return x32(h, m, wp, lp, kind, sink); }
        edit_pull(h, sink);
        u32 r = x32(h, m, wp, lp, kind, sink);
        if (W(h)) edit_push(h, sink);
        return r;
    }
    return x32(h, m, wp, lp, kind, sink);
}

// Posted messages that carry pointers or control codes travel unchanged.
struct Posted { u32 h, m, wp, lp; };
static std::map<u32, Posted> posted;
static u32 pnext;
constexpr u32 RAWMSG = 0x10000;

// ---------------- 32 -> 16 ----------------
u32 to_16(u32 h, u32 m, u32 wp, u32 lp, const Sink& sink) {
    if (m & RAWMSG) {  // posted by 16-bit code and dispatched by a 32-bit loop
        auto it = posted.find(wp); if (it == posted.end()) return 0;
        Posted q = it->second; posted.erase(it);
        return sink(h, q.m, q.wp, q.lp);
    }
    u32 m0 = m, w0 = wp, l0 = lp;
    auto go = [&](u32 m2, u32 w2, u32 l2) { w2 &= 0xffff; Push p(false, h, m0, w0, l0, m2, w2, l2); return sink(h, m2, w2, l2); };
    if (!inflight.empty() && (lp || is_ctl(m))) if (Xlat* x = find_x(true, h, m, wp, lp)) return ret_to32(m, sink(h, x->m16, x->w16, x->l16));
    if (m >= WM_USER) return sink(h, m, wp & 0xffff, lp);
    Frame f;
    if (is_ctl(m)) {
        u32 c = ctl16(m);
        if (!c) return 0;
        switch (m) {
        case EM_GETSEL: case CB_GETEDITSEL: {
            u32 r = go(c, 0, 0);
            if (okp(wp)) w32(wp, r & 0xffff);
            if (okp(lp)) w32(lp, r >> 16);
            return r;
        }
        case EM_SETSEL: return go(c, 0, mklong(wp, lp));
        case EM_LINESCROLL: return go(c, 0, mklong(lp, wp));
        case SBM_SETRANGE: case SBM_SETRANGEREDRAW: return go(c, m == SBM_SETRANGEREDRAW, mklong(wp, lp));
        case SBM_GETRANGE: { u32 r = go(c, 0, 0); if (okp(wp)) w32(wp, sx(r)); if (okp(lp)) w32(lp, sx(r >> 16)); return 0; }
        case STM_SETICON: return to32(go(c, to16(wp), 0));
        case STM_GETICON: return to32(go(c, 0, 0));
        case EM_GETRECT: case EM_SETRECT: case EM_SETRECTNP: case LB_GETITEMRECT: case CB_GETDROPPEDCONTROLRECT: {
            if (!okp(lp)) return go(c, wp, 0);
            Tmp16 t = f.alloc(8); l2i(t.lin, lp, 4);
            u32 r = go(c, wp, t.seg); i2l(lp, t.lin, 4); return r;
        }
        case EM_SETTABSTOPS: case LB_SETTABSTOPS: case LB_GETSELITEMS: {
            if (!okp(lp) || (s32)wp <= 0) return go(c, wp, 0);
            u32 n = std::min<u32>(wp, 0x3f00); Tmp16 t = f.alloc(2 * n); l2i(t.lin, lp, n);
            u32 r = go(c, n, t.seg);
            if (m == LB_GETSELITEMS && (s32)r > 0) i2l(lp, t.lin, std::min(r, n));
            return r;
        }
        case EM_REPLACESEL: case LB_DIR: case CB_DIR: return go(c, wp, f.str(lp));
        case LB_ADDSTRING: case LB_ADDFILE: case LB_INSERTSTRING: case LB_FINDSTRING: case LB_FINDSTRINGEXACT: case LB_SELECTSTRING:
        case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRING: case CB_FINDSTRINGEXACT: case CB_SELECTSTRING:
            return go(c, wp, hasstrs(h) ? f.str(lp) : lp);
        case EM_GETLINE: case LB_GETTEXT: case CB_GETLBTEXT: {
            if (!okp(lp)) return go(c, wp, 0);
            u32 n = m == EM_GETLINE ? std::max<u32>(r16(lp), 2) : 1024;
            if (m != EM_GETLINE) { s32 k = sink(h, c + 1, wp & 0xffff, 0); if (k > 0) n = std::min<u32>(k, 0x7f00) + 8; }
            Tmp16 t = f.alloc(n + 8); if (m == EM_GETLINE) w16(t.lin, r16(lp));
            s32 r = go(c, wp, t.seg);
            if (r >= 0) memcpy(gptr(lp), gptr(t.lin), std::min<u32>(r, n) + (m == EM_GETLINE ? 0 : 1));
            return r;
        }
        case EM_GETHANDLE: case EM_SETHANDLE: return 0;
        }
        return go(c, wp, lp);
    }
    if (const char* fl = fields(m)) {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(32); f_to16(fl, t.lin, lp);
        u32 r = go(m, wp, t.seg);
        if (m == WM_MEASUREITEM) { w32(lp + 12, r16(t.lin + 6)); w32(lp + 16, r16(t.lin + 8)); }
        return r;
    }
    switch (m) {
    case WM_NCCREATE: case WM_CREATE: {
        if (!okp(lp)) return 0;
        u32 s = cs_to16(f, h, lp);
        u32 r = go(m, wp, s);
        cs_back(lp, s);
        return r;
    }
    case WM_MDICREATE: {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(28); mdi_to16(f, t.lin, lp);
        return to32(go(m, wp, t.seg));
    }
    case WM_MDIGETACTIVE: { u32 r = go(m, 0, 0); if (okp(lp)) w32(lp, r >> 16); return to32(r); }
    case WM_GETMINMAXINFO: {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(20); l2i(t.lin, lp, 10);
        u32 r = go(m, wp, t.seg); i2l(lp, t.lin, 10); return r;
    }
    case WM_WINDOWPOSCHANGING: case WM_WINDOWPOSCHANGED: {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(16); wp_to16(t.lin, lp);
        u32 r = go(m, wp, t.seg); wp_to32(lp, t.lin); return r;
    }
    case WM_NCCALCSIZE: {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(48); l2i(t.lin, lp, wp ? 12 : 4);
        u32 p = wp ? r32(lp + 48) : 0;
        if (wp) { if (okp(p)) wp_to16(t.lin + 32, p); w32(t.lin + 24, t.seg + 32); }
        u32 r = go(m, wp, t.seg);
        i2l(lp, t.lin, wp ? 12 : 4);
        if (okp(p)) wp_to32(p, t.lin + 32);
        return r;
    }
    case WM_COPYDATA: {
        if (!okp(lp)) return 0;
        Tmp16 t = f.alloc(12); w32(t.lin, r32(lp)); w32(t.lin + 4, r32(lp + 4)); w32(t.lin + 8, f.copy(r32(lp + 8), r32(lp + 4)));
        return go(m, to16(wp), t.seg);
    }
    case WM_GETDLGCODE: {
        if (!okp(lp)) return sink(h, m, wp & 0xffff, 0);
        Tmp16 t = f.alloc(20); msg_to16(t.lin, lp);
        return go(m, wp, t.seg);
    }
    case WM_NEXTMENU: {
        if (!okp(lp)) return 0;
        u32 r = go(m, wp, to16(r32(lp)));
        w32(lp + 4, to32(r)); w32(lp + 8, to32(r >> 16)); return 0;
    }
    case WM_GETTEXT: case WM_ASKCBFORMATNAME: {
        if (!okp(lp) || !wp) return 0;
        u32 n = std::min<u32>(wp, 0x7ff0);
        Tmp16 t = f.alloc(n + 2);
        u32 r = go(m, n, t.seg);
        u32 k = std::min<u32>(r & 0xffff, n - 1);
        memcpy(gptr(lp), gptr(t.lin), k); w8(lp + k, 0);
        return r;
    }
    case WM_SETTEXT: case WM_WININICHANGE: case WM_DEVMODECHANGE: return go(m, wp, f.str(lp));
    }
    if (classify(m) == DROP) return 0;
    pack16(h, m, wp, lp);
    return ret_to32(m0, sink(h, m, wp & 0xffff, lp));
}

// ---------------- entry points ----------------
static u32 send32(u32 h, u32 m, u32 wp, u32 lp) { return ua("SendMessageA", {h, m, wp, lp}); }

u32 send16(u32 h, u32 m, u32 wp, u32 lp) {
    wp &= 0xffff;
    if (h == 0xffff) {
        for (u32 t : std::vector<u32>(tops)) if (Win* w = W(t); w && !w->internal) send16(t, m, wp, lp);
        return 1;
    }
    Win* w = W(h); if (!w) return 0;
    if (w->thr == cur && is16proc(w->proc)) {
        if (cwp_active()) { cwp_hook16(h, m, wp, lp); if (!W(h)) return 0; }
        return callproc16(proc16(w->proc), h, m, wp, lp);
    }
    return to_32(h, m, wp, lp, kind_of_proc(w->proc, h), send32);
}

static bool needs_raw(u32 h, u32 m, u32 lp) {
    if (m >= WM_USER) return m < WM_USER + 40 && ctl32(kind_of(h), m);
    if (!lp) return false;
    return is_str(m) || m == WM_GETTEXT || m == WM_CREATE || m == WM_NCCREATE || m == WM_GETMINMAXINFO || m == WM_NCCALCSIZE ||
           m == WM_WINDOWPOSCHANGING || m == WM_WINDOWPOSCHANGED || m == WM_MDICREATE || m == WM_GETDLGCODE || fields(m) ||
           classify(m) == DROP || m == WM_COPYDATA;
}
static void queue_form(u32 h, u32& m, u32& wp, u32& lp) {
    if (needs_raw(h, m, lp)) {
        u32 id = ++pnext; posted[id] = {h, m, wp, lp};
        if (posted.size() > 4096) posted.erase(posted.begin());
        m |= RAWMSG; wp = id; lp = 0; return;
    }
    if (m < WM_USER) pack32(h, m, wp, lp);
}
u32 post16(u32 h, u32 m, u32 wp, u32 lp) {
    if (h && h != 0xffff && !W(h)) return 0;
    if (Win* w = W(h); w && !is16proc(w->proc) && m >= WM_USER && needs_raw(h, m, lp)) {
        // Native controls get the translated form, which any message loop can dispatch.
        u32 c = ctl32(kind_of_proc(w->proc, h), m);
        if (c) { post(h, c, sx(wp), lp); return 1; }
    }
    queue_form(h, m, wp, lp);
    return ret16(ua("PostMessageA", {h, m, wp, lp}));
}

void msg_to16(u32 d, u32 s) {
    u32 h = r32(s), m = r32(s + 4), wp = r32(s + 8), lp = r32(s + 12);
    if (m & RAWMSG) {
        auto it = posted.find(wp);
        if (it != posted.end()) { m = it->second.m; wp = it->second.wp; lp = it->second.lp; } else { m &= 0xffff; wp = 0; }
    } else if (m < WM_USER) {
        if (is_ctl(m)) { if (u32 c = ctl16(m)) m = c; }
        else pack16(h, m, wp, lp);
    }
    w16(d, to16(h)); w16(d + 2, m); w16(d + 4, wp); w32(d + 6, lp); w32(d + 10, r32(s + 16)); l2i(d + 14, s + 20, 2);
}
void msg_to32(u32 d, u32 s) {
    u32 h = to32(r16(s)), m = r16(s + 2), wp = r16(s + 4), lp = r32(s + 6);
    if (m < WM_USER) pack32(h, m, wp, lp);
    else if (m < WM_USER + 40) if (u32 c = ctl32(kind_of(h), m)) m = c;
    w32(d, h); w32(d + 4, m); w32(d + 8, wp); w32(d + 12, lp); w32(d + 16, r32(s + 10)); i2l(d + 20, s + 14, 2);
}

u32 dispatch16(u32 p) {
    u32 h = to32(r16(p)), m = r16(p + 2), wp = r16(p + 4), lp = r32(p + 6);
    if ((m == WM_TIMER || m == WM_SYSTIMER) && lp) return callproc16(lp, h, m, wp, now_ms());
    Win* w = W(h); if (!w) return 0;
    if (m == WM_PAINT) { GBuf b({h, m, to32(wp), lp, r32(p + 10)}); return ua("DispatchMessageA", {b}); }
    if (is16proc(w->proc)) return callproc16(proc16(w->proc), h, m, wp, lp);
    return to_32(h, m, wp, lp, kind_of_proc(w->proc, h), send32);
}

}  // namespace u16w

using namespace u16w;

static u32 filt(u32 h) { return h == 0xffff ? 0xffffffff : to32(h); }
static void consumed(u32 b) { if (r32(b + 4) & RAWMSG) posted.erase(r32(b + 8)); }

// dragdrop=1: for games whose modal tracking loops pick up on one click and drop on the next,
// releasing the button after a real drag drops too. A plain tap keeps the original behavior.
static struct { bool held = false; int drop = 0; int x = 0, y = 0; u32 msg[7]; } drag;
static void drag_seen(u32 b, bool tracking) {
    static const bool on = g_game.num_opt("dragdrop", 0) != 0;
    if (!on) return;
    u32 m = r32(b + 4); int x = (s32)r32(b + 20), y = (s32)r32(b + 24);
    if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) { drag.held = !tracking; drag.x = x; drag.y = y; }
    else if (m == WM_LBUTTONUP) {
        if (tracking && drag.held && abs(x - drag.x) + abs(y - drag.y) > 16 && ua("GetCapture")) {
            // These loops judge the drop by an earlier position, so report two moves there first.
            memcpy(drag.msg, gptr(b), 28); drag.msg[1] = WM_LBUTTONDOWN; drag.msg[2] = MK_LBUTTON; drag.drop = 2;
            w32(b + 4, WM_MOUSEMOVE); w32(b + 8, MK_LBUTTON);
        }
        drag.held = false;
    }
}

U16(108, GetMessage, "pwww") {
    GBuf b(28);
    u32 r = ua("GetMessageA", {b, filt(a[1]), a[2], a[3]});
    drag.drop = 0;
    drag_seen(b, false);
    if (a[0]) msg_to16(a[0], b);
    consumed(b);
    return ret16(r);
}
U16(109, PeekMessage, "pwwww") {
    GBuf b(28);
    bool track = a[2] == WM_MOUSEFIRST && a[3] >= WM_LBUTTONUP;
    if (drag.drop && track) { memcpy(gptr(b), drag.msg, 28); if (drag.drop > 1) { w32(b + 4, WM_MOUSEMOVE); w32(b + 12, drag.msg[3] ^ 1); } if (a[4] & 1) drag.drop--; }
    else {
        if (!ua("PeekMessageA", {b, filt(a[1]), a[2], a[3], a[4]})) return 0;
        if (a[4] & 1) drag_seen(b, track);
    }
    if (a[0]) msg_to16(a[0], b);
    if (a[4] & 1) consumed(b);
    return 1;
}
U16(112, WaitMessage, "") { return drag.drop ? 1 : ret16(ua("WaitMessage")); }
U16(110, PostMessage, "wwwl") { return post16(hwnd32(a[0]), a[1], a[2], a[3]); }
U16(111, SendMessage, "wwwl") { return send16(hwnd32(a[0]), a[1], a[2], a[3]); }
U16(113, TranslateMessage, "p") {
    if (!a[0]) return 0;
    u32 m = r16(a[0] + 2);
    if (m < WM_KEYDOWN || m > WM_SYSKEYUP) return 0;
    GBuf b({to32(r16(a[0])), m, r16(a[0] + 4), r32(a[0] + 6), r32(a[0] + 10)});
    return ret16(ua("TranslateMessage", {b}));
}
U16(114, DispatchMessage, "p") { return a[0] ? dispatch16(a[0]) : 0; }
U16(116, PostAppMessage, "wwwl") {
    if (!a[0]) return 0;
    u32 m = a[1], wp = a[2], lp = a[3];
    queue_form(0, m, wp, lp);
    u32 tid = cur->id;
    if (Win* w = W(g_main); w && w->thr && !w->thr->done) tid = w->thr->id;
    return ret16(ua("PostThreadMessageA", {tid, m, wp, lp}));
}
U16(90, IsDialogMessage, "wp") {
    u32 d = H(0), p = a[1];
    if (!p || !W(d)) return 0;
    u32 m = r16(p + 2), h = to32(r16(p));
    if (m == WM_KEYDOWN || m == WM_CHAR || m == WM_SYSCHAR) {
        GBuf b(28); msg_to32(b, p);
        return ret16(ua("IsDialogMessageA", {d, b}));
    }
    if (h != d && !is_child(d, h)) return 0;
    w16_TranslateMessage(A16{a.c, a.sp, "p", {p}});
    dispatch16(p);
    return 1;
}
U16(178, TranslateAccelerator, "wwp") {
    if (!a[2]) return 0;
    u32 m = r16(a[2] + 2);
    if (m != WM_KEYDOWN && m != WM_SYSKEYDOWN && m != WM_CHAR && m != WM_SYSCHAR) return 0;
    GBuf b(28); msg_to32(b, a[2]);
    return ret16(ua("TranslateAcceleratorA", {H(0), H(1), b}));
}
U16(451, TranslateMDISysAccel, "wp") {
    if (!a[1]) return 0;
    GBuf b(28); msg_to32(b, a[1]);
    return ret16(ua("TranslateMDISysAccel", {H(0), b}));
}
U16(332, UserYield, "") { sched_yield(); return 0; }

// Dialog manager.
#include "uiint.h"

namespace ui {

u32 dlg_item(u32 h, u32 id) {
    Win* w = W(h); if (!w) return 0;
    for (u32 k : w->kids) if (Win* c = W(k); c && c->id == id) return k;
    for (u32 k : w->kids) if (Win* c = W(k); c && (c->id & 0xffff) == (id & 0xffff) && ((c->id | id) & 0xffff0000)) return k;
    return 0;
}
static std::shared_ptr<Dlg> dinfo(u32 h) {
    Win* w = W(h); if (!w) return nullptr;
    if (!w->dlg) w->dlg = std::make_shared<Dlg>();
    return w->dlg;
}

// ---------- navigation ----------
static bool tabbable(u32 h) { Win* w = W(h); return w && w->vis() && w->enabled() && (w->style & WS_TABSTOP); }
static void tab_list(u32 h, std::vector<u32>& out, int d = 0) {
    Win* w = W(h); if (!w || d > 8) return;
    for (u32 k : w->kids) {
        Win* c = W(k); if (!c || !c->vis() || !c->enabled()) continue;
        if (c->exstyle & WS_EX_CONTROLPARENT) tab_list(k, out, d + 1); else out.push_back(k);
    }
}
u32 next_tab(u32 dlg, u32 from, bool prev) {
    std::vector<u32> v; tab_list(dlg, v);
    int n = v.size(); if (!n) return from;
    while (W(from) && W(from)->parent != dlg && std::find(v.begin(), v.end(), from) == v.end()) from = W(from)->parent;
    auto it = std::find(v.begin(), v.end(), from);
    int i = it == v.end() ? (prev ? 0 : -1) : it - v.begin();
    for (int k = 1; k <= n; k++) { u32 c = v[((i + (prev ? -k : k)) % n + n) % n]; if (tabbable(c)) return c; }
    return W(from) ? from : 0;
}
u32 next_group(u32 dlg, u32 from, bool prev) {
    Win* f = W(from); Win* p = f ? W(f->parent) : W(dlg);
    if (!p || p->kids.empty()) return from;
    auto& v = p->kids; int n = v.size();
    auto ok = [&](int i) { Win* c = W(v[i]); return c && c->vis() && c->enabled(); };
    if (!f) { for (int i = 0; i < n; i++) if (ok(i)) return v[i]; return 0; }
    int i = std::find(v.begin(), v.end(), from) - v.begin(); if (i >= n) return from;
    int s = i; while (s > 0 && !(W(v[s])->style & WS_GROUP)) s--;
    int e = i + 1; while (e < n && !(W(v[e])->style & WS_GROUP)) e++;
    int len = e - s;
    for (int k = 1; k <= len; k++) { int j = s + (((i - s) + (prev ? -k : k)) % len + len) % len; if (ok(j)) return v[j]; }
    return from;
}
static u32 dlgcode(u32 h, const Msg* m = nullptr) {
    if (!W(h)) return 0;
    if (!m) return send(h, WM_GETDLGCODE);
    GBuf b(28); put_msg(b, *m); return send(h, WM_GETDLGCODE, m->wp, b);
}
static void check_def(u32 dlg, u32 from, u32 to) {
    auto d = dinfo(dlg); if (!d) return;
    u32 tc = to ? dlgcode(to) : 0;
    u32 want = (tc & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON)) ? to : dlg_item(dlg, d->defid);
    for (u32 k : descendants(dlg)) {
        Win* c = W(k); if (!c || c->kind != K_BUTTON) continue;
        u32 t = c->style & BS_TYPEMASK;
        if (t == BS_DEFPUSHBUTTON && k != want) send(k, BM_SETSTYLE, BS_PUSHBUTTON, 1);
        else if (t == BS_PUSHBUTTON && k == want) send(k, BM_SETSTYLE, BS_DEFPUSHBUTTON, 1);
    }
}
static void dlg_focus(u32 dlg, u32 h) {
    if (!W(h)) return;
    u32 old = g_focus;
    set_focus(h);
    if (dlgcode(h) & DLGC_HASSETSEL) send(h, EM_SETSEL, 0, -1);
    check_def(dlg, old, h);
}
static u32 find_def(u32 dlg) {
    for (u32 k : descendants(dlg)) if (Win* c = W(k); c && c->kind == K_BUTTON && (c->style & BS_TYPEMASK) == BS_DEFPUSHBUTTON) return k;
    return 0;
}
static bool do_mnemonic(u32 dlg, int ch) {
    ch = tolower(ch & 255);
    std::vector<u32> v; tab_list(dlg, v);
    for (size_t i = 0; i < v.size(); i++) {
        Win* c = W(v[i]); if (!c || (c->kind != K_BUTTON && c->kind != K_STATIC)) continue;
        if (c->kind == K_STATIC && (c->style & SS_NOPREFIX)) continue;
        if ((u8)mnemonic(c->title) != ch) continue;
        u32 code = dlgcode(v[i]);
        if (code & DLGC_STATIC) { if (u32 n = next_tab(dlg, v[i], false)) dlg_focus(dlg, n); }
        else if (code & (DLGC_BUTTON | DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON | DLGC_RADIOBUTTON)) {
            if (!(code & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON))) dlg_focus(dlg, v[i]);
            send(v[i], WM_LBUTTONDOWN, 1, 0); send(v[i], WM_LBUTTONUP, 0, 0);
        } else dlg_focus(dlg, v[i]);
        return true;
    }
    return false;
}
bool is_dialog_msg(u32 dlg, Msg& m) {
    if (!W(dlg)) return false;
    if (m.hwnd != dlg && !is_child(dlg, m.hwnd)) return false;
    if (m.msg == WM_KEYDOWN) {
        u32 code = dlgcode(m.hwnd, &m);
        if (!(code & DLGC_WANTALLKEYS)) switch (m.wp) {
            case VK_TAB:
                if (!(code & DLGC_WANTTAB)) { dlg_focus(dlg, next_tab(dlg, m.hwnd, keydown(VK_SHIFT))); return true; }
                break;
            case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
                if (!(code & DLGC_WANTARROWS)) {
                    u32 n = next_group(dlg, m.hwnd, m.wp == VK_LEFT || m.wp == VK_UP);
                    if (n && n != m.hwnd) {
                        dlg_focus(dlg, n);
                        if ((dlgcode(n) & DLGC_RADIOBUTTON) && W(n) && (W(n)->style & BS_TYPEMASK) == BS_AUTORADIOBUTTON) send(n, BM_CLICK);
                    }
                    return true;
                }
                break;
            case VK_EXECUTE: case VK_RETURN: {
                u32 id, c;
                if (code & DLGC_DEFPUSHBUTTON) { c = m.hwnd; id = W(c)->id; }
                else {
                    u32 r = send(dlg, DM_GETDEFID);
                    if (uhi16(r) == DC_HASDEFID) { id = ulo16(r); c = dlg_item(dlg, id); }
                    else if ((c = find_def(dlg))) id = W(c)->id;
                    else { id = IDOK; c = dlg_item(dlg, IDOK); }
                }
                if (!W(c) || W(c)->enabled()) send(dlg, WM_COMMAND, mklong(id, BN_CLICKED), c);
                return true;
            }
            case VK_CANCEL: case VK_ESCAPE: {
                u32 c = dlg_item(dlg, IDCANCEL);
                if (!W(c) || W(c)->enabled()) send(dlg, WM_COMMAND, IDCANCEL, c);
                return true;
            }
        }
    } else if (m.msg == WM_CHAR) {
        u32 code = dlgcode(m.hwnd, &m);
        if (!(code & (DLGC_WANTALLKEYS | DLGC_WANTCHARS)) && !(m.wp == VK_TAB && (code & DLGC_WANTTAB))) {
            if (m.wp > ' ') do_mnemonic(dlg, m.wp);
            return true;
        }
    } else if (m.msg == WM_SYSCHAR) {
        if (do_mnemonic(dlg, m.wp)) return true;
    }
    translate(m); dispatch(m);
    return true;
}

// ---------- window procedure ----------
void end_dialog(u32 h, u32 r) {
    Win* w = W(h); if (!w) return;
    auto d = dinfo(h);
    d->result = r; d->ended = true;
    if (W(d->owner) && d->modal) enable(d->owner, true);
    if (w->vis()) {
        if (is_child(h, g_focus)) send(h, WM_ACTIVATE, 0, 0);
        setpos(h, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
    }
    if (W(d->owner) && d->modal) set_active(d->owner);
    post(h, WM_NULL);
}
u32 dlg_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto d = dinfo(h);
    u32 proc = w->xget(DWL_DLGPROC);
    if (proc) {
        w->xset(DWL_MSGRESULT, 0);
        u32 r = callproc(proc, h, m, wp, lp);
        if (w->dead) return 0;
        switch (m) {
        case WM_CTLCOLORMSGBOX: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN: case WM_CTLCOLORDLG:
        case WM_CTLCOLORSCROLLBAR: case WM_CTLCOLORSTATIC: case WM_COMPAREITEM: case WM_VKEYTOITEM: case WM_CHARTOITEM:
        case WM_QUERYDRAGICON: case WM_INITDIALOG:
            if (r) return r; break;
        default: if (r) return w->xget(DWL_MSGRESULT);
        }
    }
    switch (m) {
    case WM_ERASEBKGND: {
        if (!g_ui) return 1;
        if (w->cls->brush && !w->cls->builtin) return defproc(h, m, wp, lp);
        u32 br = send(h, WM_CTLCOLORDLG, wp, h);
        fill_brush(wp, w->client(), br, syscolor(COLOR_3DFACE));
        return 1;
    }
    case WM_SHOWWINDOW: if (!wp && is_child(h, g_focus)) d->saved = g_focus; break;
    case WM_ACTIVATE:
        if (ulo16(wp)) {
            if (is_child(h, g_focus)) return 0;
            u32 f = W(d->saved) && visible(d->saved) && W(d->saved)->enabled() ? d->saved : next_tab(h, 0, false);
            if (f) dlg_focus(h, f); else set_focus(h);
        } else if (is_child(h, g_focus)) d->saved = g_focus;
        return 0;
    case WM_SETFOCUS: {
        u32 f = W(d->saved) && visible(d->saved) && W(d->saved)->enabled() ? d->saved : next_tab(h, 0, false);
        if (f) dlg_focus(h, f);
        return 0;
    }
    case WM_SETFONT: d->font = w->font = wp; return 0;
    case WM_GETFONT: return d->font;
    case WM_CLOSE: post(h, WM_COMMAND, IDCANCEL, dlg_item(h, IDCANCEL)); return 0;
    case WM_NEXTDLGCTL: {
        u32 f = lp ? wp : next_tab(h, g_focus, wp != 0);
        dlg_focus(h, f); return 0;
    }
    case DM_SETDEFID: d->defid = wp; check_def(h, 0, 0); return 1;
    case DM_GETDEFID: return d->defid ? mklong(d->defid, DC_HASDEFID) : 0;
    case DM_REPOSITION: return 0;
    case WM_GETDLGCODE: return 0;
    case WM_NCDESTROY: d->proc = 0; w->xset(DWL_DLGPROC, 0); break;
    }
    return defproc(h, m, wp, lp);
}

// ---------- templates ----------
std::shared_ptr<Dlg> pending_dlg;
struct NameOrId { u32 id = 0; std::string s; bool empty() const { return !id && s.empty(); } };
static NameOrId rd_name(u32& p) {
    NameOrId n;
    if (r16(p) == 0xffff) { n.id = r16(p + 2); p += 4; return n; }
    while (r16(p)) { n.s += to_ansi(r16(p)); p += 2; }
    p += 2; return n;
}
static void base_units(u32 font, const std::string& face, int pt, int& bx, int& by) {
    std::string f = lower(face);
    if (pt == 8 && (f == "ms sans serif" || f == "ms shell dlg" || f == "helv" || f == "ms shell dlg 2" || f == "tahoma")) { bx = 6; by = 13; return; }
    int w = 0, h = 0;
    gdi_text_size(measure_dc(), "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", w, h, font);
    if (w <= 0 || h <= 0) { bx = 6; by = 13; return; }
    bx = (w / 26 + 1) / 2; by = h;
}
u32 create_dialog(u32 inst, u32 t, u32 owner, u32 proc, u32 param, bool modal) {
    ensure_init();
    if (!okp(t)) return 0;
    bool ex = r16(t) == 1 && r16(t + 2) == 0xffff;
    u32 style, exs, help = 0, p; int n; s16 x, y, cx, cy;
    if (ex) { help = r32(t + 4); exs = r32(t + 8); style = r32(t + 12); n = r16(t + 16); p = t + 18; }
    else { style = r32(t); exs = r32(t + 4); n = r16(t + 8); p = t + 10; }
    x = r16(p); y = r16(p + 2); cx = r16(p + 4); cy = r16(p + 6); p += 8;
    NameOrId menu = rd_name(p), cls = rd_name(p), title = rd_name(p);
    auto d = std::make_shared<Dlg>();
    d->modal = modal; d->proc = proc; d->title = title.s;
    if (style & DS_SETFONT) {
        int pt = r16(p); bool bold = false; p += 2;
        if (ex) { bold = r16(p) >= 600; p += 4; }
        std::string face = rd_name(p).s;
        if (pt <= 0 || pt > 100) pt = 8;
        d->font = make_font(muldiv(pt, 96, 72), bold, face);
        base_units(d->font, face, pt, d->bx, d->by);
    }
    u32 hmenu = 0;
    if (!menu.empty()) { if (menu.id) hmenu = load_menu(inst, menu.id); else { GStr s(menu.s); hmenu = load_menu(inst, s); } }
    if (style & DS_CONTROL) style &= ~(WS_CAPTION | WS_SYSMENU);
    style |= DS_3DLOOK;
    if (style & DS_MODALFRAME) exs |= WS_EX_DLGMODALFRAME;
    if (style & DS_CONTROL) exs |= WS_EX_CONTROLPARENT;
    if (style & DS_CONTEXTHELP) exs |= WS_EX_CONTEXTHELP;
    if ((style & WS_CHILD) && !W(owner)) style = (style & ~WS_CHILD) | WS_POPUP;
    Rc adj = nc_adjust(style, exs, hmenu != 0);
    int X = muldiv(x, d->bx, 4), Y = muldiv(y, d->by, 8);
    int CW = muldiv(cx, d->bx, 4) + adj.l + adj.r, CH = muldiv(cy, d->by, 8) + adj.t + adj.b;
    bool top = (style & (WS_CHILD | WS_POPUP)) != WS_CHILD;
    if (top) {
        fit_desktop(CW, CH);
        if (style & (DS_CENTER | DS_CENTERMOUSE)) { X = (g_screen_w - CW) / 2; Y = (g_screen_h - CH) / 2; }
        else if (x == -1) { X = Y = (int)CW_USEDEFAULT; }
        else {
            if (!(style & DS_ABSALIGN) && W(owner)) { int ox, oy; client_org(owner, ox, oy); X += ox; Y += oy; }
            // Launchers often sit at 0,0 and rely on the desktop; keep them on screen and centred when unpositioned.
            if (x == 0 && y == 0 && (modal || !W(owner) || W(owner)->wr.empty())) { X = (g_screen_w - CW) / 2; Y = (g_screen_h - CH) / 2; }
            X = std::max(0, std::min(X, g_screen_w - CW)); Y = std::max(0, std::min(Y, g_screen_h - CH));
        }
    }
    CreateArgs c; c.exstyle = exs; c.style = style & ~WS_VISIBLE; c.title = title.s;
    c.x = X; c.y = Y; c.w = CW; c.h = CH; c.parent = owner; c.menu = hmenu; c.inst = inst; c.param = param;
    if (cls.empty() || cls.id == 32770) c.gcls = 32770; else if (cls.id) c.gcls = cls.id; else c.cls = cls.s;
    if (!c.gcls && !find_class(c.cls)) { logf("ui: dialog class '%s' missing", c.cls.c_str()); c.gcls = 32770; }
    pending_dlg = d;
    u32 h = create_window(c);
    pending_dlg.reset();
    Win* w = W(h); if (!w) return 0;
    w->dlg = d; w->font = d->font; w->helpid = help; w->xset(DWL_DLGPROC, proc);
    if (modal) d->owner = w->owner;
    if (modal && W(d->owner)) { if (W(d->owner)->enabled()) enable(d->owner, false); else d->owner = 0; }
    if (d->font) send(h, WM_SETFONT, d->font, 0);
    static const char* std_cls[] = {"Button", "Edit", "Static", "ListBox", "ScrollBar", "ComboBox"};
    bool defset = false;
    for (int i = 0; i < n; i++) {
        p = (p + 3) & ~3u;
        u32 cs, ce, id, ch = 0;
        if (ex) { ch = r32(p); ce = r32(p + 4); cs = r32(p + 8); p += 12; } else { cs = r32(p); ce = r32(p + 4); p += 8; }
        s16 ix = r16(p), iy = r16(p + 2), iw = r16(p + 4), ih = r16(p + 6); p += 8;
        if (ex) { id = r32(p); p += 4; } else { id = r16(p); p += 2; }
        NameOrId ic = rd_name(p), it = rd_name(p);
        u32 extra = r16(p), data = 0;
        if (extra) { data = p; p += ex ? 2 + extra : extra; } else p += 2;
        CreateArgs k;
        if (ic.id >= 0x80 && ic.id <= 0x85) k.cls = std_cls[ic.id - 0x80]; else if (ic.id) k.gcls = ic.id; else k.cls = ic.s;
        std::string lc = lower(k.cls);
        k.exstyle = ce | WS_EX_NOPARENTNOTIFY;
        if ((cs & WS_BORDER) && (lc == "edit" || lc == "listbox")) { cs &= ~WS_BORDER; k.exstyle |= WS_EX_CLIENTEDGE; }
        k.style = cs; k.title = it.s;
        k.x = muldiv(ix, d->bx, 4); k.y = muldiv(iy, d->by, 8); k.w = muldiv(iw, d->bx, 4); k.h = muldiv(ih, d->by, 8);
        k.parent = h; k.menu = id; k.inst = inst; k.param = data;
        u32 gt = 0;
        if (it.id) { gt = galloc(8); w8(gt, 0xff); w16(gt + 1, it.id); k.gtitle = gt; }
        u32 hw = create_window(k);
        if (gt) gfree(gt);
        if (!hw) { if (!(style & DS_NOFAILCREATE)) logf("ui: dialog control %s failed", k.cls.c_str()); continue; }
        W(hw)->helpid = ch;
        if (d->font) send(hw, WM_SETFONT, d->font, 0);
        if (!defset && (send(hw, WM_GETDLGCODE) & DLGC_DEFPUSHBUTTON)) { d->defid = id; defset = true; }
    }
    if (w->dead) return 0;
    u32 f = next_tab(h, 0, false);
    if (send(h, WM_INITDIALOG, f, param) && W(h)) {
        f = next_tab(h, 0, false);
        if (f) { if (top && !visible(h)) { d->saved = f; if (dlgcode(f) & DLGC_HASSETSEL) send(f, EM_SETSEL, 0, -1); } else dlg_focus(h, f); }
    } else if (W(h) && is_child(h, g_focus)) d->saved = g_focus;
    if (w->dead) return 0;
    if ((style & WS_VISIBLE) && !(modal && d->ended)) show(h, SW_SHOW);
    return w->dead ? 0 : h;
}

// ---------- auto accept for unattended runs ----------
std::string auto_accept() {
    static const char* e = getenv("W98_AUTODIALOG");
    if (e) return e;
    std::string v = g_game.get("autodialog");
    return v == "0" ? "" : v;
}
bool auto_click(u32 top) {
    std::string want = auto_accept();
    if (want.empty() || !W(top)) return false;
    std::vector<std::string> keys;
    if (want != "1") for (auto& s : split_str(want, ',')) keys.push_back(lower(s));
    else keys = {"play", "start", "launch", "run", "ok", "continue", "english", "yes", "next", "accept", "i agree", "done", "enter"};
    std::vector<u32> btns;
    for (u32 k : descendants(top)) {
        Win* c = W(k); if (!c || !visible(k) || !enabled_tree(k)) continue;
        if (c->kind == K_BUTTON) { u32 t = c->style & 15; if (t <= 1 || t == BS_OWNERDRAW) btns.push_back(k); }
    }
    u32 pick = 0;
    for (auto& k : keys) {
        if (k[0] == '#') { u32 c = dlg_item(top, atoi(k.c_str() + 1)); if (c && visible(c)) { pick = c; break; } continue; }
        for (u32 b : btns) {
            std::string t = lower(strip_amp(W(b)->title));
            if (want == "1" && (t.find("quit") != t.npos || t.find("exit") != t.npos || t.find("uninstall") != t.npos)) continue;
            if (t == k || (k.size() > 2 && t.find(k) != t.npos)) { pick = b; break; }
        }
        if (pick) break;
    }
    if (!pick) for (u32 b : btns) if ((W(b)->style & 15) == BS_DEFPUSHBUTTON) { pick = b; break; }
    if (!pick) for (u32 b : btns) if (W(b)->id == IDOK) { pick = b; break; }
    if (!pick) return false;
    logf("ui: auto-accepting '%s' with button %d '%s'", W(top)->title.c_str(), W(pick)->id, W(pick)->title.c_str());
    post(pick, BM_CLICK);
    return true;
}

u32 run_dialog(u32 inst, u32 t, u32 owner, u32 proc, u32 param) {
    u32 h = create_dialog(inst, t, owner, proc, param, true);
    if (!h) return -1;
    auto d = W(h)->dlg;
    bool idle = true, shown = false; u32 t0 = now_ms(); int tries = 0;
    bool autod = !auto_accept().empty();
    while (!d->ended && W(h)) {
        Msg m;
        if (!peek_msg(m, 0, 0, 0, true)) {
            if (!shown) { shown = true; if (!W(h)->vis()) show(h, SW_SHOWNORMAL); if (getenv("W98_UIDUMP")) dump_windows(); continue; }
            if (idle && W(owner) && !(W(h)->style & DS_NOIDLEMSG)) { idle = false; send(owner, WM_ENTERIDLE, MSGF_DIALOGBOX, h); continue; }
            if (autod && tries < 3 && now_ms() - t0 > 700u + 1500 * tries) {
                tries++;
                if (!auto_click(h)) { if (tries < 3) post(h, WM_COMMAND, IDOK, dlg_item(h, IDOK)); else end_dialog(h, IDOK); }
                continue;
            }
            wait_msg(autod ? 200 : 0xffffffff);
            continue;
        }
        if (m.msg == WM_QUIT) { cur->msgs.push_back(m); break; }
        if (!shown && W(h) && !d->ended) { shown = true; if (!W(h)->vis()) show(h, SW_SHOWNORMAL); if (getenv("W98_UIDUMP")) dump_windows(); }
        if (autod && tries < 3 && now_ms() - t0 > 700u + 1500 * tries) { tries++; auto_click(h); }
        if (!is_dialog_msg(h, m)) { translate(m); dispatch(m); }
        if (m.msg != WM_PAINT && m.msg != WM_TIMER) idle = true;
    }
    u32 r = d->result;
    if (W(d->owner)) enable(d->owner, true);
    if (W(h)) destroy_window(h);
    if (W(d->owner) && W(d->owner)->vis()) set_active(d->owner);
    return r;
}

// ---------- API ----------
static u32 tmpl(u32 inst, u32 name) {
    u32 t = res_find(inst, 5, name, nullptr);
    if (!t) { logf("ui: dialog resource %s not found", name < 0x10000 ? std::to_string(name).c_str() : gstr(name)); set_last_error(1814); }
    return t;
}
U(DialogBoxParamA, 5) { u32 t = tmpl(a[0], a[1]); return t ? run_dialog(a[0], t, a[2], a[3], a[4]) : -1; }
U(DialogBoxIndirectParamA, 5) { return run_dialog(a[0], a[1], a[2], a[3], a[4]); }
U(CreateDialogParamA, 5) { u32 t = tmpl(a[0], a[1]); return t ? create_dialog(a[0], t, a[2], a[3], a[4], false) : 0; }
U(CreateDialogIndirectParamA, 5) { return create_dialog(a[0], a[1], a[2], a[3], a[4], false); }
U(EndDialog, 2) { if (!W(a[0])) return 0; end_dialog(a[0], a[1]); return 1; }
U(DefDlgProcA, 4) { return dlg_proc(a[0], a[1], a[2], a[3]); }
U(IsDialogMessageA, 2) { Msg m = get_msg_at(a[1]); return is_dialog_msg(a[0], m); }
ALIAS("user32.dll", IsDialogMessage, 2, IsDialogMessageA)
U(GetDlgItem, 2) { u32 r = dlg_item(a[0], a[1]); if (!r) set_last_error(1421); return r; }
U(GetDlgCtrlID, 1) { Win* w = W(a[0]); return w ? w->id : 0; }
U(SendDlgItemMessageA, 5) { u32 c = dlg_item(a[0], a[1]); return c ? send(c, a[2], a[3], a[4]) : 0; }
U(SetDlgItemTextA, 3) { u32 c = dlg_item(a[0], a[1]); return c ? send(c, WM_SETTEXT, 0, a[2]) : 0; }
U(GetDlgItemTextA, 4) { u32 c = dlg_item(a[0], a[1]); if (!c) { putstr(a[2], "", a.i(3)); return 0; } return send(c, WM_GETTEXT, a[3], a[2]); }
U(SetDlgItemInt, 4) { u32 c = dlg_item(a[0], a[1]); if (!c) return 0; set_text(c, a[3] ? std::to_string(a.i(2)) : std::to_string(a[2])); return 1; }
U(GetDlgItemInt, 4) {
    if (a[2]) w32(a[2], 0);
    u32 c = dlg_item(a[0], a[1]); if (!c) return 0;
    std::string s = get_text(c); const char* p = s.c_str();
    while (*p == ' ') p++;
    bool neg = false; if (*p == '-') { neg = true; p++; }
    if (!isdigit((u8)*p) || (neg && !a[3])) return 0;
    s64 v = 0; while (isdigit((u8)*p)) { v = v * 10 + (*p++ - '0'); if (v > 0xffffffffll) return 0; }
    if (a[3] && v > (neg ? 0x80000000ll : 0x7fffffffll)) return 0;
    if (a[2]) w32(a[2], 1);
    return neg ? (u32)-v : (u32)v;
}
U(CheckDlgButton, 3) { u32 c = dlg_item(a[0], a[1]); if (c) send(c, BM_SETCHECK, a[2]); return 1; }
U(IsDlgButtonChecked, 2) { u32 c = dlg_item(a[0], a[1]); return c ? send(c, BM_GETCHECK) : 0; }
U(CheckRadioButton, 4) {
    Win* w = W(a[0]); if (!w) return 0;
    for (u32 k : std::vector<u32>(w->kids)) if (Win* c = W(k); c && (s32)c->id >= a.i(1) && (s32)c->id <= a.i(2)) send(k, BM_SETCHECK, c->id == a[3]);
    return 1;
}
U(GetNextDlgTabItem, 3) { return next_tab(a[0], a[1], a[2]); }
U(GetNextDlgGroupItem, 3) { return next_group(a[0], a[1], a[2]); }
U(GetDialogBaseUnits, 0) { return mklong(8, 16); }
U(MapDialogRect, 2) {
    if (!W(a[0])) return 0; auto d = dinfo(a[0]); Rc r = getrc(a[1]);
    putrc(a[1], {muldiv(r.l, d->bx, 4), muldiv(r.t, d->by, 8), muldiv(r.r, d->bx, 4), muldiv(r.b, d->by, 8)}); return 1;
}

static int dirlist(u32 dlg, u32 spec, u32 lbid, u32 stid, u32 attr, bool combo) {
    std::string s = S(spec); if (s.empty()) s = "*.*";
    size_t sl = s.find_last_of("\\/:");
    if (sl != s.npos) { std::string dir = s.substr(0, sl + 1); if (dir.size() > 3 && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back(); vfs_chdir(dir); s = s.substr(sl + 1); if (s.empty()) s = "*.*"; }
    if (okp(spec)) gstrcpy(spec, s, s.size() + 1);
    if (stid) set_text(dlg_item(dlg, stid), vfs_cwd());
    u32 c = dlg_item(dlg, lbid); if (!c) return 1;
    u32 add = combo ? CB_ADDSTRING : LB_ADDSTRING;
    send(c, combo ? CB_RESETCONTENT : LB_RESETCONTENT);
    for (auto& e : vfs_list(vfs_cwd())) {
        std::string n;
        if (e.dir) { if (!(attr & DDL_DIRECTORY)) continue; n = "[" + e.name + "]"; }
        else {
            if (attr & DDL_EXCLUSIVE) continue;
            if (s != "*.*" && s != "*" && s.size() > 1 && s[0] == '*' && !lower(e.name).ends_with(lower(s.substr(1)))) continue;
            n = e.name;
        }
        GStr g(n); send(c, add, 0, g);
    }
    if (attr & DDL_DIRECTORY) { GStr g("[..]"); send(c, add, 0, g); }
    if (attr & DDL_DRIVES) for (auto* dr : {"[-c-]", "[-d-]"}) { GStr g(dr); send(c, add, 0, g); }
    return 1;
}
static u32 dirsel(u32 dlg, u32 buf, int cap, u32 id, bool combo) {
    u32 c = dlg_item(dlg, id); int i = send(c, combo ? CB_GETCURSEL : LB_GETCURSEL);
    if (i < 0) return 0;
    GBuf b(1024); send(c, combo ? CB_GETLBTEXT : LB_GETTEXT, i, b);
    std::string s = gstr(b); bool dir = s.size() > 2 && s[0] == '[';
    if (dir) { s = s.substr(1, s.size() - 2); if (s.size() == 3 && s[0] == '-') s = std::string(1, s[1]) + ":"; else s += "\\"; }
    putstr(buf, s, cap); return dir;
}
U(DlgDirListA, 5) { return dirlist(a[0], a[1], a[2], a[3], a[4], false); }
U(DlgDirListComboBoxA, 5) { return dirlist(a[0], a[1], a[2], a[3], a[4], true); }
U(DlgDirSelectExA, 4) { return dirsel(a[0], a[1], a.i(2), a[3], false); }
U(DlgDirSelectComboBoxExA, 4) { return dirsel(a[0], a[1], a.i(2), a[3], true); }

}  // namespace ui

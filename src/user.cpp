// user32 entry points shared with the rest of the runtime, and the window manager.
#include "ui/uiint.h"
#include "mouse.h"
#include "ui/legacy.h"

namespace gdi { bool glide_owns(); int ddraw_owns(); bool foreign_display(); struct Rc { int l, t, r, b; }; extern Rc g_painted; }

u8 g_keys[256], g_dik[256];
int g_mx = 320, g_my = 240, g_screen_w = 640, g_screen_h = 480;
PadState g_pad;
int (*g_ask_hook)(const std::string&, const std::string&, u32);

namespace ui {

std::map<u32, Win> wins;
std::vector<u32> tops;
u32 g_main, g_focus, g_active, g_capture;
bool g_ui, g_excl, g_legacy;
static u32 wnext = 0x10010;
static std::vector<std::unique_ptr<WClass>> classes;
static std::unordered_map<u32, Proc> natives;
static bool app_active, inited;
static bool desk_dirty, ui_forced, ui_off;
static u32 defproc_thunk;

struct Fb { const char *dll, *name; int n; ApiFn fn; };
static std::vector<Fb>& fbs() { static std::vector<Fb> v; return v; }
void fallback(const char* dll, const char* name, int n, ApiFn fn) { fbs().push_back({dll, name, n, fn}); }

static u32 find_api(const char* dll, const char* name) {
    static std::unordered_map<std::string, u32> cache;
    std::string k = std::string(dll) + "!" + name;
    auto it = cache.find(k);
    if (it != cache.end()) return it->second;
    u32 t = api_find(dll, name);
    // Lenient stubs are registered under the same name; only trust real implementations.
    cache[k] = t; return t;
}
static std::set<std::string> real_apis;
static bool probed;
static const char* probe_list[] = {
    "CreateCompatibleDC", "DeleteDC", "SelectObject", "DeleteObject", "BitBlt", "StretchBlt", "CreateDIBSection", "GetDIBits",
    "GetObjectA", "CreateSolidBrush", "GetTextColor", "GetBkColor", "SetTextColor", "SetBkColor", "SetBkMode", "GetStockObject",
    "IntersectClipRect", "SaveDC", "RestoreDC", "SetViewportOrgEx", "CreateRectRgn", "SetRectRgn", "GetRgnBox", "GetPixel",
    "CreateFontIndirectA", "CreateBitmap", "GetCurrentObject", "StretchDIBits", "SetDIBitsToDevice", "GetClipBox", "SelectClipRgn",
    "ExcludeClipRect", "SetDIBits", "CreateDIBitmap", "PatBlt", "CreateCompatibleBitmap", "GetWindowOrgEx", "GetViewportOrgEx", "OffsetViewportOrgEx", "ExtTextOutA",
    "TextOutA", "GetTextExtentPoint32A", "CreatePen", "MoveToEx", "LineTo", "GetObjectType", "MaskBlt", "GdiAlphaBlend", "GdiTransparentBlt",
    nullptr};
static void probe() {
    if (probed) return; probed = true;
    for (auto** p = probe_list; *p; p++) if (api_find("gdi32.dll", *p)) real_apis.insert(std::string("gdi32.dll!") + *p);
    for (auto* p : {"CreateEventA", "SetEvent", "ResetEvent", "WaitForMultipleObjects", "WaitForSingleObject", "CloseHandle", "GlobalAddAtomA", "GlobalGetAtomNameA", "GlobalAlloc", "GlobalLock", "GlobalUnlock", "GlobalSize", "GlobalFree", "GetACP"})
        if (api_find("kernel32.dll", p)) real_apis.insert(std::string("kernel32.dll!") + p);
    for (auto* p : {"AlphaBlend", "TransparentBlt"}) if (api_find("msimg32.dll", p)) real_apis.insert(std::string("msimg32.dll!") + p);
    for (auto* p : {"GetDC", "ReleaseDC", "FillRect", "GetSysColor", "GetSysColorBrush", "BeginPaint", "EndPaint"})
        if (api_find("user32.dll", p)) real_apis.insert(std::string("user32.dll!") + p);
}
bool hasapi(const char* dll, const char* name) { probe(); return real_apis.count(std::string(dll) + "!" + name) > 0; }
u32 callapi(const char* dll, const char* name, std::initializer_list<u32> args, u32 def) {
    if (!cur || !hasapi(dll, name)) return def;
    return guest_call(find_api(dll, name), args);
}

char to_ansi(u16 c) {
    if (c < 0x100) return (char)c;
    if (c >= 0x410 && c <= 0x44f) return (char)(c - 0x410 + 0xc0);
    static const u16 hi[32] = {0x20ac, 0, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17d, 0,
                               0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0, 0x17e, 0x178};
    for (int i = 0; i < 32; i++) if (hi[i] == c) return (char)(0x80 + i);
    if (c == 0x401) return (char)0xa8; if (c == 0x451) return (char)0xb8;
    return '?';
}
std::string wstr(u32 p, int n) {
    std::string s; if (!okp(p)) return s;
    for (int i = 0; n < 0 || i < n; i++) { u16 c = r16(p + 2 * i); if (!c) break; s += to_ansi(c); }
    return s;
}
u32 putwstr(u32 dst, const std::string& s, int cap) {
    if (!okp(dst) || cap <= 0) return 0;
    int n = std::min<int>(s.size(), cap - 1);
    for (int i = 0; i < n; i++) w16(dst + 2 * i, (u8)s[i]);
    w16(dst + 2 * n, 0); return n;
}

// ---------- classes ----------
Win* W(u32 h) {
    if (h <= DESKTOP) return nullptr;
    auto it = wins.find(h); return it == wins.end() || it->second.dead ? nullptr : &it->second;
}
u32 callproc(u32 proc, u32 h, u32 m, u32 wp, u32 lp) {
    if (!proc) return 0;
    if (proc >= TRAP_BASE) { auto it = natives.find(proc); if (it != natives.end()) return it->second(h, m, wp, lp); }
    if (proc < 0x10000) return 0;
    return guest_call(proc, {h, m, wp, lp});
}
u32 native_thunk(const char* name, Proc fn) {
    u32 t = api_thunk(name, 4, [](const Args& a) -> u32 {
        auto it = natives.find(a.c->eip); return it == natives.end() ? 0 : it->second(a[0], a[1], a[2], a[3]);
    });
    natives[t] = fn; return t;
}
static WClass* add_class(WClass c) {
    static u32 atom = 0xc100;
    if (!c.atom) c.atom = atom++;
    c.name = lower(c.orig);
    c.extra.resize(std::min<u32>(c.clsextra, 4096) + 8);
    classes.push_back(std::make_unique<WClass>(std::move(c)));
    return classes.back().get();
}
WClass* reg_builtin(const char* name, Proc fn, Kind k, u32 style, u32 extra, u32 cursor) {
    WClass c; c.orig = name; c.proc = native_thunk(name, fn); c.kind = k; c.builtin = true;
    c.style = style | CS_GLOBALCLASS; c.wndextra = extra; c.cursor = sys_cursor(cursor);
    return add_class(c);
}
WClass* find_class(const std::string& n) {
    ensure_init();
    std::string l = lower(n);
    for (auto it = classes.rbegin(); it != classes.rend(); ++it) if ((*it)->name == l) return it->get();
    return nullptr;
}
WClass* find_class(u32 p) {
    ensure_init();
    if (p < 0x10000) {
        for (auto it = classes.rbegin(); it != classes.rend(); ++it) if ((*it)->atom == p) return it->get();
        return nullptr;
    }
    return find_class(S(p));
}

// ---------- geometry ----------
u32 toplevel(u32 h) {
    Win* w = W(h); if (!w) return 0;
    for (int i = 0; i < 64 && w->child() && W(w->parent); i++) w = W(w->parent);
    return w->hwnd;
}
bool is_child(u32 parent, u32 h) {
    Win* w = W(h);
    for (int i = 0; w && w->child() && i < 64; i++) { if (w->parent == parent) return true; w = W(w->parent); }
    return false;
}
bool visible(u32 h) {
    if (h == DESKTOP) return true;
    Win* w = W(h); if (!w) return false;
    for (int i = 0; i < 64; i++) {
        if (!w->vis()) return false;
        if (!w->child()) return true;
        w = W(w->parent); if (!w) return true;
    }
    return true;
}
bool enabled_tree(u32 h) {
    Win* w = W(h);
    for (int i = 0; w && i < 64; i++) { if (!w->enabled()) return false; if (!w->child()) break; w = W(w->parent); }
    return true;
}
void client_org(u32 h, int& x, int& y) {
    x = y = 0; Win* w = W(h);
    for (int i = 0; w && i < 64; i++) { x += w->cr.l; y += w->cr.t; if (!w->child()) break; w = W(w->parent); }
}
Rc screen_rect(u32 h) {
    Win* w = W(h); if (!w) return {0, 0, g_screen_w, g_screen_h};
    if (!w->child()) return w->wr;
    int x, y; client_org(w->parent, x, y); return w->wr.off(x, y);
}
Rc screen_client(u32 h) {
    Win* w = W(h); if (!w) return {0, 0, g_screen_w, g_screen_h};
    int x, y; client_org(h, x, y); return xywh(x, y, w->cw(), w->ch());
}
std::vector<u32> descendants(u32 h) {
    std::vector<u32> out;
    std::function<void(u32, int)> rec = [&](u32 p, int d) {
        Win* w = W(p); if (!w || d > 32) return;
        for (u32 k : w->kids) { out.push_back(k); rec(k, d + 1); }
    };
    rec(h, 0); return out;
}

static bool has_thick(u32 s) { return (s & WS_THICKFRAME) && (s & (WS_DLGFRAME | WS_BORDER)) != WS_DLGFRAME; }
static bool has_dlgframe(u32 s, u32 ex) { return (ex & WS_EX_DLGMODALFRAME) || (!(s & WS_THICKFRAME) && (s & WS_DLGFRAME)); }
static bool has_thin(u32 s) { return (s & WS_BORDER) || !(s & (WS_CHILD | WS_POPUP)); }
Rc nc_adjust(u32 s, u32 ex, bool menu) {
    int b = 0;
    if ((ex & (WS_EX_STATICEDGE | WS_EX_DLGMODALFRAME)) == WS_EX_STATICEDGE) b++;
    else if ((ex & WS_EX_DLGMODALFRAME) || has_thick(s)) b += 2;
    if (has_thick(s)) b += 1;
    if (has_dlgframe(s, ex)) b += 3 - ((ex & (WS_EX_DLGMODALFRAME)) ? 2 : 0);
    else if (has_thick(s)) b += 1;
    else if (has_thin(s)) b += 1;
    Rc r{b, b, b, b};
    if ((s & WS_CAPTION) == WS_CAPTION) r.t += (ex & WS_EX_TOOLWINDOW) ? 16 : 19;
    if (menu) r.t += 19;
    if (ex & WS_EX_CLIENTEDGE) r = {r.l + 2, r.t + 2, r.r + 2, r.b + 2};
    return r;
}
static Rc client_for(Win* w, const Rc& wr) {
    if (w->flat) return wr;
    Rc a = nc_adjust(w->style, w->exstyle, false);
    Rc c{wr.l + a.l, wr.t + a.t, wr.r - a.r, wr.b - a.b};
    if (!w->child() && w->menu && is_menu(w->menu)) c.t += menubar_height(w->menu, c.w());
    if (w->style & WS_MINIMIZE) return {wr.l, wr.t, wr.l, wr.t};
    if (w->kind != K_SCROLL) {
        if ((w->style & WS_VSCROLL) && c.w() > 16) c.r -= 16;
        if ((w->style & WS_HSCROLL) && c.h() > 16) c.b -= 16;
    }
    if (c.r < c.l) c.r = c.l;
    if (c.b < c.t) c.b = c.t;
    return c;
}
void recalc(u32 h) { if (Win* w = W(h)) w->cr = client_for(w, w->wr); }

// ---------- desktop ----------
bool flat_mode() { return g_excl && !g_ui; }
void ui_present() { if (g_ui) { desk_dirty = false; gdi_present(); } }
void desk_touch() { desk_dirty = true; }
static void paint_desktop() {
    if (g_excl && draw_backdrop()) return;
    u32 dc = gdi_window_dc(DESKTOP, 0, 0, g_screen_w, g_screen_h);
    gdi_fill(dc, 0, 0, g_screen_w, g_screen_h, syscolor(COLOR_BACKGROUND));
    gdi_window_release(dc);
}
void fit_desktop(int w, int h) {
    if (g_excl || (w <= g_screen_w + 8 && h <= g_screen_h + 8)) return;
    static const int m[][2] = {{800, 600}, {1024, 768}, {1280, 1024}, {1600, 1200}};
    for (auto& s : m) if ((s[0] >= w && s[1] >= h) || s[0] == 1600) {
        if (s[0] > g_screen_w) { g_screen_w = s[0]; g_screen_h = s[1]; }
        break;
    }
    if (g_ui) { gdi_desktop(g_screen_w, g_screen_h); paint_desktop(); invalidate_all(); }
}
void want_ui(const char* why) {
    if (g_ui || ui_off) return;
    g_ui = true;
    logf("ui: showing desktop (%s)", why);
    for (u32 t : tops) if (Win* w = W(t); w && w->flat && w->dlg) { w->flat = false; recalc(t); }
    gdi_desktop(g_screen_w, g_screen_h);
    paint_desktop();
    invalidate_all();
    desk_dirty = true;
}
static void leave_ui() {
    if (!g_ui) return;
    g_ui = false; logf("ui: leaving desktop");
    if (g_excl) restore_backdrop();
}
static bool is_control(Win* w) {
    if (w->kind == K_USER || w->kind == K_INTERNAL) return false;
    if (w->kind == K_COMMON && (w->cls->name == "tooltips_class32")) return false;
    return w->wr.w() > 0 && w->wr.h() > 0;
}
static bool has_controls(u32 top, bool strict) {
    for (u32 k : descendants(top)) {
        Win* w = W(k); if (!w || !visible(k)) continue;
        if (is_control(w)) {
            if (strict && w->kind == K_COMMON) continue;
            return true;
        }
        if (!strict && w->kind == K_USER && w->wr.w() > 8 && w->wr.h() > 8 && w->wr.w() < 400) return true;
    }
    return false;
}
void check_ui(u32 h) {
    if (g_ui || ui_off) return;
    u32 t = toplevel(h); Win* w = W(t);
    if (!w || !w->vis() || w->internal || w->wr.w() < 16 || w->wr.h() < 16) return;
    if (w->dlg) {
        // MFC runs modal dialogs itself after disabling the owner.
        Win* o = W(w->owner);
        bool mfc = o && !o->enabled() && (w->style & WS_CAPTION) == WS_CAPTION;
        if (!g_excl || w->dlg->modal || mfc) want_ui("dialog");
        return;
    }
    if (g_excl) return;
    if (ui_forced) { want_ui("gdi game"); return; }
    bool delphi = w->cls->name.size() > 1 && w->cls->name[0] == 't' && find_class("tapplication");
    if (has_controls(t, !delphi)) want_ui("controls");
}
static u32 pick_main() {
    auto good = [](u32 h) { Win* w = W(h); return w && !w->internal && !w->dlg && w->wr.w() > 0 && w->wr.h() > 0; };
    if (good(g_main) && W(g_main)->vis()) return g_main;
    if (good(g_active)) return g_active;
    for (u32 t : tops) if (good(t) && W(t)->vis()) return t;
    for (u32 t : tops) if (good(t)) return t;
    if (W(g_active)) return g_active;
    return g_main;
}
static void flatten(u32 h, bool resize) {
    Win* w = W(h); if (!w) return;
    w->flat = true;
    if (resize) w->wr = {0, 0, g_screen_w, g_screen_h};
    else w->wr = xywh(0, 0, w->wr.w(), w->wr.h());
    w->cr = w->wr;
}
static int gl_w, gl_h;
void enter_excl(int w, int h);
void screen_request(int w, int h) {
    const char* api = cur && cur->in_api ? cur->in_api : "";
    bool glapi = !strncmp(api, "wgl", 3) || !strncmp(api, "gl", 2);
    if (glapi && !g_excl) {
        // Launchers probe OpenGL from inside a dialog; wait for real frames before giving up the desktop.
        bool dlg = false; for (u32 t : tops) if (Win* x = W(t); x && x->dlg) dlg = true;
        if (dlg) { gl_w = w; gl_h = h; return; }
    }
    gl_w = 0;
    enter_excl(w, h);
}
void enter_excl(int w, int h) {
    g_screen_w = w; g_screen_h = h;
    g_excl = true; leave_ui();
    g_main = pick_main();
    flatten(g_main, true);
    for (u32 t : tops) if (Win* x = W(t); x && !x->dlg) { x->flat = true; x->cr = x->wr; }
    g_mx = std::min(g_mx, w - 1); g_my = std::min(g_my, h - 1);
}
static bool foreign_seen;
static Thread* proc_thread; static std::string proc_exe; static int desk_w0 = 640, desk_h0 = 480;
static void tick() {
    if (proc_thread && proc_thread->done && proc_exe != cfg.exe) {
        for (auto it = threads.rbegin(); it != threads.rend(); ++it) if (!(*it)->done && (*it)->prio != 15) { Thread* s = cur; cur = *it; sync_process(); cur = s; break; }
    }
    bool foreign = gdi::ddraw_owns() == 1 || gdi::glide_owns();
    if (gl_w && !foreign && gdi::foreign_display()) { int w = gl_w, h = gl_h; gl_w = 0; enter_excl(w, h); }
    if (foreign != foreign_seen) {
        foreign_seen = foreign;
        if (!foreign && g_excl) {
            g_excl = false;
            for (u32 t : tops) if (Win* x = W(t); x && x->flat) { x->flat = false; recalc(t); }
            for (u32 t : std::vector<u32>(tops)) check_ui(t);
        }
        if (foreign && !g_excl && !ui_forced) {
            // DirectDraw is presenting in windowed mode: its primary surface is the whole screen.
            g_excl = true; leave_ui();
            g_main = pick_main();
            flatten(g_main, false);
            for (u32 t : tops) if (Win* x = W(t); x && !x->dlg) { x->flat = true; x->cr = x->wr; }
        }
    }
    static u32 last;
    if (now_ms() - last < 15) return;
    last = now_ms();
    if (!g_ui && !g_excl && !ui_off && !foreign && gdi_desktop_active()) {
        // An application drawing with GDI for a while is a windowed GDI application.
        static u32 since; if (!since) since = last;
        if (last - since > 1500) for (u32 t : tops) if (Win* w = W(t); w && w->vis() && w->wr.w() >= 16 && w->wr.h() >= 16) { want_ui("gdi drawing"); break; }
    }
    if (g_ui && desk_dirty) ui_present();
    static bool autod = !auto_accept().empty(); static u32 seen, since;
    if (autod && g_ui) {
        Win* w = W(g_active);
        if (w && !(w->dlg && w->dlg->modal)) {
            if (seen != g_active) { seen = g_active; since = last; }
            else if (since && last - since > 800) { since = 0; auto_click(g_active); }
        }
    }
}
void ui_after_close() {
    if (!g_ui || !g_excl || menu_overlay()) return;
    for (u32 t : tops) if (Win* w = W(t); w && w->dlg && w->vis() && !w->destroying) return;
    leave_ui();
}

// ---------- painting ----------
void invalidate(u32 h, const Rc* r, bool erase) {
    Win* w = W(h); if (!w) return;
    Rc c = r ? isect(*r, w->client()) : w->client();
    if (r && c.empty() && g_ui) return;
    w->upd = w->paint ? unite(w->upd, c) : c;
    w->paint = true; if (erase) w->erase = true;
    w->ncpaint = true;
}
static void inval_tree(u32 h) {
    invalidate(h);
    if (Win* w = W(h)) for (u32 k : w->kids) if (Win* c = W(k); c && c->vis()) inval_tree(k);
}
void invalidate_all() { for (u32 t : tops) if (Win* w = W(t); w && w->vis()) inval_tree(t); desk_dirty = true; }
void expose(const Rc& r) {
    if (!g_ui || r.empty()) return;
    if (g_excl && draw_backdrop()) { invalidate_all(); menu_overlay(); }
    else {
        u32 dc = gdi_window_dc(DESKTOP, 0, 0, g_screen_w, g_screen_h);
        gdi_fill(dc, r.l, r.t, r.r, r.b, syscolor(COLOR_BACKGROUND));
        gdi_window_release(dc);
    }
    for (u32 t : tops) if (Win* w = W(t); w && w->vis() && !isect(w->wr, r).empty()) inval_tree(t);
    desk_dirty = true;
}
static void expose_win(u32 h, const Rc& old) {
    Win* w = W(h);
    if (!g_ui) return;
    if (w && w->child() && W(w->parent)) {
        int x, y; client_org(w->parent, x, y);
        Rc r = old.off(-x, -y); invalidate(w->parent, &r);
    } else expose(old);
}
// Child paint order: backdrops first, then in creation order.
std::vector<u32> paint_order(Win* w) {
    std::vector<u32> o;
    for (u32 k : w->kids) if (Win* c = W(k); c && c->backdrop) o.push_back(k);
    for (u32 k : w->kids) if (Win* c = W(k); c && !c->backdrop) o.push_back(k);
    return o;
}
u32 next_paint(Thread* t, u32 filter) {
    std::function<u32(u32)> rec = [&](u32 h) -> u32 {
        Win* w = W(h); if (!w || !w->vis()) return 0;
        if (g_excl && g_ui && w->flat) return 0;
        if (w->paint && w->thr == t && (!filter || filter == h || is_child(filter, h))) return h;
        if (w->kids.empty()) return 0;
        for (u32 k : paint_order(w)) if (u32 r = rec(k)) return r;
        return 0;
    };
    for (auto it = tops.rbegin(); it != tops.rend(); ++it) if (u32 r = rec(*it)) return r;
    return 0;
}
void paint_window(u32 h, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return;
    if (!g_ui) { w->paint = false; w->erase = false; callproc(w->proc, h, WM_PAINT, wp, lp); return; }
    if (w->painting) return;
    w->painting = true; w->queued = false;
    if (w->upd.empty()) w->upd = w->client();
    Rc area = w->upd;
    bool ncp = w->wr != w->cr;
    if (ncp) send(h, WM_NCPAINT, 1, 0);
    w->ncpaint = false;
    if (!w->dead) callproc(w->proc, h, WM_PAINT, wp, lp);
    w->painting = false; w->paint = false; w->erase = false; w->upd = {};
    desk_dirty = true;
    if (w->dead) return;
    for (u32 k : w->kids) if (Win* c = W(k); c && c->vis() && !isect(c->wr, area).empty()) invalidate(k);
    if (w->child()) {
        if (w->backdrop) if (Win* p = W(w->parent)) {
            bool after = false;
            for (u32 k : paint_order(p)) {
                if (k == h) { after = true; continue; }
                if (after) if (Win* c = W(k); c && c->vis() && !isect(c->wr, w->wr).empty()) invalidate(k);
            }
        }
    } else {
        for (u32 t : tops) {
            if (t == h) break;
            Rc dmg = ncp ? w->wr : area.off(w->cr.l, w->cr.t);
            if (Win* o = W(t); o && o->vis() && !isect(o->wr, dmg).empty()) invalidate(t);
        }
    }
}
void update_now(u32 h) {
    Win* w = W(h); if (!w) return;
    if (!g_ui) { if (w->paint) { w->paint = false; send(h, WM_PAINT); } return; }
    if (!visible(h)) return;
    if (w->paint) paint_window(h, 0, 0);
    if (w->dead) return;
    for (u32 k : paint_order(w)) update_now(k);
    if (!w->child()) {
        bool above = false;
        std::vector<u32> order(tops.rbegin(), tops.rend());
        for (u32 t : order) { if (above) update_now(t); if (t == h) above = true; }
    }
}

// ---------- z-order ----------
static std::vector<u32>& sibs(Win* w) {
    if (w->child()) if (Win* p = W(w->parent)) return p->kids;
    return tops;
}
static void zorder(Win* w, u32 after) {
    auto& v = sibs(w);
    std::erase(v, w->hwnd);
    if (after == 1) { v.push_back(w->hwnd); if (!w->child()) w->exstyle &= ~WS_EX_TOPMOST; return; }
    if (after == 0xffffffff) w->exstyle |= WS_EX_TOPMOST;
    if (after == 0xfffffffe) w->exstyle &= ~WS_EX_TOPMOST;
    auto it = std::find(v.begin(), v.end(), after);
    if (it != v.end()) { v.insert(it + 1, w->hwnd); return; }
    size_t i = 0;
    if (!w->child() && !(w->exstyle & WS_EX_TOPMOST)) {
        bool owned_top = false;
        for (Win* o = W(w->owner); o && !owned_top; o = W(o->owner)) owned_top = o->exstyle & WS_EX_TOPMOST;
        if (!owned_top) while (i < v.size() && W(v[i]) && (W(v[i])->exstyle & WS_EX_TOPMOST)) i++;
    }
    v.insert(v.begin() + i, w->hwnd);
    if (!w->child()) {  // keep owned windows above their owner
        std::vector<u32> owned;
        for (u32 t : v) if (Win* o = W(t); o && o->owner == w->hwnd) owned.push_back(t);
        for (auto k = owned.rbegin(); k != owned.rend(); ++k) if (Win* o = W(*k)) zorder(o, 0);
    }
}

// ---------- focus / activation ----------
u32 set_focus(u32 h) {
    u32 old = W(g_focus) ? g_focus : 0;
    if (h == old) return old;
    if (h) {
        Win* w = W(h); if (!w) return 0;
        if (g_ui && !enabled_tree(h)) return 0;
        u32 t = toplevel(h);
        if (t != g_active && !w->internal) { set_active(t); if (g_focus == h) return old; old = W(g_focus) ? g_focus : 0; }
        if (!W(h)) return 0;
    }
    if (has_hook(WH_CBT) && hook(WH_CBT, HCBT_SETFOCUS, h, old)) return 0;
    g_focus = h;
    if (old && W(old)) send(old, WM_KILLFOCUS, h, 0);
    if (h && g_focus == h) send(h, WM_SETFOCUS, old, 0);
    return old;
}
u32 set_active(u32 h) {
    u32 old = W(g_active) ? g_active : 0;
    h = h ? toplevel(h) : 0;
    if (h == old) return old;
    if (h && has_hook(WH_CBT)) {
        GBuf b({0, old});
        if (hook(WH_CBT, HCBT_ACTIVATE, h, b)) return 0;
    }
    if (!app_active && h) {
        app_active = true;
        g_active = h;
        send(h, WM_ACTIVATEAPP, 1, 0);
        if (!g_ui) {
            g_focus = h;
            send(h, WM_NCACTIVATE, 1, 0); send(h, WM_ACTIVATE, 1, 0);
            if (g_focus == h) send(h, WM_SETFOCUS, 0, 0);
            return old;
        }
        g_active = old;
    }
    if (old) {
        send(old, WM_NCACTIVATE, 0, h);
        send(old, WM_ACTIVATE, WA_INACTIVE, h);
        if (W(g_focus) && toplevel(g_focus) == old) { u32 f = g_focus; g_focus = 0; send(f, WM_KILLFOCUS, h, 0); }
    }
    g_active = h;
    if (Win* w = W(h)) {
        if (!w->internal && g_ui) zorder(w, 0);
        if (!W(g_main) || (!g_excl && W(g_main)->wr.empty() && !w->wr.empty())) g_main = h;
        send(h, WM_NCACTIVATE, 1, old);
        if (g_active == h) send(h, WM_ACTIVATE, (w->style & WS_MINIMIZE) ? mklong(WA_ACTIVE, 1) : WA_ACTIVE, old);
        if (g_active == h && (!W(g_focus) || toplevel(g_focus) != h) && W(h)) {
            u32 f = g_focus; g_focus = h;
            if (W(f)) send(f, WM_KILLFOCUS, h, 0);
            send(h, WM_SETFOCUS, 0, 0);
        }
        if (g_ui) invalidate(h);
    }
    return old;
}
static u32 next_active(u32 except) {
    Win* e = W(except);
    auto ok = [&](u32 t) { Win* w = W(t); return w && t != except && w->vis() && w->enabled() && !w->destroying && !w->internal && !(w->exstyle & WS_EX_NOACTIVATE); };
    if (e && ok(e->owner)) return e->owner;
    for (u32 t : tops) if (ok(t) && !W(t)->wr.empty()) return t;
    for (u32 t : tops) if (ok(t)) return t;
    return 0;
}
u32 set_capture(u32 h) {
    u32 old = W(g_capture) ? g_capture : 0;
    g_capture = h;
    if (old && old != h) send(old, WM_CAPTURECHANGED, 0, h);
    return old;
}
void release_capture() { set_capture(0); }

// ---------- positioning ----------
static void minmax(u32 h, int* mm) {
    int d[10] = {0, 0, g_screen_w + 8, g_screen_h + 8, -4, -4, 112, 27, g_screen_w + 12, g_screen_h + 12};
    GBuf b(40); memcpy(gptr(b), d, 40);
    send(h, WM_GETMINMAXINFO, 0, b);
    memcpy(mm, gptr(b), 40);
}
static void send_size(Win* w) {
    u32 t = (w->style & WS_MAXIMIZE) ? SIZE_MAXIMIZED : (w->style & WS_MINIMIZE) ? SIZE_MINIMIZED : SIZE_RESTORED;
    send(w->hwnd, WM_SIZE, t, mklong(w->cw(), w->ch()));
}
bool setpos(u32 h, u32 after, int x, int y, int cx, int cy, u32 f) {
    Win* w = W(h); if (!w) return h == DESKTOP;
    bool was = w->vis();
    if (was) f &= ~SWP_SHOWWINDOW; else f &= ~SWP_HIDEWINDOW;
    if (f & SWP_NOMOVE) { x = w->wr.l; y = w->wr.t; }
    if (f & SWP_NOSIZE) { cx = w->wr.w(); cy = w->wr.h(); }
    if (w->internal) f |= SWP_NOACTIVATE;
    GBuf wp({h, after, (u32)x, (u32)y, (u32)cx, (u32)cy, f});
    if (!(f & SWP_NOSENDCHANGING) && !w->internal) {
        send(h, WM_WINDOWPOSCHANGING, 0, wp);
        if (w->dead) return false;
        after = wp[1]; x = wp[2]; y = wp[3]; cx = wp[4]; cy = wp[5]; f = wp[6];
        if (f & SWP_NOMOVE) { x = w->wr.l; y = w->wr.t; }
        if (f & SWP_NOSIZE) { cx = w->wr.w(); cy = w->wr.h(); }
    }
    cx = std::max(cx, 0); cy = std::max(cy, 0);
    Rc oldscr = screen_rect(h), ow = w->wr, oc = w->cr;
    Rc nw = xywh(x, y, cx, cy);
    bool moved = nw.l != ow.l || nw.t != ow.t, sized = nw.w() != ow.w() || nw.h() != ow.h();
    if (!(f & SWP_NOZORDER)) {
        zorder(w, after);
    }
    if (sized || (f & SWP_FRAMECHANGED)) {
        GBuf nc(52);
        putrc(nc, nw); putrc(nc + 16, ow); putrc(nc + 32, oc); w32(nc + 48, wp);
        if (w->internal || w->flat) putrc(nc, client_for(w, nw));
        else send(h, WM_NCCALCSIZE, 1, nc);
        if (w->dead) return false;
        w->wr = nw; w->cr = w->flat ? nw : getrc(nc);
        if (w->cr.r < w->cr.l) w->cr.r = w->cr.l;
        if (w->cr.b < w->cr.t) w->cr.b = w->cr.t;
    } else if (moved) { w->wr = nw; w->cr = oc.off(nw.l - ow.l, nw.t - ow.t); }
    if (f & SWP_SHOWWINDOW) w->style |= WS_VISIBLE;
    if (f & SWP_HIDEWINDOW) w->style &= ~WS_VISIBLE;
    u32 rf = f;
    if (!moved) rf |= SWP_NOMOVE;
    if (!sized) rf |= SWP_NOSIZE;
    if (w->cr.l == oc.l && w->cr.t == oc.t) rf |= SWP_NOCLIENTMOVE;
    if (w->cr.w() == oc.w() && w->cr.h() == oc.h()) rf |= SWP_NOCLIENTSIZE;
    wp.set(2, x); wp.set(3, y); wp.set(4, cx); wp.set(5, cy); wp.set(6, rf);
    if (f & SWP_SHOWWINDOW) {
        if (w->dlg && !w->child() && !w->internal) fit_desktop(cx, cy);
        check_ui(h);
        if (g_ui) inval_tree(h); else invalidate(h);
    } else if (f & SWP_HIDEWINDOW) expose_win(h, oldscr);
    else if (w->vis() && (moved || sized || (f & SWP_FRAMECHANGED) || (!(f & SWP_NOZORDER) && !w->child()))) {
        if (g_ui) { if (moved || sized) expose_win(h, oldscr); inval_tree(h); }
        else if (sized && !g_excl) invalidate(h);
    }
    if (!w->child() && !w->internal) {
        if ((f & SWP_SHOWWINDOW) && !(f & SWP_NOACTIVATE) && !(w->exstyle & WS_EX_NOACTIVATE)) set_active(h);
        else if (!(f & SWP_NOACTIVATE) && !(f & SWP_NOZORDER) && !(f & SWP_HIDEWINDOW) && w->vis() && g_ui && w->enabled()) set_active(h);
        if ((f & SWP_HIDEWINDOW) && g_active == h && (g_ui || w->dlg)) { if (u32 n = next_active(h)) set_active(n); }
        if (f & SWP_HIDEWINDOW) ui_after_close();
    } else if ((f & SWP_HIDEWINDOW) && (g_focus == h || is_child(h, g_focus)) && g_ui) set_focus(w->parent);
    if (w->dead) return true;
    const u32 aggr = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOCLIENTMOVE | SWP_NOCLIENTSIZE;
    if (((rf & aggr) != aggr || (rf & (SWP_SHOWWINDOW | SWP_HIDEWINDOW | SWP_FRAMECHANGED))) && !w->internal)
        send(h, WM_WINDOWPOSCHANGED, 0, wp);
    return true;
}
bool show(u32 h, int cmd) {
    Win* w = W(h); if (!w) return false;
    bool was = w->vis();
    bool on = cmd != SW_HIDE;
    u32 f = SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER;
    int x = w->wr.l, y = w->wr.t, cx = w->wr.w(), cy = w->wr.h();
    switch (cmd) {
    case SW_SHOWNOACTIVATE: case SW_SHOWNA: case SW_SHOWMINNOACTIVE: case SW_HIDE: f |= SWP_NOACTIVATE; break;
    }
    if (cmd == SW_SHOWMAXIMIZED && !w->child() && !(w->style & WS_MAXIMIZE)) {
        int mm[10]; minmax(h, mm);
        w->normal = w->wr; w->style = (w->style & ~WS_MINIMIZE) | WS_MAXIMIZE;
        if (w->flat) { x = y = 0; cx = g_screen_w; cy = g_screen_h; }
        else { x = mm[4]; y = mm[5]; cx = mm[2]; cy = mm[3]; }
        f &= ~(SWP_NOSIZE | SWP_NOMOVE); f |= SWP_FRAMECHANGED;
    } else if ((cmd == SW_MINIMIZE || cmd == SW_SHOWMINIMIZED || cmd == SW_SHOWMINNOACTIVE || cmd == SW_FORCEMINIMIZE) && !w->child()) {
        if (g_ui && !(w->style & WS_MINIMIZE)) {
            if (!(w->style & WS_MAXIMIZE)) w->normal = w->wr;
            w->style |= WS_MINIMIZE; x = 0; y = g_screen_h - 24; cx = 160; cy = 24;
            f &= ~(SWP_NOSIZE | SWP_NOMOVE); f |= SWP_FRAMECHANGED | SWP_NOACTIVATE;
        }
    } else if ((cmd == SW_RESTORE || cmd == SW_SHOWNORMAL) && (w->style & (WS_MAXIMIZE | WS_MINIMIZE))) {
        w->style &= ~(WS_MAXIMIZE | WS_MINIMIZE);
        if (!w->normal.empty() && !w->flat) { x = w->normal.l; y = w->normal.t; cx = w->normal.w(); cy = w->normal.h(); f &= ~(SWP_NOSIZE | SWP_NOMOVE); }
        f |= SWP_FRAMECHANGED;
    }
    if (was == on && (f & SWP_NOSIZE) && !(f & SWP_FRAMECHANGED)) return was;
    if (was != on) {
        send(h, WM_SHOWWINDOW, on, 0);
        if (w->dead) return was;
        f |= on ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        if (on && !w->child()) f &= ~SWP_NOZORDER;
    }
    if (on && w->needsize) {
        w->needsize = false;
        send_size(w); send(h, WM_MOVE, 0, mklong(w->cr.l, w->cr.t));
    }
    setpos(h, 0, x, y, cx, cy, f);
    if (on && w->dead == false && !w->child() && !g_ui && h == g_main && g_active != h && !(f & SWP_NOACTIVATE)) set_active(h);
    return was;
}
bool enable(u32 h, bool on) {
    Win* w = W(h); if (!w) return false;
    bool wasdis = !w->enabled();
    if (on == !wasdis) return wasdis;
    if (on) w->style &= ~WS_DISABLED;
    else {
        send(h, WM_CANCELMODE);
        w->style |= WS_DISABLED;
        if (g_focus == h || is_child(h, g_focus)) { if (w->child()) set_focus(0); }
    }
    send(h, WM_ENABLE, on, 0);
    if (g_ui) invalidate(h);
    return wasdis;
}
std::string get_text(u32 h) {
    if (!W(h)) return "";
    int n = send(h, WM_GETTEXTLENGTH);
    if (n <= 0) return "";
    n = std::min(n, 1 << 20);
    GBuf b(n + 2); int got = send(h, WM_GETTEXT, n + 1, b);
    return SN(b, std::clamp(got, 0, n));
}
void set_text(u32 h, const std::string& s) { GStr g(s); send(h, WM_SETTEXT, 0, g); }

// ---------- creation ----------
u32 create_window(CreateArgs& c) {
    ensure_init();
    WClass* k = c.gcls ? find_class(c.gcls) : find_class(c.cls);
    if (!k) {
        std::string n = c.gcls ? (c.gcls < 0x10000 ? "#" + std::to_string(c.gcls) : S(c.gcls)) : c.cls;
        logf("ui: unknown window class '%s'", n.c_str());
        WClass d; d.orig = n; d.proc = defproc_thunk; d.inst = c.inst;
        if (c.gcls && c.gcls < 0x10000) d.atom = c.gcls;
        k = add_class(d);
    }
    u32 h = wnext; wnext += 4;
    Win& ref = wins[h]; Win* w = &ref;
    w->hwnd = h; w->cls = k; w->kind = k->kind; w->proc = k->proc; w->style = c.style & ~WS_VISIBLE; w->exstyle = c.exstyle;
    if (pending_dlg) { w->dlg = pending_dlg; w->font = pending_dlg->font; pending_dlg.reset(); }
    w->title = c.title; w->inst = c.inst; w->thr = cur; w->internal = c.internal;
    w->extra.resize(std::max<u32>(256, std::min<u32>(k->wndextra, 65536) + 8));
    if ((w->style & (WS_CHILD | WS_POPUP)) == WS_CHILD) {
        if (W(c.parent)) w->parent = c.parent;
        else w->style = (w->style & ~WS_CHILD) | WS_POPUP;
    }
    if (!w->child()) {
        w->owner = W(c.parent) ? toplevel(c.parent) : 0;
        if (!(w->style & WS_POPUP)) w->style |= WS_CAPTION | WS_CLIPSIBLINGS;
        if (c.menu && is_menu(c.menu)) w->menu = c.menu;
        else if (!c.menu && (k->menu || !k->menuname.empty())) {
            if (!k->menuname.empty()) { GStr s(k->menuname); w->menu = load_menu(k->inst, s); }
            else w->menu = load_menu(k->inst, k->menu);
        }
        w->id = c.menu;
        if (g_excl && w->kind != K_DLG && !w->internal) w->flat = true;
    } else w->id = c.menu;
    int x = c.x, y = c.y, cx = c.w, cy = c.h;
    bool ovl = !(w->style & (WS_CHILD | WS_POPUP));
    if ((u32)x == CW_USEDEFAULT) { x = y = 0; }
    if ((u32)y == CW_USEDEFAULT) y = 0;
    if ((u32)cx == CW_USEDEFAULT) { cx = ovl ? g_screen_w : 0; cy = ovl ? g_screen_h : 0; if (!ovl && !g_ui && !w->child() && !W(g_main)) { cx = g_screen_w; cy = g_screen_h; } }
    if ((u32)cy == CW_USEDEFAULT) cy = ovl ? g_screen_h : 0;
    cx = std::max(cx, 0); cy = std::max(cy, 0);
    w->wr = xywh(x, y, cx, cy); w->cr = client_for(w, w->wr);
    if (w->child()) W(w->parent)->kids.push_back(h);
    else { tops.push_back(h); zorder(w, 0); }
    if (!w->child() && !w->internal && !W(g_main)) g_main = h;
    if (!w->child() && !w->internal) logf("window %x class=%s title='%s' %d,%d %dx%d style=%08x", h, k->name.c_str(), w->title.c_str(), x, y, cx, cy, c.style);
    else TRACE("child %x of %x class=%s id=%d '%s' %d,%d %dx%d style=%08x", h, w->parent, k->name.c_str(), w->id, w->title.c_str(), x, y, cx, cy, c.style);

    u32 gc = c.gcls ? c.gcls : gstrdup(c.cls), gt = c.gtitle ? c.gtitle : gstrdup(c.title);
    GBuf cs({c.param, c.inst, c.menu, c.parent, (u32)cy, (u32)cx, (u32)y, (u32)x, c.style, gt, gc, c.exstyle});
    auto cleanup = [&] { if (!c.gcls) gfree(gc); if (!c.gtitle) gfree(gt); };
    auto fail = [&]() -> u32 {
        std::erase(sibs(w), h); w->dead = true; w->ctl.reset(); w->dlg.reset(); drop_window_msgs(h);
        if (g_main == h) g_main = 0; if (g_focus == h) g_focus = 0; if (g_active == h) g_active = 0;
        cleanup(); return 0;
    };
    if (!w->internal) {
        if (has_hook(WH_CBT)) {
            GBuf cb({cs.p, 0});
            if (hook(WH_CBT, HCBT_CREATEWND, h, cb)) return fail();
            int nx = cs[7], ny = cs[6], ncx = cs[5], ncy = cs[4];
            if (nx != x || ny != y || ncx != cx || ncy != cy) { x = nx; y = ny; cx = std::max(0, ncx); cy = std::max(0, ncy); w->wr = xywh(x, y, cx, cy); }
        }
        if ((ovl || (w->style & WS_THICKFRAME)) && !w->child()) {
            int mm[10]; minmax(h, mm);
            if ((w->style & WS_THICKFRAME) && !w->flat) {
                cx = std::clamp(cx, std::max(0, mm[6]), std::max(std::max(0, mm[6]), mm[8]));
                cy = std::clamp(cy, std::max(0, mm[7]), std::max(std::max(0, mm[7]), mm[9]));
                w->wr = xywh(x, y, cx, cy); cs.set(5, cx); cs.set(4, cy);
            }
        }
    }
    if (w->style & WS_MAXIMIZE && !w->child()) {
        w->normal = w->wr; int mm[10]; minmax(h, mm);
        w->wr = w->flat ? Rc{0, 0, g_screen_w, g_screen_h} : xywh(mm[4], mm[5], mm[2], mm[3]);
    }
    w->style &= ~WS_MINIMIZE;
    w->cr = client_for(w, w->wr);
    u32 r = send(h, WM_NCCREATE, 0, cs);
    if (!r) { TRACE("ui: WM_NCCREATE returned 0 for %s", k->name.c_str()); if (w->dead) return fail(); }
    if (w->dead) return fail();
    {
        GBuf rc(16); putrc(rc, w->wr);
        if (w->flat || w->internal) w->cr = client_for(w, w->wr);
        else { send(h, WM_NCCALCSIZE, 0, rc); w->cr = getrc(rc); }
        if (w->cr.r < w->cr.l) w->cr.r = w->cr.l;
        if (w->cr.b < w->cr.t) w->cr.b = w->cr.t;
    }
    if ((s32)send(h, WM_CREATE, 0, cs) == -1) { cleanup(); destroy_window(h); return 0; }
    cleanup();
    if (w->dead) return 0;
    if (ovl && (g_ui || ui_forced || find_class("tapplication"))) w->needsize = true;
    else { send_size(w); send(h, WM_MOVE, 0, mklong(w->cr.l, w->cr.t)); }
    if (w->dead) return 0;
    if (w->child() && !(w->exstyle & WS_EX_NOPARENTNOTIFY) && !w->internal) send(w->parent, WM_PARENTNOTIFY, mklong(WM_CREATE, w->id), h);
    if (w->dead) return 0;
    if (c.style & WS_VISIBLE) {
        if (w->needsize) { w->needsize = false; send_size(w); send(h, WM_MOVE, 0, mklong(w->cr.l, w->cr.t)); }
        if (w->child() || w->internal) {
            w->style |= WS_VISIBLE;
            if (!w->internal) check_ui(h);
            if (g_ui) inval_tree(h); else invalidate(h);
        } else {
            u32 f = SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE;
            if (!g_ui && h != g_main && W(g_active) && !w->dlg && W(g_main) && !W(g_main)->wr.empty()) f |= SWP_NOACTIVATE;
            setpos(h, 0, 0, 0, 0, 0, f);
        }
    }
    return w->dead ? 0 : h;
}
static void send_destroy(u32 h) {
    Win* w = W(h); if (!w) return;
    w->destroying = true;
    send(h, WM_DESTROY);
    for (u32 k : std::vector<u32>(w->kids)) send_destroy(k);
}
static void send_ncdestroy(u32 h) {
    Win* w = W(h); if (!w) return;
    for (u32 k : std::vector<u32>(w->kids)) send_ncdestroy(k);
    send(h, WM_NCDESTROY);
    std::erase(sibs(w), h);
    w->dead = true; w->paint = false; w->ctl.reset(); w->dlg.reset(); w->kids.clear();
    drop_window_msgs(h);
    if (g_focus == h) g_focus = 0;
    if (g_capture == h) g_capture = 0;
    if (g_active == h) g_active = 0;
    if (g_main == h) g_main = 0;
}
bool destroy_window(u32 h) {
    Win* w = W(h); if (!w || w->destroying) return false;
    if (!w->internal && has_hook(WH_CBT) && hook(WH_CBT, HCBT_DESTROYWND, h, 0)) return false;
    w->destroying = true;
    if (w->child() && !(w->exstyle & WS_EX_NOPARENTNOTIFY) && !w->internal) send(w->parent, WM_PARENTNOTIFY, mklong(WM_DESTROY, w->id), h);
    bool wasdlg = (bool)w->dlg;
    if (!w->child()) for (u32 t : std::vector<u32>(tops)) if (Win* o = W(t); o && o->owner == h) destroy_window(t);
    if (w->vis()) {
        Rc old = screen_rect(h);
        if (!w->child() || g_ui) {
            w->style &= ~WS_VISIBLE;
            if (w->child()) expose_win(h, old); else expose(old);
        }
    }
    if (g_capture == h || is_child(h, g_capture)) g_capture = 0;
    if (g_active == h) {
        u32 n = next_active(h);
        if (n && (g_ui || wasdlg || !g_excl)) set_active(n);
        else if (!g_ui && n) g_active = n;
    }
    if (g_focus == h || is_child(h, g_focus)) {
        if (w->child() && W(w->parent) && !W(w->parent)->destroying) set_focus(w->parent);
        else g_focus = 0;
    }
    send_destroy(h);
    send_ncdestroy(h);
    if (!g_main && !g_legacy) for (u32 t : tops) if (Win* o = W(t); o && !o->internal) { g_main = t; break; }
    ui_after_close();
    return true;
}

// ---------- hit testing ----------
u32 child_at(u32 h, int x, int y, u32 flags) {
    Win* p = W(h);
    auto& v = p ? p->kids : tops;
    if (p && !p->client().in(x, y)) return 0;
    for (int pass = 0; pass < 2; pass++)
        for (u32 k : v) {
            Win* c = W(k); if (!c || c->backdrop != (pass == 1)) continue;
            if ((flags & CWP_SKIPINVISIBLE) && !c->vis()) continue;
            if ((flags & CWP_SKIPDISABLED) && !c->enabled()) continue;
            if ((flags & CWP_SKIPTRANSPARENT) && (c->exstyle & WS_EX_TRANSPARENT)) continue;
            if (c->wr.in(x, y)) return k;
        }
    return h;
}
static u32 hit_rec(u32 h, int x, int y, bool input) {
    Win* w = W(h);
    int ox, oy; client_org(h, ox, oy);
    int cx = x - ox, cy = y - oy;
    if (!w->client().in(cx, cy)) return h;
    for (int pass = 0; pass < 2; pass++)
        for (u32 k : std::vector<u32>(w->kids)) {
            Win* c = W(k); if (!c || !c->vis() || c->backdrop != (pass == 1) || !c->wr.in(cx, cy)) continue;
            if (!c->enabled()) { if (input) return h; continue; }
            u32 r = hit_rec(k, x, y, input);
            if (r) return r;
        }
    if (input && w->child() && (s32)send(h, WM_NCHITTEST, 0, mklong(x, y)) == HTTRANSPARENT) return 0;
    return h;
}
u32 window_in(u32 top, int x, int y) {
    Win* w = W(top); if (!w || !w->vis() || !w->enabled() || !w->wr.in(x, y)) return 0;
    return hit_rec(top, x, y, true);
}
u32 window_at(int x, int y, bool forinput) {
    for (u32 t : std::vector<u32>(tops)) {
        Win* w = W(t); if (!w || !w->vis() || !w->wr.in(x, y)) continue;
        if (!w->enabled()) return forinput ? 0 : t;
        return hit_rec(t, x, y, forinput);
    }
    return forinput ? 0 : DESKTOP;
}

// ---------- default window procedure ----------
u32 defproc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    switch (m) {
    case WM_NCCREATE: if (okp(lp) && okp(r32(lp + 36))) w->title = gstr(r32(lp + 36)); return 1;
    case WM_NCCALCSIZE: putrc(lp, client_for(w, getrc(lp))); return 0;
    case WM_NCHITTEST: return nc_hit(h, lo16(lp), hi16(lp));
    case WM_NCPAINT: nc_paint(h); return 0;
    case WM_NCACTIVATE: if (g_ui) nc_paint(h); return 1;
    case WM_NCLBUTTONDOWN: nc_click(h, wp, lo16(lp), hi16(lp)); return 0;
    case WM_NCLBUTTONDBLCLK: if (wp == HTCAPTION && (w->style & WS_MAXIMIZEBOX)) send(h, WM_SYSCOMMAND, (w->style & WS_MAXIMIZE) ? SC_RESTORE : SC_MAXIMIZE, lp); return 0;
    case WM_WINDOWPOSCHANGING:
        if (!(r32(lp + 24) & SWP_NOSIZE) && (w->style & WS_THICKFRAME) && !w->child() && !w->flat && g_ui) {
            int mm[10]; minmax(h, mm);
            w32(lp + 16, std::clamp((int)r32(lp + 16), mm[6], std::max(mm[6], mm[8])));
            w32(lp + 20, std::clamp((int)r32(lp + 20), mm[7], std::max(mm[7], mm[9])));
        }
        return 0;
    case WM_WINDOWPOSCHANGED: {
        u32 f = r32(lp + 24);
        if (!(f & SWP_NOCLIENTMOVE)) send(h, WM_MOVE, 0, mklong(w->cr.l, w->cr.t));
        if (!(f & SWP_NOCLIENTSIZE) || (f & SWP_STATECHANGED)) send_size(w);
        return 0;
    }
    case WM_CLOSE: destroy_window(h); return 0;
    case WM_PAINT:
        if (g_ui && w->erase) { w->erase = false; u32 dc = win_dc(h); send(h, WM_ERASEBKGND, dc, 0); win_dc_release(dc); }
        w->paint = false; return 0;
    case WM_ERASEBKGND: case WM_ICONERASEBKGND: {
        u32 br = w->cls->brush;
        if (!g_ui) return 1;
        if (!br) return 0;
        fill_brush(wp, w->client(), br, syscolor(COLOR_WINDOW));
        return 1;
    }
    case WM_PRINT: case WM_PRINTCLIENT:
        if (m == WM_PRINTCLIENT || (lp & PRF_ERASEBKGND)) send(h, WM_ERASEBKGND, wp, 0);
        if (m == WM_PRINT && (lp & PRF_CLIENT)) send(h, WM_PRINTCLIENT, wp, lp);
        return 0;
    case WM_SETTEXT: w->title = S(lp); if (g_ui && (w->style & WS_CAPTION) == WS_CAPTION) nc_paint(h); return 1;
    case WM_GETTEXT: return putstr(lp, w->title, wp);
    case WM_GETTEXTLENGTH: return w->title.size();
    case WM_ACTIVATE: if (ulo16(wp) != WA_INACTIVE && !(w->style & WS_MINIMIZE)) set_focus(h); return 0;
    case WM_MOUSEACTIVATE:
        if (w->child()) { u32 r = send(w->parent, WM_MOUSEACTIVATE, wp, lp); if (r) return r; }
        return (lo16(lp) == HTCAPTION) ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_SETCURSOR:
        if (w->child() && send(w->parent, WM_SETCURSOR, wp, lp)) return 1;
        if (lo16(lp) == HTCLIENT) { if (w->cls->cursor && g_ui) set_cursor(w->cls->cursor); return 0; }
        if (g_ui) set_cursor(sys_cursor(IDC_ARROW));
        return 0;
    case WM_MOUSEWHEEL: case WM_CONTEXTMENU: case WM_APPCOMMAND: case WM_HELP:
        if (w->child()) return send(w->parent, m, wp, lp);
        return 0;
    case WM_RBUTTONUP: if (g_ui) send(h, WM_CONTEXTMENU, h, mklong(g_mx, g_my)); return 0;
    case WM_PARENTNOTIFY:
        if (w->child() && !(w->exstyle & WS_EX_NOPARENTNOTIFY)) send(w->parent, m, wp, lp);
        return 0;
    case WM_SYSKEYDOWN:
        if (keydown(VK_MENU) && wp == VK_F4) post(toplevel(h), WM_SYSCOMMAND, SC_CLOSE, 0);
        return 0;
    case WM_SYSCHAR:
        if (wp == VK_RETURN && keydown(VK_MENU)) return 0;
        if (w->child()) return send(w->parent, m, wp, lp);
        if (wp != VK_TAB && wp != VK_ESCAPE) send(h, WM_SYSCOMMAND, SC_KEYMENU, wp);
        return 0;
    case WM_SYSCOMMAND:
        if (w->child()) return send(w->parent, m, wp, lp);
        if (has_hook(WH_CBT) && hook(WH_CBT, HCBT_SYSCOMMAND, wp, lp)) return 0;
        switch (wp & 0xfff0) {
        case SC_CLOSE: return send(h, WM_CLOSE);
        case SC_MINIMIZE: show(h, SW_MINIMIZE); break;
        case SC_MAXIMIZE: show(h, SW_SHOWMAXIMIZED); break;
        case SC_RESTORE: show(h, SW_RESTORE); break;
        case SC_KEYMENU:
            if (g_ui && w->menu) menu_key(h, lp);
            else if (g_excl && w->menu && !lp && g_game.num_opt("fsmenu", 0)) {  // opt-in: menu bar over a fullscreen game
                want_ui("menu");
                if (g_ui) { menu_key(h, 0); ui_after_close(); }
            }
            break;
        case SC_MOUSEMENU: if (g_ui && w->menu) track_menubar(h, lo16(lp), hi16(lp)); break;
        }
        return 0;
    case WM_CTLCOLORMSGBOX: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORBTN:
    case WM_CTLCOLORDLG: case WM_CTLCOLORSCROLLBAR: case WM_CTLCOLORSTATIC: {
        bool white = m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX;
        G("SetTextColor", {wp, syscolor(COLOR_WINDOWTEXT)});
        G("SetBkColor", {wp, syscolor(white ? COLOR_WINDOW : COLOR_BTNFACE)});
        return sysbrush(white ? COLOR_WINDOW : m == WM_CTLCOLORSCROLLBAR ? COLOR_SCROLLBAR : COLOR_BTNFACE);
    }
    case WM_QUERYENDSESSION: case WM_QUERYOPEN: case WM_DEVICECHANGE: return 1;
    case WM_GETDLGCODE: return 0;
    case WM_SETICON: { u32& i = wp ? w->icon : w->iconsm; u32 o = i; i = lp; if (g_ui) nc_paint(h); return o; }
    case WM_GETICON: return wp == 1 ? w->icon : wp == 2 ? (w->iconsm ? w->iconsm : w->cls->iconsm) : w->iconsm;
    case WM_NOTIFYFORMAT: return lp == 3 ? 1 : 0;
    case WM_CANCELMODE: if (g_capture == h) release_capture(); return 0;
    case WM_VKEYTOITEM: case WM_CHARTOITEM: return -1;
    case WM_QUERYDRAGICON: return w->cls->icon;
    case WM_GETHOTKEY: return 0;
    case WM_SETREDRAW: if (wp) { w->style |= WS_VISIBLE; invalidate(h); } else w->style &= ~WS_VISIBLE; return 0;
    }
    return 0;
}

void dump_windows() {
    std::function<void(u32, int)> rec = [&](u32 h, int d) {
        Win* w = W(h); if (!w) return;
        Rc r = screen_rect(h);
        logf("ui: %*s%x %s id=%d '%s' @%d,%d %dx%d c=%d,%d style=%08x ex=%x%s%s", d * 2, "", h, w->cls->orig.c_str(), w->id, w->title.substr(0, 40).c_str(),
             r.l, r.t, r.w(), r.h(), r.l + r.w() / 2, r.t + r.h() / 2, w->style, w->exstyle, w->vis() ? "" : " hidden", h == g_focus ? " focus" : "");
        for (u32 k : w->kids) rec(k, d + 1);
    };
    for (u32 t : tops) rec(t, 0);
}

void sync_process() {
    if (!proc_thread) { proc_thread = cur; proc_exe = cfg.exe; return; }
    if (!proc_thread->done || proc_exe == cfg.exe) return;
    proc_thread = cur; proc_exe = cfg.exe;
    for (auto& [h, w] : wins) { w.dead = true; w.ctl.reset(); w.dlg.reset(); w.kids.clear(); }
    tops.clear(); g_main = g_focus = g_active = g_capture = 0;
    for (auto& c : classes) if (!c->builtin) { c->name = "\x01" + c->name; c->atom = 0; }
    app_active = false; g_ui = false; g_excl = false; gl_w = 0; foreign_seen = false; pending_dlg.reset();
    reset_msg(); reset_images(); reset_menus(); reset_display();
    g_screen_w = desk_w0; g_screen_h = desk_h0;
    g_mx = std::min(g_mx, g_screen_w - 1); g_my = std::min(g_my, g_screen_h - 1);
    gdi_desktop(g_screen_w, g_screen_h);
}
void ensure_init() {
    if (cur) sync_process();
    if (inited) return;
    inited = true;
    defproc_thunk = api_find("user32.dll", "DefWindowProcA");
    natives[defproc_thunk] = defproc;
    WClass d; d.orig = "#32770"; d.atom = 32770; d.proc = api_find("user32.dll", "DefDlgProcA"); d.kind = K_DLG; d.builtin = true;
    d.style = CS_DBLCLKS | CS_SAVEBITS | CS_GLOBALCLASS; d.wndextra = DLGWINDOWEXTRA; d.cursor = sys_cursor(IDC_ARROW);
    natives[d.proc] = dlg_proc;
    add_class(d);
    init_controls(); init_edit(); init_list(); init_comctl(); init_menu(); init_mdi();
}
void init() {
    probe();
    for (auto& f : fbs()) if (!api_find(f.dll, f.name)) { api_def(f.dll, f.name, f.n, f.fn); real_apis.insert(std::string(f.dll) + "!" + f.name); }
    std::string mode = g_game.get("ui");
    ui_forced = mode == "1" || (mode.empty() && g_game.gfx == "gdi");
    ui_off = mode == "0";
    if (int dw = g_game.num_opt("desktopw", 0)) { g_screen_w = dw; g_screen_h = g_game.num_opt("desktoph", dw * 3 / 4); }
    desk_w0 = g_screen_w; desk_h0 = g_screen_h;
    sync_process();
    init_msg();
    on_tick(tick);
}

// ---------- API ----------
static u32 regclass(u32 p, bool ex) {
    ensure_init();
    u32 o = ex ? 4 : 0; WClass c;
    c.style = r32(p + o); c.proc = r32(p + o + 4); c.clsextra = r32(p + o + 8); c.wndextra = r32(p + o + 12); c.inst = r32(p + o + 16);
    c.icon = r32(p + o + 20); c.cursor = r32(p + o + 24); c.brush = r32(p + o + 28);
    u32 mn = r32(p + o + 32), nm = r32(p + o + 36);
    if (okp(mn)) c.menuname = gstr(mn); else c.menu = mn;
    if (ex) c.iconsm = r32(p + 44);
    if (nm < 0x10000) { WClass* e = find_class(nm); c.orig = e ? e->orig : "#" + std::to_string(nm); c.atom = e ? 0 : nm; }
    else c.orig = gstr(nm);
    if (WClass* e = find_class(c.orig)) {
        if (e->builtin) c.kind = e->kind;
        else { c.atom = e->atom; c.kind = e->kind; }
    }
    for (auto& k : classes) if (k->builtin && k->proc == c.proc) c.kind = k->kind;
    // Delphi superclasses controls under names like TButton, TEdit, TComboBox.
    if (c.kind == K_USER && c.orig.size() > 2 && c.orig[0] == 'T') {
        std::string l = lower(c.orig.substr(1));
        static const std::map<std::string, Kind> dm = {{"button", K_BUTTON}, {"checkbox", K_BUTTON}, {"radiobutton", K_BUTTON}, {"bitbtn", K_BUTTON},
            {"edit", K_EDIT}, {"memo", K_EDIT}, {"maskedit", K_EDIT}, {"labelededit", K_EDIT}, {"richedit", K_EDIT}, {"listbox", K_LIST}, {"checklistbox", K_LIST},
            {"filelistbox", K_LIST}, {"directorylistbox", K_LIST}, {"combobox", K_COMBO}, {"drivecombobox", K_COMBO}, {"filtercombobox", K_COMBO},
            {"scrollbar", K_SCROLL}, {"statictext", K_STATIC}, {"trackbar", K_COMMON}, {"progressbar", K_COMMON}, {"updown", K_COMMON},
            {"tabcontrol", K_COMMON}, {"pagecontrol", K_COMMON}, {"listview", K_COMMON}, {"statusbar", K_COMMON}, {"hotkey", K_COMMON}, {"treeview", K_COMMON}};
        auto it = dm.find(l); if (it != dm.end()) c.kind = it->second;
    }
    return add_class(c)->atom;
}
U(RegisterClassA, 1) { return regclass(a[0], false); }
U(RegisterClassExA, 1) { return regclass(a[0], true); }
U(UnregisterClassA, 2) {
    WClass* c = find_class(a[0]); if (!c || c->builtin) return 0;
    c->name = "\x01" + c->name; c->atom = 0; return 1;
}
static u32 classinfo(u32 nm, u32 p, bool ex) {
    WClass* c = find_class(nm);
    if (!c) { set_last_error(1411); return 0; }
    u32 o = ex ? 4 : 0;
    u32 v[] = {c->style, c->proc, c->clsextra, c->wndextra, c->inst, c->icon, c->cursor, c->brush, c->menu, nm};
    memcpy(gptr(p + o), v, 40); if (ex) w32(p + 44, c->iconsm);
    return c->atom;
}
U(GetClassInfoA, 3) { return classinfo(a[1], a[2], false); }
U(GetClassInfoExA, 3) { return classinfo(a[1], a[2], true); }
static u32* clslong(WClass* c, int i) {
    switch (i) {
    case GCL_MENUNAME: return &c->menu; case GCL_HBRBACKGROUND: return &c->brush; case GCL_HCURSOR: return &c->cursor;
    case GCL_HICON: return &c->icon; case GCL_HMODULE: return &c->inst; case GCL_CBWNDEXTRA: return &c->wndextra;
    case GCL_CBCLSEXTRA: return &c->clsextra; case GCL_WNDPROC: return &c->proc; case GCL_STYLE: return &c->style;
    case GCL_HICONSM: return &c->iconsm; case -32: return &c->atom;
    }
    return i >= 0 && i + 4 <= (int)c->extra.size() ? (u32*)&c->extra[i] : nullptr;
}
U(GetClassLongA, 2) { Win* w = W(a[0]); u32* p = w ? clslong(w->cls, a.i(1)) : nullptr; u32 v = 0; if (p) memcpy(&v, p, 4); return v; }
U(GetClassWord, 2) { return api_GetClassLongA(a) & 0xffff; }
U(SetClassLongA, 3) { Win* w = W(a[0]); u32* p = w ? clslong(w->cls, a.i(1)) : nullptr; if (!p) return 0; u32 v, n = a[2]; memcpy(&v, p, 4); memcpy(p, &n, 4); return v; }
U(GetClassNameA, 3) {
    if (a[0] == DESKTOP) return putstr(a[1], "#32769", a.i(2));
    Win* w = W(a[0]); return w ? putstr(a[1], w->cls->orig, a.i(2)) : 0;
}
ALIAS("user32.dll", RealGetWindowClassA, 3, GetClassNameA)

U(CreateWindowExA, 12) {
    CreateArgs c; c.exstyle = a[0]; c.gcls = a[1]; c.gtitle = a[2]; c.title = S(a[2]); c.style = a[3];
    c.x = a.i(4); c.y = a.i(5); c.w = a.i(6); c.h = a.i(7); c.parent = a[8]; c.menu = a[9]; c.inst = a[10]; c.param = a[11];
    if (!c.gcls) c.cls = "";
    return create_window(c);
}
U(DestroyWindow, 1) { return destroy_window(a[0]); }
U(DefWindowProcA, 4) { return defproc(a[0], a[1], a[2], a[3]); }
U(CallWindowProcA, 5) { return callproc(a[0], a[1], a[2], a[3], a[4]); }
U(ShowWindow, 2) { return show(a[0], a[1]); }
ALIAS("user32.dll", ShowWindowAsync, 2, ShowWindow)
U(CloseWindow, 1) { show(a[0], SW_MINIMIZE); return 1; }
U(OpenIcon, 1) { show(a[0], SW_SHOWNORMAL); return 1; }
U(ShowOwnedPopups, 2) { return 1; }
U(EnableWindow, 2) {
    bool r = enable(a[0], a[1] != 0);
    // Some games show a modeless dialog first and disable its owner afterwards to run it modally.
    if (!a[1] && g_excl && !g_ui) for (u32 t : std::vector<u32>(tops)) if (Win* w = W(t); w && w->dlg && w->owner == a[0]) check_ui(t);
    return r;
}
U(IsWindowEnabled, 1) { Win* w = W(a[0]); return w ? w->enabled() : a[0] == DESKTOP; }
U(IsWindow, 1) { return W(a[0]) || a[0] == DESKTOP; }
U(IsWindowVisible, 1) { return visible(a[0]); }
U(IsWindowUnicode, 1) { return 0; }
U(IsIconic, 1) { Win* w = W(a[0]); return w && (w->style & WS_MINIMIZE); }
U(IsZoomed, 1) { Win* w = W(a[0]); return w && (w->style & WS_MAXIMIZE); }
U(AnyPopup, 0) { for (u32 t : tops) if (Win* w = W(t); w && w->owner && w->vis()) return 1; return 0; }

U(UpdateWindow, 1) { update_now(a[0]); return 1; }
U(InvalidateRect, 3) {
    if (!a[0]) { if (g_ui) invalidate_all(); return 1; }
    if (okp(a[1])) { Rc r = getrc(a[1]); invalidate(a[0], &r, a[2] != 0); } else invalidate(a[0], nullptr, a[2] != 0);
    return 1;
}
static void validate(u32 h) { if (Win* w = W(h)) { w->paint = false; w->erase = false; w->queued = false; w->upd = {}; } }
U(ValidateRect, 2) { if (!a[0]) { if (g_ui) invalidate_all(); } else validate(a[0]); return 1; }
static bool rgnbox(u32 rgn, Rc& r) { if (!rgn || !hasG("GetRgnBox")) return false; GBuf b(16); G("GetRgnBox", {rgn, b}); r = getrc(b); return true; }
U(InvalidateRgn, 3) { Rc r; if (rgnbox(a[1], r)) invalidate(a[0], &r, a[2]); else invalidate(a[0], nullptr, a[2]); return 1; }
U(ValidateRgn, 2) { validate(a[0]); return 1; }
static Rc updrect(Win* w) { return w && (w->paint || w->painting || w->queued) && !w->upd.empty() ? w->upd : Rc{}; }
U(GetUpdateRect, 3) { Rc r = updrect(W(a[0])); putrc(a[1], r); return !r.empty(); }
U(GetUpdateRgn, 3) { Rc r = updrect(W(a[0])); G("SetRectRgn", {a[1], (u32)r.l, (u32)r.t, (u32)r.r, (u32)r.b}); return r.empty() ? 1 : 2; }
U(ExcludeUpdateRgn, 2) { return 2; }
U(LockWindowUpdate, 1) { return 1; }
U(RedrawWindow, 4) {
    u32 h = a[0], f = a[3];
    if (!h || h == DESKTOP) { if (f & RDW_INVALIDATE) invalidate_all(); return 1; }
    Win* w = W(h); if (!w) return 0;
    if (f & (RDW_INVALIDATE | RDW_INTERNALPAINT)) {
        Rc r; bool part = false;
        if (okp(a[1])) { r = getrc(a[1]); part = true; } else if (a[2]) part = rgnbox(a[2], r);
        invalidate(h, part ? &r : nullptr, f & RDW_ERASE);
        static const bool exact = g_game.num_opt("win16", 0) != 0;  // only children under the rectangle, as on Windows
        if ((f & RDW_ALLCHILDREN) || (!(f & RDW_NOCHILDREN) && g_ui))
            for (u32 k : w->kids) if (!exact || !part || (W(k) && !isect(W(k)->wr, r).empty())) inval_tree(k);
    }
    if (f & (RDW_VALIDATE | RDW_NOINTERNALPAINT)) validate(h);
    if (f & RDW_NOERASE) w->erase = false;
    if ((f & RDW_FRAME) && g_ui && visible(h)) nc_paint(h);
    if ((f & RDW_UPDATENOW) && g_ui && w->child() && visible(h)) {
        // 16-bit games often redraw a child at once after a dialog closes; a pending repaint of an
        // ancestor would later wipe what they draw on it next, so settle the ancestors first.
        static const bool settle = g_game.num_opt("win16", 0) != 0;
        std::vector<u32> up;
        if (settle) for (Win* c = w; c && c->child(); c = W(c->parent)) up.push_back(c->parent);
        for (auto it = up.rbegin(); it != up.rend(); ++it) if (Win* p = W(*it); p && p->paint && !p->painting) paint_window(*it, 0, 0);
        if (!W(h)) return 1;
    }
    if (f & RDW_UPDATENOW) update_now(h);
    else if ((f & RDW_ERASENOW) && w->erase && g_ui && visible(h)) { u32 dc = win_dc(h); w->erase = false; send(h, WM_ERASEBKGND, dc); win_dc_release(dc); }
    return 1;
}
static u32 scrollwin(u32 h, int dx, int dy, u32 clip, bool kids) {
    Win* w = W(h); if (!w) return 1;
    if (kids) for (u32 k : std::vector<u32>(w->kids)) if (Win* c = W(k)) setpos(k, 0, c->wr.l + dx, c->wr.t + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    invalidate(h); return 2;
}
U(ScrollWindow, 5) { scrollwin(a[0], a.i(1), a.i(2), a[4], !a[3]); return 1; }
U(ScrollWindowEx, 8) {
    u32 r = scrollwin(a[0], a.i(1), a.i(2), a[4], a[7] & 1);
    if (Win* w = W(a[0])) { Rc c = w->client(); putrc(a[6], c); if (a[5]) G("SetRectRgn", {a[5], 0, 0, (u32)c.r, (u32)c.b}); }
    return r;
}

U(GetClientRect, 2) { Win* w = W(a[0]); putrc(a[1], w ? w->client() : Rc{0, 0, g_screen_w, g_screen_h}); return 1; }
U(GetWindowRect, 2) { putrc(a[1], screen_rect(a[0])); return 1; }
static u32 adjust(u32 p, u32 s, bool menu, u32 ex) {
    if (g_excl && !g_ui && !(s & WS_CHILD)) return 1;
    Rc r = getrc(p), d = nc_adjust(s, ex, menu);
    putrc(p, {r.l - d.l, r.t - d.t, r.r + d.r, r.b + d.b}); return 1;
}
U(AdjustWindowRect, 3) { return adjust(a[0], a[1], a[2], 0); }
U(AdjustWindowRectEx, 4) { return adjust(a[0], a[1], a[2], a[3]); }
static void org(u32 h, int& x, int& y) {
    client_org(h, x, y);
    if (flat_mode() && h == g_main) x = y = 0;
}
U(ClientToScreen, 2) { int x, y; org(a[0], x, y); w32(a[1], r32(a[1]) + x); w32(a[1] + 4, r32(a[1] + 4) + y); return 1; }
U(ScreenToClient, 2) { int x, y; org(a[0], x, y); w32(a[1], r32(a[1]) - x); w32(a[1] + 4, r32(a[1] + 4) - y); return 1; }
U(MapWindowPoints, 4) {
    int fx, fy, tx, ty; org(a[0], fx, fy); org(a[1], tx, ty);
    int dx = fx - tx, dy = fy - ty;
    for (u32 i = 0; i < a[3]; i++) { u32 p = a[2] + 8 * i; w32(p, r32(p) + dx); w32(p + 4, r32(p + 4) + dy); }
    return mklong(dx, dy);
}
U(SetWindowPos, 7) { return setpos(a[0], a[1], a.i(2), a.i(3), a.i(4), a.i(5), a[6]); }
U(MoveWindow, 6) { return setpos(a[0], 0, a.i(1), a.i(2), a.i(3), a.i(4), SWP_NOZORDER | SWP_NOACTIVATE | (a[5] ? 0 : SWP_NOREDRAW)); }
struct Dwp { u32 h, after; int x, y, cx, cy; u32 f; };
static std::map<u32, std::vector<Dwp>> deferred; static u32 dnext = 0x5000;
U(BeginDeferWindowPos, 1) { deferred[++dnext]; return dnext; }
U(DeferWindowPos, 8) { auto it = deferred.find(a[0]); if (it == deferred.end()) return 0; it->second.push_back({a[1], a[2], a.i(3), a.i(4), a.i(5), a.i(6), a[7]}); return a[0]; }
U(EndDeferWindowPos, 1) {
    auto it = deferred.find(a[0]); if (it == deferred.end()) return 0;
    auto v = it->second; deferred.erase(it);
    for (auto& d : v) setpos(d.h, d.after, d.x, d.y, d.cx, d.cy, d.f);
    return 1;
}
U(GetWindowPlacement, 2) {
    Win* w = W(a[0]); u32 p = a[1]; if (!w) return 0;
    memset(gptr(p + 4), 0, 40);
    w32(p + 8, (w->style & WS_MINIMIZE) ? SW_SHOWMINIMIZED : (w->style & WS_MAXIMIZE) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    for (int i = 12; i < 28; i += 4) w32(p + i, -1);
    putrc(p + 28, (w->style & (WS_MINIMIZE | WS_MAXIMIZE)) && !w->normal.empty() ? w->normal : w->wr);
    return 1;
}
U(SetWindowPlacement, 2) {
    Win* w = W(a[0]); if (!w) return 0; Rc r = getrc(a[1] + 28); u32 cmd = r32(a[1] + 8);
    if (!r.empty()) { w->normal = r; if (!(w->style & (WS_MINIMIZE | WS_MAXIMIZE))) setpos(a[0], 0, r.l, r.t, r.w(), r.h(), SWP_NOZORDER | SWP_NOACTIVATE); }
    show(a[0], cmd); return 1;
}
static u32* wlong(Win* w, int i) {
    switch (i) {
    case GWL_WNDPROC: return &w->proc; case GWL_HINSTANCE: return &w->inst; case GWL_HWNDPARENT: return w->child() ? &w->parent : &w->owner;
    case GWL_ID: return &w->id; case GWL_STYLE: return &w->style; case GWL_EXSTYLE: return &w->exstyle; case GWL_USERDATA: return &w->user;
    }
    return nullptr;
}
U(GetWindowLongA, 2) {
    Win* w = W(a[0]); if (!w) { if (a[0] == DESKTOP && a.i(1) == GWL_STYLE) return WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS; return 0; }
    u32* p = wlong(w, a.i(1)); return p ? *p : w->xget(a.i(1));
}
U(SetWindowLongA, 3) {
    Win* w = W(a[0]); if (!w) return 0; int i = a.i(1); u32 v = a[2];
    u32* p = wlong(w, i);
    if (!p) { u32 o = w->xget(i); w->xset(i, v); return o; }
    u32 o = *p;
    if (i == GWL_STYLE || i == GWL_EXSTYLE) {
        GBuf ss({o, v});
        send(a[0], WM_STYLECHANGING, i, ss); v = ss[1];
        if (i == GWL_STYLE && W(w->parent) && (v & (WS_CHILD | WS_POPUP)) != WS_CHILD) {
            int x, y; client_org(w->parent, x, y); std::erase(W(w->parent)->kids, w->hwnd);
            w->owner = toplevel(w->parent); w->parent = 0; tops.insert(tops.begin(), w->hwnd);
            w->wr = w->wr.off(x, y); w->cr = w->cr.off(x, y);
        }
        *p = v;
        send(a[0], WM_STYLECHANGED, i, ss);
        if (i == GWL_STYLE && ((o ^ v) & WS_VISIBLE) && (v & WS_VISIBLE)) { check_ui(a[0]); invalidate(a[0]); }
        return o;
    }
    if (i == GWL_WNDPROC && !v) return 0;
    *p = v; return o;
}
U(GetWindowWord, 2) { return api_GetWindowLongA(a) & 0xffff; }
U(SetWindowWord, 3) {
    Win* w = W(a[0]); int i = a.i(1); if (!w || i < 0 || i + 2 > (int)w->extra.size()) return 0;
    u16 o, n = a[2]; memcpy(&o, &w->extra[i], 2); memcpy(&w->extra[i], &n, 2); return o;
}
U(SetWindowTextA, 2) { return W(a[0]) ? send(a[0], WM_SETTEXT, 0, a[1]) : 0; }
U(GetWindowTextA, 3) {
    Win* w = W(a[0]); if (!w) { putstr(a[1], "", a.i(2)); return 0; }
    if (w->thr != cur) return putstr(a[1], w->title, a.i(2));
    return send(a[0], WM_GETTEXT, a[2], a[1]);
}
U(GetWindowTextLengthA, 1) { Win* w = W(a[0]); if (!w) return 0; return w->thr != cur ? w->title.size() : send(a[0], WM_GETTEXTLENGTH); }
U(InternalGetWindowText, 3) { Win* w = W(a[0]); return w ? putwstr(a[1], w->title, a.i(2)) : 0; }
U(SetWindowContextHelpId, 2) { Win* w = W(a[0]); if (w) w->helpid = a[1]; return w != nullptr; }
U(GetWindowContextHelpId, 1) { Win* w = W(a[0]); return w ? w->helpid : 0; }
U(SetWindowRgn, 3) { Win* w = W(a[0]); if (!w) return 0; w->rgn = a[1]; return 1; }
U(GetWindowRgn, 2) { return 0; }

static std::string propkey(u32 p) { return p < 0x10000 ? "#" + std::to_string(p) : lower(S(p)); }
U(SetPropA, 3) { Win* w = W(a[0]); if (!w) return 0; w->props[propkey(a[1])] = a[2]; return 1; }
U(GetPropA, 2) { Win* w = W(a[0]); if (!w) return 0; auto it = w->props.find(propkey(a[1])); return it == w->props.end() ? 0 : it->second; }
U(RemovePropA, 2) { Win* w = W(a[0]); if (!w) return 0; auto it = w->props.find(propkey(a[1])); if (it == w->props.end()) return 0; u32 v = it->second; w->props.erase(it); return v; }

static u32 findwin(u32 parent, u32 after, u32 cls, u32 title) {
    std::string c;
    if (cls) { if (cls < 0x10000) { WClass* k = find_class(cls); if (!k) return 0; c = k->name; } else c = lower(S(cls)); }
    std::string t = lower(S(title));
    Win* p = W(parent);
    auto& v = p ? p->kids : tops; bool go = !after;
    for (u32 h : v) {
        if (!go) { go = h == after; continue; }
        Win* w = W(h); if (!w || w->internal) continue;
        if ((!cls || w->cls->name == c) && (!title || lower(w->title) == t)) return h;
    }
    return 0;
}
U(FindWindowA, 2) { return findwin(0, 0, a[0], a[1]); }
U(FindWindowExA, 4) { return findwin(a[0], a[1], a[2], a[3]); }
U(IsChild, 2) { return is_child(a[0], a[1]); }
U(GetParent, 1) { Win* w = W(a[0]); if (!w) return 0; return w->child() ? w->parent : (w->style & WS_POPUP) ? w->owner : 0; }
U(GetAncestor, 2) {
    Win* w = W(a[0]); if (!w) return 0;
    if (a[1] == GA_PARENT) return w->child() ? w->parent : DESKTOP;
    u32 t = toplevel(a[0]);
    if (a[1] == GA_ROOTOWNER) for (int i = 0; i < 16 && W(t) && W(W(t)->owner); i++) t = W(t)->owner;
    return t;
}
U(SetParent, 2) {
    Win* w = W(a[0]); if (!w) return 0;
    u32 np = a[1] == DESKTOP ? 0 : a[1];
    if (np && !W(np)) return 0;
    bool linked = W(w->parent) != nullptr;
    u32 old = linked ? w->parent : DESKTOP;
    Rc r = w->wr;
    if (linked) { int x, y; client_org(w->parent, x, y); r = r.off(x, y); std::erase(W(w->parent)->kids, w->hwnd); }
    std::erase(tops, w->hwnd);
    w->parent = 0;
    if (w->child() && np) { w->parent = np; W(np)->kids.insert(W(np)->kids.begin(), w->hwnd); }
    else if (w->child()) { w->parent = 0; w->style = (w->style & ~WS_CHILD) | WS_POPUP; tops.insert(tops.begin(), w->hwnd); }
    else if (np) { w->style = (w->style & ~WS_POPUP) | WS_CHILD; w->owner = 0; w->parent = np; W(np)->kids.insert(W(np)->kids.begin(), w->hwnd); }
    else { w->owner = 0; tops.insert(tops.begin(), w->hwnd); }
    int x = 0, y = 0; if (w->child()) client_org(w->parent, x, y);
    int dx = r.l - x - w->wr.l, dy = r.t - y - w->wr.t;
    w->wr = w->wr.off(dx, dy); w->cr = w->cr.off(dx, dy);
    if (g_ui) { expose(r); inval_tree(a[0]); }
    return old;
}
static u32 getwin(u32 h, u32 cmd) {
    if (h == DESKTOP) return cmd == GW_CHILD && !tops.empty() ? tops[0] : 0;
    Win* w = W(h); if (!w) return 0;
    auto& v = sibs(w); auto it = std::find(v.begin(), v.end(), h);
    switch (cmd) {
    case GW_HWNDFIRST: return v.empty() ? 0 : v.front();
    case GW_HWNDLAST: return v.empty() ? 0 : v.back();
    case GW_HWNDNEXT: return it != v.end() && it + 1 != v.end() ? it[1] : 0;
    case GW_HWNDPREV: return it != v.end() && it != v.begin() ? it[-1] : 0;
    case GW_OWNER: return w->owner;
    case GW_CHILD: return w->kids.empty() ? 0 : w->kids[0];
    case GW_ENABLEDPOPUP: for (u32 t : tops) if (Win* o = W(t); o && o->owner == h && o->vis() && o->enabled()) return t; return h;
    }
    return 0;
}
U(GetWindow, 2) { return getwin(a[0], a[1]); }
U(GetTopWindow, 1) { return getwin(a[0] ? a[0] : DESKTOP, GW_CHILD); }
U(GetDesktopWindow, 0) { return DESKTOP; }
U(GetShellWindow, 0) { return 0; }
static u32 enumw(const std::vector<u32>& v, u32 fn, u32 lp) {
    for (u32 h : v) if (Win* w = W(h); w && !w->internal) if (!guest_call(fn, {h, lp})) return 0;
    return 1;
}
U(EnumWindows, 2) { return enumw(std::vector<u32>(tops), a[0], a[1]); }
U(EnumChildWindows, 3) { enumw(W(a[0]) ? descendants(a[0]) : std::vector<u32>(tops), a[1], a[2]); return 1; }
U(EnumThreadWindows, 3) {
    std::vector<u32> v; for (u32 t : tops) if (Win* w = W(t); w && w->thr->id == a[0]) v.push_back(t);
    return v.empty() ? 0 : enumw(v, a[1], a[2]);
}
U(GetWindowThreadProcessId, 2) { if (a[1]) w32(a[1], 0x42); Win* w = W(a[0]); return w ? w->thr->id : a[0] == DESKTOP ? 0x100 : 0; }
U(GetForegroundWindow, 0) { return W(g_active) ? g_active : g_main; }
U(GetActiveWindow, 0) { return W(g_active) ? g_active : g_ui ? 0 : g_main; }
U(GetLastActivePopup, 1) {
    for (u32 t : tops) if (Win* w = W(t); w && w->owner == a[0] && w->vis()) return t;
    return a[0];
}
U(GetFocus, 0) { return W(g_focus) ? g_focus : g_ui ? 0 : g_main; }
U(SetFocus, 1) { return set_focus(a[0]); }
U(SetActiveWindow, 1) { return W(a[0]) ? set_active(a[0]) : 0; }
U(SetForegroundWindow, 1) { if (!W(a[0])) return 0; set_active(a[0]); return 1; }
U(BringWindowToTop, 1) { return setpos(a[0], 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); }
U(SwitchToThisWindow, 2) { set_active(a[0]); return 0; }
U(SetCapture, 1) { return set_capture(a[0]); }
U(ReleaseCapture, 0) { release_capture(); return 1; }
U(GetCapture, 0) { return W(g_capture) ? g_capture : 0; }
U(WindowFromPoint, 2) { return window_at(a.i(0), a.i(1)); }
U(ChildWindowFromPoint, 3) { return child_at(a[0], a.i(1), a.i(2), 0); }
U(ChildWindowFromPointEx, 4) { return child_at(a[0], a.i(1), a.i(2), a[3]); }
U(RealChildWindowFromPoint, 3) { return child_at(a[0], a.i(1), a.i(2), CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT); }
U(GetMenu, 1) { Win* w = W(a[0]); return !w ? 0 : w->child() ? w->id : w->menu; }
U(SetMenu, 2) {
    Win* w = W(a[0]); if (!w || w->child()) return 0;
    if (a[1] && g_game.num_opt("kidsafe", 0)) return 1;  // hidden developer menus
    w->menu = a[1];
    setpos(a[0], 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return 1;
}
U(DrawMenuBar, 1) { if (g_ui && visible(a[0])) nc_paint(a[0]); return 1; }
U(GetWindowInfo, 2) {
    Win* w = W(a[0]); if (!w) return 0; u32 p = a[1];
    putrc(p + 4, screen_rect(a[0])); putrc(p + 20, screen_client(a[0]));
    w32(p + 36, w->style); w32(p + 40, w->exstyle); w32(p + 44, g_active == a[0]); w32(p + 48, w->cr.l - w->wr.l); w32(p + 52, w->wr.b - w->cr.b);
    w16(p + 56, w->cls->atom); w16(p + 58, 0x40a); return 1;
}
U(FlashWindow, 2) { return g_active == a[0]; }
U(FlashWindowEx, 1) { return 1; }
U(AttachThreadInput, 3) { return 1; }
U(SetLayeredWindowAttributes, 4) { return 1; }
U(ArrangeIconicWindows, 1) { return 0; }
U(CascadeWindows, 5) { return 0; }
U(TileWindows, 5) { return 0; }
U(IsHungAppWindow, 1) { return 0; }

}  // namespace ui

using namespace ui;
void init_user() {
    static const char* base[] = {"nfs2", "wc98", "tarzan", "caesar3", "fifa98"};
    bool leg = false; for (auto* b : base) if (cfg.id == b) leg = true;
    g_legacy = g_game.num_opt("legacyui", leg) != 0;
    if (g_legacy) { legacy::install(); return; }
    ui::init();
}
u32 main_hwnd() { return g_legacy ? legacy::main_hwnd() : g_main; }
void post_message(u32 h, u32 m, u32 wp, u32 lp) {
    if (g_legacy) return legacy::post_message(h, m, wp, lp);
    ui::post(h ? h : g_main, m, wp, lp);
}
void set_screen(int w, int h) { if (g_legacy) legacy::set_screen(w, h); else screen_request(w, h); }
void (*g_input_hook)(const HostEvent&);  // src/dos takes over input
extern bool g_mouse_abs_host;
void user_event(const HostEvent& e) {
    if (g_mouse_hooks && e.type == HostEvent::MouseMove && !g_mouse_abs_host) g_mouse_hooks->relative();
    if (g_input_hook) { g_input_hook(e); return; } if (g_legacy) legacy::user_event(e); else input_event(e); }
void user_validate(u32 h) { if (g_legacy) legacy::user_validate(h); else if (Win* w = W(h)) { w->paint = false; w->erase = false; w->queued = false; w->upd = {}; } }
bool user_client_rect(u32 h, int& x, int& y, int& w, int& hh) {
    if (g_legacy) return legacy::user_client_rect(h, x, y, w, hh);
    if (!W(h)) return false;
    Rc r = screen_client(h); x = r.l; y = r.t; w = r.w(); hh = r.h(); return true;
}
u32 user_send(u32 h, u32 m, u32 wp, u32 lp) { return g_legacy ? legacy::user_send(h, m, wp, lp) : ui::send(h, m, wp, lp); }
bool user_window_rect(u32 h, int& x, int& y, int& w, int& hh) {
    if (g_legacy) return legacy::user_client_rect(h, x, y, w, hh);
    if (!W(h)) return false;
    Rc r = screen_rect(h); x = r.l; y = r.t; w = r.w(); hh = r.h(); return true;
}
bool user_ui_active() { return !g_legacy && g_ui; }
bool user_fullscreen() { return g_legacy || (g_excl && !g_ui); }
void user_painted(u32 h) {
    // GDI drew directly on a window outside WM_PAINT.
    if (g_legacy || !g_ui) return;
    desk_touch();
    Win* w = W(h); if (!w || w->painting) return;
    static const bool exact = g_game.num_opt("win16", 0) != 0;  // leave children the drawing did not cover alone
    Rc dmg{gdi::g_painted.l, gdi::g_painted.t, gdi::g_painted.r, gdi::g_painted.b};
    for (u32 k : w->kids) if (Win* c = W(k); c && c->vis() && (!exact || !isect(screen_rect(k), dmg).empty())) invalidate(k);
}

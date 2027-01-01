// Original minimal user32, kept verbatim for the baseline fullscreen games that were tuned against it.
#include "core.h"
#include "mouse.h"
#include "ui.h"
#include <algorithm>

#include "legacy.h"
namespace legacy {
struct Reg { const char* n; int c; ApiFn f; };
static std::vector<Reg>& regs() { static std::vector<Reg> v; return v; }
#define U(n, c) static u32 api_##n(const Args& a); \
    static struct R_##n { R_##n() { regs().push_back({#n, c, api_##n}); } } r_##n; \
    static u32 api_##n([[maybe_unused]] const Args& a)
void install() { for (auto& r : regs()) api_def("user32.dll", r.n, r.c, r.f); }


struct WClass { std::string name; u32 proc, style, atom, extra; };
struct Win {
    u32 hwnd, proc, style, exstyle, parent, inst, id, user = 0, menu = 0;
    int x, y, w, h; bool visible = false, dead = false, paint = false;
    std::string cls, title; Thread* owner; std::vector<u32> extra;
};
static std::vector<WClass> classes;
static std::map<u32, Win> wins;
static u32 wnext = 0x10010, g_main, g_focus;
static int cursor_count = 0;
static bool cursor_null;
struct Hook { u32 id, type, proc; };
static std::vector<Hook> hooks;

static Win* W(u32 h) { auto it = wins.find(h); return it == wins.end() || it->second.dead ? nullptr : &it->second; }
u32 main_hwnd() { return g_main; }

static std::string cname(u32 p) {
    if (p < 0x10000) { for (auto& c : classes) if (c.atom == p) return c.name; return "#" + std::to_string(p); }
    return lower(gstr(p));
}
static WClass* findcls(const std::string& n) { for (auto& c : classes) if (c.name == n) return &c; return nullptr; }
static u32 send(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w || !w->proc) return 0;
    return guest_call(w->proc, {h, m, wp, lp});
}
void post_message(u32 h, u32 m, u32 wp, u32 lp) {
    if (!h) h = g_main;
    Win* w = W(h); Thread* t = w ? w->owner : (threads.empty() ? nullptr : threads[0]);
    if (!t) return;
    if (m == 0x200 && !t->msgs.empty() && t->msgs.back().msg == 0x200) t->msgs.pop_back();
    t->msgs.push_back({h, m, wp, lp, now_ms()});
}
static void activate(u32 h) {
    g_focus = h;
    send(h, 0x1c, 1, 0); send(h, 0x86, 1, 0); send(h, 0x06, 1, 0); send(h, 0x07, 0, 0);
}
void set_screen(int w, int h) {
    g_screen_w = w; g_screen_h = h;
    if (Win* x = W(g_main)) { x->x = x->y = 0; x->w = w; x->h = h; }
    g_mx = std::min(g_mx, w - 1); g_my = std::min(g_my, h - 1);
}
static void upd_cursor() { host_show_cursor(cursor_count >= 0 && !cursor_null); }

static u32 mkeys() { return (g_keys[1] ? 1 : 0) | (g_keys[2] ? 2 : 0) | (g_keys[16] ? 4 : 0) | (g_keys[17] ? 8 : 0); }
static u32 mpos() { return (g_mx & 0xffff) | (g_my << 16); }
static std::map<u32, int> pending_char;

void user_event(const HostEvent& e) {
    switch (e.type) {
    case HostEvent::Key: {
        int vk = e.vk & 255;
        bool was = g_keys[vk];
        g_keys[vk] = e.down ? 0x80 : 0;
        if (vk >= 0xa0 && vk <= 0xa5) g_keys[0x10 + (vk - 0xa0) / 2] = g_keys[vk & ~1] | g_keys[vk | 1], vk = 0x10 + (vk - 0xa0) / 2;
        if (!e.repeat || !was) { g_dik[e.dik & 255] = e.down ? 0x80 : 0; dinput_key(e.dik & 255, e.down); }
        u32 lp = 1 | ((e.dik & 0x7f) << 16) | ((e.dik & 0x80) ? 1 << 24 : 0);
        if (was) lp |= 1 << 30;
        if (!e.down) lp |= 3u << 30;
        if (e.down) pending_char[vk] = e.ch;
        post_message(g_main, e.down ? 0x100 : 0x101, vk, lp);
        break;
    }
    case HostEvent::MouseMove:
        g_mx = std::clamp((int)(e.x * g_screen_w), 0, g_screen_w - 1);
        g_my = std::clamp((int)(e.y * g_screen_h), 0, g_screen_h - 1);
        dinput_mouse((int)e.dx, (int)e.dy, -1, false);
        post_message(g_main, 0x200, mkeys(), mpos());
        break;
    case HostEvent::MouseButton: {
        static const int vk[] = {1, 2, 4}; static const u32 msg[] = {0x201, 0x204, 0x207};
        int b = std::clamp(e.button, 0, 2);
        g_keys[vk[b]] = e.down ? 0x80 : 0;
        dinput_mouse(0, 0, b, e.down);
        post_message(g_main, msg[b] + (e.down ? 0 : 1), mkeys(), mpos());
        break;
    }
    case HostEvent::Wheel: post_message(g_main, 0x20a, mkeys() | ((u32)(s32)(e.dy * 120) << 16), mpos()); break;
    case HostEvent::Quit: quit(0);
    case HostEvent::Focus:
        if (!e.down) for (int i = 0; i < 256; i++) { if (g_dik[i]) dinput_key(i, false); g_dik[i] = g_keys[i] = 0; }
        break;
    }
}

// ---------- windows ----------
U(RegisterClassA, 1) {
    u32 p = a[0]; WClass c{cname(r32(p + 36)), r32(p + 4), r32(p), 0xc000 + (u32)classes.size(), r32(p + 12)};
    classes.push_back(c); return c.atom;
}
U(RegisterClassExA, 1) {
    u32 p = a[0]; WClass c{cname(r32(p + 40)), r32(p + 8), r32(p + 4), 0xc000 + (u32)classes.size(), r32(p + 16)};
    classes.push_back(c); return c.atom;
}
U(UnregisterClassA, 2) { return 1; }
U(GetClassInfoA, 3) {
    WClass* c = findcls(cname(a[1])); if (!c) return 0;
    memset(gptr(a[2]), 0, 40); w32(a[2], c->style); w32(a[2] + 4, c->proc); w32(a[2] + 36, a[1]); return 1;
}
U(GetClassLongA, 2) { Win* w = W(a[0]); if (!w) return 0; WClass* c = findcls(w->cls); return !c ? 0 : a.i(1) == -24 ? c->proc : a.i(1) == -26 ? c->style : 0; }
U(CreateWindowExA, 12) {
    Win w{}; w.hwnd = wnext; wnext += 4;
    w.cls = cname(a[1]); WClass* c = findcls(w.cls);
    w.proc = c ? c->proc : api_find("user32.dll", "DefWindowProcA");
    w.exstyle = a[0]; w.title = a[2] >= 0x10000 ? gstr(a[2]) : ""; w.style = a[3];
    w.x = a[4] == 0x80000000 ? 0 : a.i(4); w.y = a[5] == 0x80000000 ? 0 : a.i(5);
    w.w = a[6] == 0x80000000 ? g_screen_w : a.i(6); w.h = a[7] == 0x80000000 ? g_screen_h : a.i(7);
    w.parent = a[8]; w.id = a[9]; w.inst = a[10]; w.owner = cur;
    w.extra.resize(64);
    u32 h = w.hwnd; wins[h] = w;
    bool top = !(w.style & 0x40000000);
    if (top && !W(g_main)) g_main = h;
    logf("window %x class=%s title='%s' %dx%d style=%08x", h, w.cls.c_str(), w.title.c_str(), w.w, w.h, w.style);
    u32 cs = galloc(48);
    u32 v[] = {a[11], a[10], a[9], a[8], a[7], a[6], a[5], a[4], a[3], a[2], a[1], a[0]};
    memcpy(gptr(cs), v, 48);
    send(h, 0x81, 0, cs);
    if ((s32)send(h, 0x01, 0, cs) == -1) { wins[h].dead = true; return 0; }
    gfree(cs);
    send(h, 0x05, 0, (w.w & 0xffff) | (w.h << 16));
    send(h, 0x03, 0, (w.x & 0xffff) | (w.y << 16));
    if (w.style & 0x10000000) { wins[h].visible = true; wins[h].paint = true; if (h == g_main) activate(h); }
    return h;
}
U(DestroyWindow, 1) {
    Win* w = W(a[0]); if (!w) return 0;
    send(a[0], 0x02, 0, 0); send(a[0], 0x82, 0, 0); w->dead = true;
    if (g_main == a[0]) g_main = 0; return 1;
}
U(DefWindowProcA, 4) {
    switch (a[1]) {
    case 0x81: return 1;
    case 0x10: if (Win* w = W(a[0])) { send(a[0], 2, 0, 0); w->dead = true; } return 0;
    case 0x0f: if (Win* w = W(a[0])) w->paint = false; return 0;
    case 0x14: return 1;
    case 0x0c: if (Win* w = W(a[0])) w->title = gstr(a[3]); return 1;
    }
    return 0;
}
U(CallWindowProcA, 5) { return guest_call(a[0], {a[1], a[2], a[3], a[4]}); }
U(ShowWindow, 2) {
    Win* w = W(a[0]); if (!w) return 0; bool was = w->visible;
    w->visible = a[1] != 0;
    if (w->visible && !was) { w->paint = true; send(a[0], 0x18, 1, 0); if (a[0] == g_main) activate(a[0]); }
    return was;
}
U(UpdateWindow, 1) { Win* w = W(a[0]); if (w && w->paint) { w->paint = false; send(a[0], 0x0f, 0, 0); } return 1; }
void user_validate(u32 h) { if (Win* w = W(h)) w->paint = false; }
U(InvalidateRect, 3) { if (Win* w = W(a[0])) w->paint = true; return 1; }
static void rect(u32 p, int l, int t, int r, int b) { w32(p, l); w32(p + 4, t); w32(p + 8, r); w32(p + 12, b); }
U(SetRect, 5) { rect(a[0], a[1], a[2], a[3], a[4]); return 1; }
U(GetClientRect, 2) { Win* w = W(a[0]); if (w) rect(a[1], 0, 0, w->w, w->h); else rect(a[1], 0, 0, g_screen_w, g_screen_h); return 1; }
U(GetWindowRect, 2) { Win* w = W(a[0]); if (w) rect(a[1], w->x, w->y, w->x + w->w, w->y + w->h); else rect(a[1], 0, 0, g_screen_w, g_screen_h); return 1; }
U(AdjustWindowRect, 3) { return 1; }
U(AdjustWindowRectEx, 4) { return 1; }
U(ClientToScreen, 2) { return 1; }
U(ScreenToClient, 2) { return 1; }
static void movewin(Win* w, int x, int y, int cx, int cy) {
    bool sz = cx != w->w || cy != w->h;
    w->x = x; w->y = y; w->w = cx; w->h = cy;
    if (sz) send(w->hwnd, 5, 0, (cx & 0xffff) | (cy << 16));
}
U(SetWindowPos, 7) {
    Win* w = W(a[0]); if (!w) return 0; u32 f = a[6];
    movewin(w, f & 2 ? w->x : a.i(2), f & 2 ? w->y : a.i(3), f & 1 ? w->w : a.i(4), f & 1 ? w->h : a.i(5));
    if ((f & 0x40) && !w->visible) { w->visible = true; w->paint = true; if (a[0] == g_main) activate(a[0]); }
    return 1;
}
U(MoveWindow, 6) { if (Win* w = W(a[0])) movewin(w, a[1], a[2], a[3], a[4]); return 1; }
U(GetWindowPlacement, 2) { Win* w = W(a[1 - 1]); u32 p = a[1]; memset(gptr(p + 4), 0, 40); w32(p + 8, 1); if (w) rect(p + 28, w->x, w->y, w->x + w->w, w->y + w->h); return 1; }
static u32* wlong(Win* w, int i) {
    switch (i) { case -4: return &w->proc; case -6: return &w->inst; case -8: return &w->parent; case -12: return &w->id;
    case -16: return &w->style; case -20: return &w->exstyle; case -21: return &w->user; }
    return i >= 0 && i < 256 ? &w->extra[i / 4] : nullptr;
}
U(GetWindowLongA, 2) { Win* w = W(a[0]); u32* p = w ? wlong(w, a.i(1)) : nullptr; return p ? *p : 0; }
U(SetWindowLongA, 3) { Win* w = W(a[0]); u32* p = w ? wlong(w, a.i(1)) : nullptr; if (!p) return 0; u32 o = *p; *p = a[2]; return o; }
U(SetWindowTextA, 2) { if (Win* w = W(a[0])) w->title = gstr(a[1]); return 1; }
U(FindWindowA, 2) {
    for (auto& [h, w] : wins) if (!w.dead && (!a[0] || w.cls == cname(a[0])) && (!a[1] || w.title == gstr(a[1]))) return h;
    return 0;
}
U(IsWindow, 1) { return W(a[0]) != nullptr; }
U(IsWindowVisible, 1) { Win* w = W(a[0]); return w && w->visible; }
U(IsIconic, 1) { return 0; }
U(IsChild, 2) { Win* w = W(a[1]); return w && w->parent == a[0]; }
U(GetParent, 1) { Win* w = W(a[0]); return w ? w->parent : 0; }
U(GetTopWindow, 1) { return a[0] ? 0 : g_main; }
U(GetWindow, 2) { return 0; }
U(GetDesktopWindow, 0) { return 0x10000; }
U(GetWindowThreadProcessId, 2) { if (a[1]) w32(a[1], 0x42); Win* w = W(a[0]); return w ? w->owner->id : 0; }
U(GetForegroundWindow, 0) { return g_main; }
U(GetActiveWindow, 0) { return g_main; }
U(GetLastActivePopup, 1) { return a[0]; }
U(GetFocus, 0) { return g_focus ? g_focus : g_main; }
U(SetFocus, 1) { u32 o = g_focus; g_focus = a[0]; return o; }
U(SetActiveWindow, 1) { if (g_focus != a[0] && W(a[0])) activate(a[0]); return g_main; }
U(SetForegroundWindow, 1) { if (g_focus != a[0] && W(a[0])) activate(a[0]); return 1; }
U(BringWindowToTop, 1) { return 1; }
U(GetMenu, 1) { return 0; }
U(SetMenu, 2) { return 1; }
U(LoadIconA, 2) { return 0x2001; }
U(LoadCursorA, 2) { return 0x2002; }
U(LoadBitmapA, 2) { u32 r = res_find(a[0], 2, a[1], nullptr); return r ? gdi_load_dib(r) : 0x2003; }
U(LoadStringA, 4) {
    u32 r = res_find(a[0], 6, (a[1] >> 4) + 1, nullptr); if (!r) { if (a[3]) w8(a[2], 0); return 0; }
    for (u32 i = 0; i < (a[1] & 15); i++) r += 2 + 2 * r16(r);
    std::string s; for (u32 i = 0; i < r16(r); i++) s += (char)r16(r + 2 + 2 * i);
    gstrcpy(a[2], s, a[3]); return std::min<u32>(s.size(), a[3] ? a[3] - 1 : 0);
}
U(SetCursor, 1) { cursor_null = !a[0]; upd_cursor(); return 0x2002; }
U(ShowCursor, 1) { cursor_count += a[0] ? 1 : -1; upd_cursor(); return cursor_count; }
U(GetCursorPos, 1) { if (g_mouse_hooks) g_mouse_hooks->get_pos(); w32(a[0], g_mx); w32(a[0] + 4, g_my); return 1; }
U(SetCursorPos, 2) { if (g_mouse_hooks) g_mouse_hooks->set_pos(a.i(0), a.i(1)); g_mx = a.i(0); g_my = a.i(1); host_warp_mouse((g_mx + .5f) / g_screen_w, (g_my + .5f) / g_screen_h); return 1; }
U(ClipCursor, 1) { return 1; }
U(SetCapture, 1) { return 0; }
U(ReleaseCapture, 0) { return 1; }
U(GetSystemMetrics, 1) {
    switch (a[0]) {
    case 0: case 16: case 61: case 78: return g_screen_w;
    case 1: case 17: case 62: case 79: return g_screen_h;
    case 2: case 3: return 16; case 4: return 19; case 11: case 12: case 13: case 14: return 32;
    case 19: return 1; case 43: return 2; case 80: return 1;
    }
    return 0;
}
U(SystemParametersInfoA, 4) {
    u32 act = a[0], p = a[2];
    if (act == 0x30 && p) rect(p, 0, 0, g_screen_w, g_screen_h);
    else if (p >= 0x10000 && (act == 0x10 || act == 0x0e || act == 0x16 || act == 0x26 || act == 0x4a || act == 0x54)) w32(p, 0);
    else if (p >= 0x10000 && (act == 0x32 || act == 0x34 || act == 0x3a)) w32(p + 4, 0);
    return 1;
}
U(ChangeDisplaySettingsA, 2) { return 0; }

// ---------- messages ----------
static bool peek(Msg& m, u32 lo, u32 hi, bool rm) {
    auto& q = cur->msgs;
    for (auto it = q.begin(); it != q.end(); ++it) {
        if ((lo || hi) && (it->msg < lo || it->msg > hi) && it->msg != 0x12) continue;
        m = *it; if (rm) q.erase(it); return true;
    }
    if ((!lo && !hi) || (lo <= 0xf && hi >= 0xf))
        for (auto& [h, w] : wins) if (!w.dead && w.paint && w.visible && w.owner == cur) { m = {h, 0xf, 0, 0, now_ms()}; if (rm) w.paint = false; return true; }
    return false;
}
static void putmsg(u32 p, const Msg& m) {
    u32 v[] = {m.hwnd, m.msg, m.wp, m.lp, m.time, (u32)g_mx, (u32)g_my}; memcpy(gptr(p), v, 28);
}
U(PeekMessageA, 5) {
    Msg m; if (peek(m, a[2], a[3], a[4] & 1)) { putmsg(a[0], m); return 1; }
    spin_check(400000);
    static u32 n; if ((++n & 15) == 0) sched_yield();
    return 0;
}
U(GetMessageA, 4) {
    Msg m; u32 lo = a[2], hi = a[3];
    sched_wait([&] { return peek(m, lo, hi, true); }, 0xffffffff);
    putmsg(a[0], m); return m.msg != 0x12;
}
U(WaitMessage, 0) { Msg m; sched_wait([&] { return peek(m, 0, 0, false); }, 0xffffffff); return 1; }
U(TranslateMessage, 1) {
    u32 p = a[0];
    if (r32(p + 4) == 0x100) { int ch = pending_char[r32(p + 8)]; if (ch) cur->msgs.push_front({r32(p), 0x102, (u32)ch, r32(p + 12), now_ms()}); return 1; }
    return 0;
}
U(DispatchMessageA, 1) {
    u32 p = a[0], h = r32(p), m = r32(p + 4), wp = r32(p + 8), lp = r32(p + 12);
    if (m == 0x100 || m == 0x101)
        for (auto& k : hooks) if (k.type == 2 && guest_call(k.proc, {0, wp, lp})) return 0;
    if (m == 0x113 && lp) return guest_call(lp, {h, m, wp, now_ms()});
    return send(h, m, wp, lp);
}
U(PostMessageA, 4) { post_message(a[0], a[1], a[2], a[3]); return 1; }
U(PostThreadMessageA, 4) {
    for (auto* t : threads) if (t->id == a[0]) { t->msgs.push_back({0, a[1], a[2], a[3], now_ms()}); return 1; }
    return 0;
}
U(PostQuitMessage, 1) { cur->msgs.push_back({0, 0x12, a[0], 0, now_ms()}); return 0; }
U(SendMessageA, 4) { return send(a[0], a[1], a[2], a[3]); }
U(SendNotifyMessageA, 4) { Win* w = W(a[0]); if (w && w->owner != cur) post_message(a[0], a[1], a[2], a[3]); else send(a[0], a[1], a[2], a[3]); return 1; }
U(SendMessageTimeoutA, 7) { u32 r = send(a[0], a[1], a[2], a[3]); if (a[6]) w32(a[6], r); return 1; }
U(SetWindowsHookExA, 4) { hooks.push_back({(u32)hooks.size() + 1, a[0], a[1]}); return hooks.size(); }
U(UnhookWindowsHookEx, 1) { for (auto& k : hooks) if (k.id == a[0]) k.type = 0; return 1; }
U(CallNextHookEx, 4) { return 0; }

U(GetAsyncKeyState, 1) { static u32 n; if ((++n & 255) == 0) sched_yield(); return g_keys[a[0] & 255] ? 0x8000 : 0; }
U(GetKeyState, 1) { return g_keys[a[0] & 255] ? 0xff80 : 0; }
U(GetKeyboardState, 1) { memcpy(gptr(a[0]), g_keys, 256); return 1; }
U(GetKeyboardType, 1) { return a[0] == 0 ? 4 : a[0] == 2 ? 12 : 0; }
U(keybd_event, 4) { return 0; }
U(MessageBeep, 1) { return 1; }
U(MessageBoxA, 4) {
    logf("MessageBox [%s]: %s", gstr(a[2]), gstr(a[1]));
    if (!cfg.headless && g_ask_hook) return g_ask_hook(gstr(a[2]), gstr(a[1]), a[3] & 15);
    if (!cfg.headless) host_message(gstr(a[2]), gstr(a[1]));
    u32 t = a[3] & 15; return t == 4 || t == 3 ? 6 : 1;
}
U(CharUpperA, 1) { if (a[0] < 0x10000) return toupper(a[0] & 255); for (char* s = (char*)gptr(a[0]); *s; s++) *s = toupper((u8)*s); return a[0]; }
U(CharUpperBuffA, 2) { for (u32 i = 0; i < a[1]; i++) w8(a[0] + i, toupper(r8(a[0] + i))); return a[1]; }
U(CharLowerA, 1) { if (a[0] < 0x10000) return tolower(a[0] & 255); for (char* s = (char*)gptr(a[0]); *s; s++) *s = tolower((u8)*s); return a[0]; }

static std::string gformat(const char* f, u32 ap) {
    std::string o; char b[512];
    while (*f) {
        if (*f != '%') { o += *f++; continue; }
        std::string spec = "%"; f++;
        if (*f == '%') { o += '%'; f++; continue; }
        while (*f && strchr("-+ #0123456789.", *f)) spec += *f++;
        while (*f == 'l' || *f == 'h') f++;
        char c = *f; if (!c) break; f++;
        u32 v = r32(ap); ap += 4;
        spec += c == 'i' ? 'd' : c;
        if (c == 's') snprintf(b, sizeof b, spec.c_str(), v ? gstr(v) : "(null)");
        else snprintf(b, sizeof b, spec.c_str(), v);
        o += b;
    }
    return o;
}
U(wsprintfA, -1) { std::string s = gformat(gstr(a[1]), a.sp + 8); gstrcpy(a[0], s, 1025); return s.size(); }
U(wvsprintfA, 3) { std::string s = gformat(gstr(a[1]), a[2]); gstrcpy(a[0], s, 1025); return s.size(); }


bool user_client_rect(u32 h, int& x, int& y, int& w, int& hh) { Win* q = W(h); if (!q) return false; x = q->x; y = q->y; w = q->w; hh = q->h; return true; }
u32 user_send(u32 h, u32 m, u32 wp, u32 lp) { return send(h, m, wp, lp); }
}

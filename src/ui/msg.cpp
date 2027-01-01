// Message queues, cross-thread sends, timers, hooks and input routing.
#include "uiint.h"

namespace ui {

u8 g_toggle[256];
u32 g_cursor = 0;

struct Sent { u32 h, m, wp, lp, res = 0; bool done = false, notify = false; Thread* from; u32 cb = 0, cbdata = 0; };
struct Raw { u32 m, wp, lp; int x, y, ch; u32 time; };
struct TQ {
    std::deque<std::shared_ptr<Sent>> sent;
    std::deque<Raw> raw;
    std::deque<std::function<void()>> cbs;
    int insend = 0;
    bool pumped = false;
    u32 lasttime = 0; int lx = 0, ly = 0;
    u32 wake = 0;
};
static std::map<Thread*, TQ> tqs;
static TQ& Q(Thread* t = cur) { return tqs[t]; }

struct Timer { u32 h, id, ms, proc, due; Thread* t; bool sys; };
static std::vector<Timer> timers;
static u32 tnext = 0x7f00;

struct Hook { u32 id; int type; u32 proc, tid; bool dead; };
static std::vector<Hook> hooks;
static u32 hnext = 0x6000;
struct HookFrame { Thread* t; u32 id; int type; };
static std::vector<HookFrame> hstack;

// ---------- hooks ----------
static bool hook_ok(const Hook& k, int type) { return !k.dead && k.type == type && (!k.tid || (cur && k.tid == cur->id)); }
bool has_hook(int type) { for (auto& k : hooks) if (hook_ok(k, type)) return true; return false; }
static u32 run_hook(int from, int type, int code, u32 wp, u32 lp) {
    for (int i = std::min<int>(from, hooks.size() - 1); i >= 0; i--) {
        if (!hook_ok(hooks[i], type)) continue;
        u32 id = hooks[i].id, proc = hooks[i].proc;
        hstack.push_back({cur, id, type});
        u32 r = guest_call(proc, {(u32)code, wp, lp});
        for (int j = hstack.size() - 1; j >= 0; j--) if (hstack[j].t == cur) { hstack.erase(hstack.begin() + j); break; }
        return r;
    }
    return 0;
}
u32 hook(int type, int code, u32 wp, u32 lp) { return hooks.empty() ? 0 : run_hook(hooks.size() - 1, type, code, wp, lp); }
U(SetWindowsHookExA, 4) {
    if (!a[1]) return 0;
    hooks.push_back({++hnext, a.i(0), a[1], a[3], false});
    TRACE("ui: hook type %d proc %x tid %x", a.i(0), a[1], a[3]);
    return hnext;
}
U(UnhookWindowsHookEx, 1) {
    for (auto& k : hooks) if (k.id == a[0] && !k.dead) {
        k.dead = true;
        if (hstack.empty()) std::erase_if(hooks, [](const Hook& x) { return x.dead; });
        return 1;
    }
    return 0;
}
U(CallNextHookEx, 4) {
    for (int j = hstack.size() - 1; j >= 0; j--) if (hstack[j].t == cur) {
        for (int i = 0; i < (int)hooks.size(); i++) if (hooks[i].id == hstack[j].id) return run_hook(i - 1, hstack[j].type, a.i(1), a[2], a[3]);
        return 0;
    }
    return 0;
}
U(SetWindowsHookA, 2) { hooks.push_back({++hnext, a.i(0), a[1], cur->id, false}); return hnext; }
U(UnhookWindowsHook, 2) { for (auto& k : hooks) if (k.type == a.i(0) && k.proc == a[1]) k.dead = true; return 1; }
U(DefHookProc, 4) { return 0; }

// ---------- sending ----------
static u32 deliver(u32 h, u32 m, u32 wp, u32 lp, bool other) {
    Win* w = W(h); if (!w) return 0;
    if (!hooks.empty() && !w->internal && has_hook(WH_CALLWNDPROC)) { GBuf b({lp, wp, m, h}); hook(WH_CALLWNDPROC, 0, other, b); }
    u32 r = callproc(w->proc, h, m, wp, lp);
    if (!hooks.empty() && !w->internal && has_hook(WH_CALLWNDPROCRET)) { GBuf b({r, lp, wp, m, h}); hook(WH_CALLWNDPROCRET, 0, other, b); }
    return r;
}
static void process_sent() {
    TQ& q = Q();
    while (!q.sent.empty()) {
        auto s = q.sent.front(); q.sent.pop_front();
        q.insend++;
        s->res = deliver(s->h, s->m, s->wp, s->lp, true);
        q.insend--;
        s->done = true;
        if (s->cb) Q(s->from).cbs.push_back([s] { guest_call(s->cb, {s->h, s->m, s->cbdata, s->res}); });
    }
    while (!q.cbs.empty()) { auto f = q.cbs.front(); q.cbs.pop_front(); f(); }
}
static bool has_sent(Thread* t) { auto it = tqs.find(t); return it != tqs.end() && (!it->second.sent.empty() || !it->second.cbs.empty()); }
static u32 send_wait(u32 h, u32 m, u32 wp, u32 lp, u32 timeout, bool* ok) {
    if (ok) *ok = true;
    if (h == 0xffff) {
        for (u32 t : std::vector<u32>(tops)) if (Win* w = W(t); w && !w->internal) {
            if (w->thr == cur) deliver(t, m, wp, lp, false); else post(t, m, wp, lp);
        }
        return 1;
    }
    Win* w = W(h); if (!w) return 0;
    if (w->thr == cur || !cur) return deliver(h, m, wp, lp, false);
    Thread* to = w->thr;
    if (to->done) return 0;
    auto s = std::make_shared<Sent>(); s->h = h; s->m = m; s->wp = wp; s->lp = lp; s->from = cur;
    Q(to).sent.push_back(s);
    Thread* me = cur; u64 start = now_us();
    for (;;) {
        process_sent();
        if (s->done) return s->res;
        u32 slice = timeout == 0xffffffff ? 2000 : timeout;
        sched_wait([&] { return s->done || has_sent(me) || to->done; }, slice);
        if (s->done) return s->res;
        if (to->done) return 0;
        if (has_sent(me)) continue;
        if (timeout != 0xffffffff) { if (ok) *ok = false; return 0; }
        // The owner is not pumping. Games written against cooperative Win9x sometimes rely on this
        // not deadlocking, so deliver on the caller's thread.
        if (now_us() - start > (Q(to).pumped ? 4000000u : 2000000u) - 100000) {
            auto& d = Q(to).sent; auto it = std::find(d.begin(), d.end(), s);
            if (it != d.end()) { d.erase(it); logf("ui: thread %x not pumping, delivering %x directly", to->id, m); return deliver(h, m, wp, lp, true); }
        }
    }
}
u32 send(u32 h, u32 m, u32 wp, u32 lp) { return send_wait(h, m, wp, lp, 0xffffffff, nullptr); }
static Thread* first_thread() {
    if (Win* w = W(g_main)) return w->thr;
    for (auto* t : threads) if (!t->done) return t;
    return nullptr;
}
void post(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); Thread* t = w ? w->thr : first_thread();
    if (!t) return;
    if (m == WM_MOUSEMOVE && !t->msgs.empty() && t->msgs.back().msg == WM_MOUSEMOVE && t->msgs.back().hwnd == h) t->msgs.pop_back();
    if (t->msgs.size() > 10000) return;
    t->msgs.push_back({h, m, wp, lp, now_ms()});
}
u32 notify_cmd(u32 h, u32 code) { Win* w = W(h); return w && w->parent ? send(w->parent, WM_COMMAND, mklong(w->id, code), h) : 0; }
u32 notify(u32 h, int code, u32 extra, std::function<void(u32)> fill, std::function<void(u32)> after, u32 to) {
    Win* w = W(h); if (!w) return 0;
    GBuf b(12 + extra + 64);
    b.set(0, h); b.set(1, w->id); b.set(2, code);
    if (fill) fill(b);
    u32 r = send(to ? to : w->parent, WM_NOTIFY, w->id, b);
    if (after) after(b);
    return r;
}

U(SendMessageA, 4) { return send(a[0], a[1], a[2], a[3]); }
U(SendMessageTimeoutA, 7) {
    bool ok; u32 r = send_wait(a[0], a[1], a[2], a[3], a[5] ? a[5] : 1, &ok);
    if (!ok) { set_last_error(1460); return 0; }
    if (a[6]) w32(a[6], r); return 1;
}
static void send_async(u32 h, u32 m, u32 wp, u32 lp, u32 cb, u32 data) {
    Win* w = W(h); if (!w) return;
    if (w->thr == cur) { u32 r = deliver(h, m, wp, lp, false); if (cb) guest_call(cb, {h, m, data, r}); return; }
    auto s = std::make_shared<Sent>(); s->h = h; s->m = m; s->wp = wp; s->lp = lp; s->from = cur; s->cb = cb; s->cbdata = data; s->notify = true;
    Q(w->thr).sent.push_back(s);
}
U(SendNotifyMessageA, 4) {
    if (a[0] == 0xffff) { for (u32 t : std::vector<u32>(tops)) if (W(t) && !W(t)->internal) send_async(t, a[1], a[2], a[3], 0, 0); return 1; }
    if (!W(a[0])) return 0; send_async(a[0], a[1], a[2], a[3], 0, 0); return 1;
}
U(SendMessageCallbackA, 6) { if (!W(a[0])) return 0; send_async(a[0], a[1], a[2], a[3], a[4], a[5]); return 1; }
U(InSendMessage, 0) { return Q().insend > 0; }
U(InSendMessageEx, 1) { return Q().insend > 0; }
U(ReplyMessage, 1) { return 0; }
U(PostMessageA, 4) {
    if (a[0] == 0xffff) { for (u32 t : tops) if (W(t) && !W(t)->internal) post(t, a[1], a[2], a[3]); return 1; }
    if (!a[0]) { cur->msgs.push_back({0, a[1], a[2], a[3], now_ms()}); return 1; }
    if (!W(a[0])) { set_last_error(1400); return 0; }
    post(a[0], a[1], a[2], a[3]); return 1;
}
U(PostThreadMessageA, 4) {
    for (auto* t : threads) if (t->id == a[0] && !t->done) { t->msgs.push_back({0, a[1], a[2], a[3], now_ms()}); return 1; }
    set_last_error(1444); return 0;
}
U(PostQuitMessage, 1) { cur->msgs.push_back({0, WM_QUIT, a[0], 0, now_ms()}); return 0; }
u32 reg_message(const std::string& n) {
    static std::map<std::string, u32> m; static u32 next = 0xc000;
    std::string k = lower(n); auto it = m.find(k);
    return it != m.end() ? it->second : (m[k] = next++);
}
U(RegisterWindowMessageA, 1) { return a[0] ? reg_message(S(a[0])) : 0; }
U(RegisterClipboardFormatA, 1) { return a[0] ? reg_message(S(a[0])) : 0; }

// ---------- timers ----------
u32 set_timer(u32 h, u32 id, u32 ms, u32 proc, bool sys) {
    ms = std::clamp<u32>(ms, 10, 0x7fffffff);
    Win* w = W(h);
    if (h && !w) return 0;
    if (h || id) for (auto& t : timers) if (t.h == h && t.id == id && t.sys == sys && (h || t.t == cur)) {
        t.ms = ms; t.proc = proc; t.due = now_ms() + ms; return id ? id : 1;
    }
    if (!h) id = ++tnext;
    timers.push_back({h, id, ms, proc, now_ms() + ms, w ? w->thr : cur, sys});
    return id ? id : 1;
}
bool kill_timer(u32 h, u32 id, bool sys) {
    return std::erase_if(timers, [&](const Timer& t) { return t.h == h && t.id == id && t.sys == sys && (h || t.t == cur); }) > 0;
}
void drop_window_msgs(u32 h) {
    std::erase_if(timers, [&](const Timer& t) { return t.h == h; });
    for (auto* t : threads) std::erase_if(t->msgs, [&](const Msg& m) { return m.hwnd == h; });
}
U(SetTimer, 4) { return set_timer(a[0], a[1], a[2], a[3]); }
U(KillTimer, 2) { return kill_timer(a[0], a[1]); }
U(SetSystemTimer, 4) { return set_timer(a[0], a[1], a[2], a[3], true); }
U(KillSystemTimer, 2) { return kill_timer(a[0], a[1], true); }

// ---------- input ----------
u32 mouse_keys() { return (g_keys[1] ? 1 : 0) | (g_keys[2] ? 2 : 0) | (g_keys[16] ? 4 : 0) | (g_keys[17] ? 8 : 0) | (g_keys[4] ? 16 : 0); }
static Thread* input_thread() {
    for (u32 h : {g_capture, g_focus, g_active, g_main}) if (Win* w = W(h)) return w->thr;
    for (u32 t : tops) if (Win* w = W(t); w && w->vis()) return w->thr;
    return first_thread();
}
static u32 flat_target() {
    if (Win* w = W(g_main)) {
        if (w->vis() || !W(g_active)) return g_main;
    }
    return W(g_active) ? g_active : g_main;
}
u32 window_in(u32 top, int x, int y);  // user.cpp
// Some fullscreen games (Worms World Party) disable the main window and run self-drawn modal
// dialogs over it. Returns the topmost such dialog, which then owns all input.
static u32 excl_dialog() {
    if (!g_excl || g_ui) return 0;
    Win* w = W(g_main); if (!w || w->enabled()) return 0;
    u32 any = 0;
    for (u32 t : tops) if (Win* d = W(t); d && d->dlg && d->vis() && !d->destroying) {
        Win* o = W(d->owner);
        for (int i = 0; o && o->hwnd != g_main && i < 16; i++) o = W(o->owner);
        if (!o) continue;
        if (d->enabled()) return t;
        if (!any) any = t;
    }
    return any;
}
static bool routed() {
    if (g_ui) return true;
    if (g_excl) {
        // Some fullscreen games (Road Rash) build their menus from child windows.
        Win* w = W(g_main);
        if (excl_dialog()) return true;
        if (!w || !w->vis() || w->kids.empty() || w->wr.l || w->wr.t) return false;
        for (u32 k : w->kids) if (Win* c = W(k); c && c->vis() && !c->wr.empty() && c->kind == K_USER && !c->dlg) return true;
        return false;
    }
    // Before any display mode: route properly when there are several windows or children.
    int n = 0;
    for (u32 t : tops) if (Win* w = W(t); w && w->vis() && !w->wr.empty()) { n++; if (!w->kids.empty() || w->dlg) return true; }
    return n > 1 || (n == 1 && W(g_active) && g_active != g_main);
}
static void queue_raw(u32 m, u32 wp, u32 lp, int ch = 0) {
    Thread* t = input_thread(); if (!t) return;
    auto& r = Q(t).raw;
    if (m == WM_MOUSEMOVE && !r.empty() && r.back().m == WM_MOUSEMOVE) r.pop_back();
    if (r.size() > 2000) r.pop_front();
    r.push_back({m, wp, lp, g_mx, g_my, ch, now_ms()});
}
static std::map<u32, int> pending_char;
static std::deque<std::pair<u32, int>> charq;  // (vk, ch) in arrival order

static u32 held_lp[256];
// kidsafe=1: swallow shortcuts that quit without asking or open system menus.
static bool kid_blocked(int vk, bool down) {
    static int on = -1;
    if (on < 0) on = g_game.num_opt("kidsafe", 0);
    if (!on || !down) return false;
    if (vk == VK_MENU || vk == 0xa4 || vk == 0xa5 || vk == VK_F10 || vk == VK_F1 || vk == 0x5b || vk == 0x5c || vk == 0x5d) return true;
    return vk == 'Q' && keydown(VK_CONTROL);
}
void input_event(const HostEvent& e) {
    switch (e.type) {
    case HostEvent::Key: {
        int vk = e.vk & 255;
        if (kid_blocked(vk, e.down)) break;
        bool was = g_keys[vk] & 0x80;
        g_keys[vk] = e.down ? 0x80 : 0;
        if (vk >= 0xa0 && vk <= 0xa5) g_keys[0x10 + (vk - 0xa0) / 2] = g_keys[vk & ~1] | g_keys[vk | 1], vk = 0x10 + (vk - 0xa0) / 2;
        if (e.down && !was && (vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL || vk == VK_INSERT)) g_toggle[vk] ^= 1;
        if (!e.repeat || !was) { g_dik[e.dik & 255] = e.down ? 0x80 : 0; dinput_key(e.dik & 255, e.down); }
        u32 lp = 1 | ((e.dik & 0x7f) << 16) | ((e.dik & 0x80) ? 1 << 24 : 0);
        if (was) lp |= 1 << 30;
        if (!e.down) lp |= 3u << 30;
        int ch = e.ch;
        if (e.down) {
            pending_char[vk] = ch;
            if (g_ui) {
                if (keydown(VK_CONTROL) && vk >= 'A' && vk <= 'Z') ch = vk - 'A' + 1;
                else if (ch >= 32 && ch < 127) { int c2 = vk_to_char(vk, keydown(VK_SHIFT), false, g_toggle[VK_CAPITAL]); if (c2 && tolower(c2) == tolower(ch)) ch = c2; else if (c2 && keydown(VK_SHIFT) && c2 != ch && vk_to_char(vk, false, false, false) == ch) ch = c2; }
            }
        }
        u32 m = e.down ? WM_KEYDOWN : WM_KEYUP;
        held_lp[vk] = lp & 0x1ff0001;
        if (g_ui && !keydown(VK_CONTROL) && (keydown(VK_MENU) || vk == VK_MENU || vk == VK_F10)) {
            m = e.down ? WM_SYSKEYDOWN : WM_SYSKEYUP; if (keydown(VK_MENU)) lp |= 1 << 29;
        }
        queue_raw(m, vk, lp, e.down ? ch : 0);
        break;
    }
    case HostEvent::MouseMove:
        g_mx = std::clamp((int)(e.x * g_screen_w), 0, g_screen_w - 1);
        g_my = std::clamp((int)(e.y * g_screen_h), 0, g_screen_h - 1);
        dinput_mouse((int)e.dx, (int)e.dy, -1, false);
        queue_raw(WM_MOUSEMOVE, mouse_keys(), mklong(g_mx, g_my));
        break;
    case HostEvent::MouseButton: {
        static const int vk[] = {1, 2, 4}; static const u32 msg[] = {0x201, 0x204, 0x207};
        int b = std::clamp(e.button, 0, 2);
        g_keys[vk[b]] = e.down ? 0x80 : 0;
        dinput_mouse(0, 0, b, e.down);
        queue_raw(msg[b] + (e.down ? 0 : 1), mouse_keys(), mklong(g_mx, g_my));
        break;
    }
    case HostEvent::Wheel: queue_raw(WM_MOUSEWHEEL, mouse_keys() | ((u32)(s32)(e.dy * 120) << 16), mklong(g_mx, g_my)); break;
    case HostEvent::Quit: quit(0);
    case HostEvent::Focus:
        if (!e.down) {
            // Games that track keys through messages would otherwise see them stuck down.
            if (g_ui) {
                static const int mb[] = {1, 2, 4}; static const u32 up[] = {0x202, 0x205, 0x208};
                for (int i = 8; i < 256; i++) if ((g_keys[i] & 0x80) && held_lp[i]) queue_raw(WM_KEYUP, i, held_lp[i] | 3u << 30);
                for (int b = 0; b < 3; b++) if (g_keys[mb[b]] & 0x80) queue_raw(up[b], 0, mklong(g_mx, g_my));
            }
            for (int i = 0; i < 256; i++) { if (g_dik[i]) dinput_key(i, false); g_dik[i] = g_keys[i] = 0; }
        }
        break;
    }
}

static bool is_key(u32 m) { return m >= WM_KEYDOWN && m <= WM_SYSDEADCHAR; }
static bool is_down(u32 m) { return m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN; }

// Turn one raw input event into a window message. Returns false when the event is swallowed.
static bool route(const Raw& r, Msg& m) {
    m = {0, r.m, r.wp, r.lp, r.time};
    bool rt = routed();
    u32 dlg = excl_dialog();
    if (is_key(r.m)) {
        m.hwnd = rt ? (W(g_focus) ? g_focus : W(g_active) ? g_active : g_main) : flat_target();
        if (dlg && toplevel(m.hwnd) == g_main) m.hwnd = dlg;
        if (has_hook(WH_KEYBOARD) && hook(WH_KEYBOARD, HC_ACTION, r.wp, r.lp)) return false;
        if (r.m == WM_KEYDOWN || r.m == WM_SYSKEYDOWN) { charq.push_back({r.wp, r.ch}); if (charq.size() > 32) charq.pop_front(); }
        return true;
    }
    if (!rt) {
        m.hwnd = W(g_capture) && !g_excl ? g_capture : flat_target();
        // Windows hit-tests before every mouse message. Some games (Motocross Madness) track the
        // hovered control there. The answer is ignored so fullscreen input stays in the client area.
        if (Win* w = W(m.hwnd); w && w->thr == cur && !W(g_capture) && r.m != WM_MOUSEWHEEL) {
            send(m.hwnd, WM_NCHITTEST, 0, r.lp);
            if (!W(m.hwnd)) m.hwnd = flat_target();
        }
        if (has_hook(WH_MOUSE)) { GBuf b({(u32)r.x, (u32)r.y, m.hwnd, HTCLIENT, 0}); if (hook(WH_MOUSE, HC_ACTION, r.m, b)) return false; }
        return true;
    }
    if (r.m == WM_MOUSEWHEEL) { m.hwnd = W(g_focus) ? g_focus : window_at(r.x, r.y, true); return m.hwnd != 0; }
    u32 h; int hit = HTCLIENT;
    bool cap = W(g_capture) != nullptr;
    if (cap) h = g_capture;
    else {
        h = dlg ? window_in(dlg, r.x, r.y) : window_at(r.x, r.y, true);
        if (!h && !g_ui) { m.hwnd = flat_target(); return true; }
        if (!h) return false;
        hit = send(h, WM_NCHITTEST, 0, r.lp);
        if (!W(h) || hit == HTNOWHERE) return false;
    }
    if (has_hook(WH_MOUSE)) { GBuf b({(u32)r.x, (u32)r.y, h, (u32)hit, 0}); if (hook(WH_MOUSE, HC_ACTION, r.m, b)) return false; }
    if (!W(h)) return false;
    m.hwnd = h;
    Win* w = W(h);
    static u32 lt, lh, lm; static int lx, ly;
    u32 msg = r.m;
    if (is_down(msg)) {
        bool dbl = lh == h && lm == msg && r.time - lt <= 500 && abs(r.x - lx) <= 4 && abs(r.y - ly) <= 4;
        if (dbl && (hit != HTCLIENT || (w->cls->style & CS_DBLCLKS))) { msg += 2; lt = 0; lh = 0; }
        else { lt = r.time; lh = h; lm = msg; lx = r.x; ly = r.y; }
    }
    if (!cap) {
        if (is_down(r.m)) {
            for (Win* c = w; c && c->child() && !(c->exstyle & WS_EX_NOPARENTNOTIFY); c = W(c->parent)) {
                int px, py; client_org(c->parent, px, py);
                send(c->parent, WM_PARENTNOTIFY, r.m, mklong(r.x - px, r.y - py));
            }
            if (!W(h)) return false;
            u32 t = toplevel(h);
            if (t != g_active && !W(t)->internal) {
                u32 ma = send(h, WM_MOUSEACTIVATE, t, mklong(hit, msg));
                if (ma == MA_ACTIVATE || ma == MA_ACTIVATEANDEAT || ma == 0) set_active(t);
                if (ma == MA_ACTIVATEANDEAT || ma == MA_NOACTIVATEANDEAT) return false;
            }
        }
        if (!W(h)) return false;
        if (g_ui) send(h, WM_SETCURSOR, h, mklong(hit, msg));
        if (!W(h)) return false;
    }
    if (hit != HTCLIENT) { m.msg = msg - WM_MOUSEMOVE + WM_NCMOUSEMOVE; m.wp = hit; m.lp = r.lp; return true; }
    int x, y; client_org(h, x, y);
    m.msg = msg; m.lp = mklong(r.x - x, r.y - y);
    return true;
}

// ---------- retrieval ----------
static bool match(const Msg& m, u32 hwnd, u32 lo, u32 hi) {
    if (m.msg == WM_QUIT) return true;
    if ((lo || hi) && (m.msg < lo || m.msg > hi)) return false;
    if (!hwnd) return true;
    if (hwnd == 0xffffffff) return m.hwnd == 0;
    return m.hwnd == hwnd || is_child(hwnd, m.hwnd);
}
static bool inrange(u32 m, u32 lo, u32 hi) { return (!lo && !hi) || (m >= lo && m <= hi); }
static bool raw_match(const Raw& r, u32 lo, u32 hi) {
    if (!lo && !hi) return true;
    if (inrange(r.m, lo, hi)) return true;
    return !is_key(r.m) && inrange(r.m - WM_MOUSEMOVE + WM_NCMOUSEMOVE, lo, hi);
}
static bool due(const Timer& t, u32 now) { return (s32)(now - t.due) >= 0; }

// Side-effect free check, safe inside a scheduler predicate.
static u32 avail(Thread* t) {
    u32 s = 0;
    auto it = tqs.find(t);
    if (it != tqs.end()) {
        if (!it->second.sent.empty() || !it->second.cbs.empty()) s |= QS_SENDMESSAGE;
        for (auto& r : it->second.raw) { s |= is_key(r.m) ? QS_KEY : r.m == WM_MOUSEMOVE ? QS_MOUSEMOVE : QS_MOUSEBUTTON; if ((s & 7) == 7) break; }
    }
    if (!t->msgs.empty()) s |= QS_POSTMESSAGE | QS_ALLPOSTMESSAGE;
    u32 now = now_ms();
    for (auto& tm : timers) if (tm.t == t && due(tm, now)) { s |= QS_TIMER; break; }
    if (next_paint(t, 0)) s |= QS_PAINT;
    return s;
}
static bool any_for(Thread* t, u32 hwnd, u32 lo, u32 hi) {
    if (has_sent(t)) return true;
    for (auto& m : t->msgs) if (match(m, hwnd, lo, hi)) return true;
    for (auto& r : Q(t).raw) if (raw_match(r, lo, hi)) return true;
    if (inrange(WM_PAINT, lo, hi) && hwnd != 0xffffffff && next_paint(t, hwnd)) return true;
    u32 now = now_ms();
    for (auto& tm : timers) if (tm.t == t && due(tm, now) && match({tm.h, tm.sys ? WM_SYSTIMER : WM_TIMER, 0, 0, 0}, hwnd, lo, hi)) return true;
    return false;
}

static u32 taken_paint;  // window whose WM_PAINT was removed but not yet dispatched
bool peek_msg(Msg& m, u32 hwnd, u32 lo, u32 hi, bool rm) {
    sync_process();
    TQ& q = Q(); q.pumped = true;
    if (has_sent(cur)) process_sent();
    auto& d = cur->msgs;
    bool got = false; int px = g_mx, py = g_my;
    // Keep WM_QUIT behind other posted messages.
    auto qi = d.end();
    for (auto it = d.begin(); it != d.end(); ++it) {
        if (it->msg == WM_QUIT) { if (qi == d.end()) qi = it; continue; }
        if (!match(*it, hwnd, lo, hi)) continue;
        m = *it; if (rm) d.erase(it); got = true; break;
    }
    if (!got) {
        for (size_t i = 0; i < q.raw.size();) {
            if (!raw_match(q.raw[i], lo, hi)) { i++; continue; }
            Raw r = q.raw[i]; q.raw.erase(q.raw.begin() + i);
            Msg o;
            if (!route(r, o)) continue;
            if (!rm || !match(o, hwnd, lo, hi)) {
                // Park the translated message so a later retrieval sees the same thing.
                if (rm) { d.push_back(o); continue; }
                d.push_back(o);
            }
            m = o; px = r.x; py = r.y; got = true; break;
        }
    }
    if (!got) for (auto it = d.begin(); it != d.end(); ++it) if (it->msg == WM_QUIT) { m = *it; if (rm) d.erase(it); got = true; break; }
    if (!got && inrange(WM_PAINT, lo, hi) && hwnd != 0xffffffff) {
        if (u32 h = next_paint(cur, hwnd)) {
            m = {h, WM_PAINT, 0, 0, now_ms()}; got = true;
            if (rm) { Win* w = W(h); w->paint = false; w->queued = true; taken_paint = h; }
        }
    }
    if (!got) {
        u32 now = now_ms();
        for (auto& t : timers) {
            if (t.t != cur || !due(t, now)) continue;
            Msg o{t.h, t.sys ? WM_SYSTIMER : WM_TIMER, t.id, t.proc, now};
            if (!match(o, hwnd, lo, hi)) continue;
            if (rm) t.due = now + t.ms;
            m = o; got = true; break;
        }
    }
    if (!got) return false;
    q.lasttime = m.time; q.lx = px; q.ly = py;
    if (has_hook(WH_GETMESSAGE)) {
        GBuf b(28); put_msg(b, m);
        hook(WH_GETMESSAGE, HC_ACTION, rm, b);
        m = get_msg_at(b);
    }
    return true;
}
void wait_msg(u32 timeout) {
    Thread* t = cur;
    if (g_ui) ui_present();
    sched_wait([t] { return avail(t) != 0; }, timeout);
}
bool get_msg(Msg& m, u32 hwnd, u32 lo, u32 hi) {
    Thread* t = cur;
    // Windows keeps WM_PAINT pending until the window is validated. Apps that peek with PM_REMOVE and
    // then fetch the same paint with GetMessage (Director) would otherwise block forever.
    if (taken_paint && inrange(WM_PAINT, lo, hi) && hwnd != 0xffffffff && !any_for(t, hwnd, lo, hi)) {
        Win* w = W(taken_paint);
        if (w && w->queued && !w->painting && w->thr == t && match({taken_paint, WM_PAINT, 0, 0, 0}, hwnd, lo, hi)) { w->paint = true; w->queued = false; }
        taken_paint = 0;
    }
    while (!peek_msg(m, hwnd, lo, hi, true)) {
        if (g_ui) ui_present();
        sched_wait([=] { return any_for(t, hwnd, lo, hi); }, 0xffffffff);
    }
    return m.msg != WM_QUIT;
}
void put_msg(u32 p, const Msg& m) {
    TQ& q = Q();
    u32 v[] = {m.hwnd, m.msg, m.wp, m.lp, m.time, (u32)q.lx, (u32)q.ly}; memcpy(gptr(p), v, 28);
}
Msg get_msg_at(u32 p) { return {r32(p), r32(p + 4), r32(p + 8), r32(p + 12), r32(p + 16)}; }
bool msg_filter(Msg& m, int code) {
    if (!has_hook(WH_MSGFILTER) && !has_hook(WH_SYSMSGFILTER)) return false;
    GBuf b(28); put_msg(b, m);
    if (hook(WH_SYSMSGFILTER, code, 0, b) || hook(WH_MSGFILTER, code, 0, b)) return true;
    m = get_msg_at(b); return false;
}
U(CallMsgFilterA, 2) { Msg m = get_msg_at(a[0]); bool r = msg_filter(m, a.i(1)); put_msg(a[0], m); return r; }

static bool translate_(const Msg& m) {
    if (m.msg != WM_KEYDOWN && m.msg != WM_SYSKEYDOWN) return m.msg == WM_KEYUP || m.msg == WM_SYSKEYUP;
    int ch = -1;
    for (auto it = charq.begin(); it != charq.end(); ++it) if (it->first == m.wp) { ch = it->second; charq.erase(charq.begin(), it + 1); break; }
    if (ch < 0) ch = pending_char.count(m.wp) ? pending_char[m.wp] : vk_to_char(m.wp, keydown(VK_SHIFT), keydown(VK_CONTROL), g_toggle[VK_CAPITAL]);
    if (ch) cur->msgs.push_front({m.hwnd, m.msg == WM_KEYDOWN ? WM_CHAR : WM_SYSCHAR, (u32)ch, m.lp, now_ms()});
    return true;
}
void translate(const Msg& m) { translate_(m); }
u32 dispatch(const Msg& m) {
    if ((m.msg == WM_TIMER || m.msg == WM_SYSTIMER) && m.lp) {
        bool known = false; for (auto& t : timers) if (t.proc == m.lp) known = true;
        if (!known && m.msg == WM_TIMER) { /* apps may post WM_TIMER themselves */ }
        return guest_call(m.lp, {m.hwnd, m.msg, m.wp, now_ms()});
    }
    if (m.msg == WM_PAINT && g_ui && W(m.hwnd)) { paint_window(m.hwnd, m.wp, m.lp); return 0; }
    return deliver(m.hwnd, m.msg, m.wp, m.lp, false);
}

U(PeekMessageA, 5) {
    Msg m; if (peek_msg(m, a[1], a[2], a[3], a[4] & 1)) { put_msg(a[0], m); return 1; }
    if (g_ui) { static u32 l; if (now_ms() - l > 15) { l = now_ms(); ui_present(); } }
    spin_check(400000);
    static u32 n; if ((++n & 15) == 0) sched_yield();
    return 0;
}
U(GetMessageA, 4) { Msg m; bool r = get_msg(m, a[1], a[2], a[3]); put_msg(a[0], m); return r; }
U(WaitMessage, 0) { process_sent(); wait_msg(); return 1; }
U(TranslateMessage, 1) { return translate_(get_msg_at(a[0])); }
U(DispatchMessageA, 1) { return dispatch(get_msg_at(a[0])); }
U(GetMessageTime, 0) { return Q().lasttime; }
U(GetMessagePos, 0) { return mklong(Q().lx, Q().ly); }
U(GetMessageExtraInfo, 0) { return 0; }
U(SetMessageExtraInfo, 1) { return 0; }
U(SetMessageQueue, 1) { return 1; }
U(GetInputState, 0) { return (avail(cur) & (QS_KEY | QS_MOUSEBUTTON)) != 0; }
U(GetQueueStatus, 1) { u32 s = avail(cur) & a[0]; return s | s << 16; }

static std::vector<std::pair<Thread*, u32>> waiters;
static u32 msgwait(u32 n, u32 hs, u32 ms, u32 mask, bool all) {
    Thread* me = cur; TQ& q = Q(); q.pumped = true;
    auto kwait = [&](u32 cnt, u32 p, bool al, u32 t) { return callapi("kernel32.dll", "WaitForMultipleObjects", {cnt, p, al, t}, 0xffffffff); };
    if (n && !all) { u32 r = kwait(n, hs, false, 0); if (r != 0x102) return r; }
    if (avail(me) & mask) return n;
    if (!n) return sched_wait([=] { return (avail(me) & mask) != 0; }, ms) ? 0 : 0x102;
    if (!ms) return all ? kwait(n, hs, true, 0) : 0x102;
    if (!q.wake) q.wake = callapi("kernel32.dll", "CreateEventA", {0, 1, 0, 0});
    callapi("kernel32.dll", "ResetEvent", {q.wake});
    GBuf b(4 * (n + 1)); memcpy(gptr(b), gptr(hs), 4 * n); b.set(n, q.wake);
    waiters.push_back({me, mask});
    u32 r = kwait(n + 1, b, all, ms);
    for (size_t i = 0; i < waiters.size(); i++) if (waiters[i].first == me) { waiters.erase(waiters.begin() + i); break; }
    return r;
}
U(MsgWaitForMultipleObjects, 5) { return msgwait(a[0], a[1], a[3], a[4], a[2]); }
U(MsgWaitForMultipleObjectsEx, 5) { return msgwait(a[0], a[1], a[2], a[3], a[4] & 1); }

void reset_msg() {
    timers.clear(); hooks.clear(); hstack.clear(); tqs.clear(); waiters.clear(); charq.clear();
    for (auto* t : threads) if (t->done) t->msgs.clear();
}
void init_msg() {
    on_tick([] {
        for (auto& [t, mask] : waiters) if (avail(t) & mask) event_set(Q(t).wake);
    });
}

// ---------- keyboard state ----------
U(GetAsyncKeyState, 1) { static u32 n; if ((++n & 255) == 0) sched_yield(); return (g_keys[a[0] & 255] & 0x80) ? 0x8000 : 0; }
U(GetKeyState, 1) { int k = a[0] & 255; return ((g_keys[k] & 0x80) ? 0xff80 : 0) | g_toggle[k]; }
U(GetKeyboardState, 1) { for (int i = 0; i < 256; i++) w8(a[0] + i, (g_keys[i] & 0x80) | g_toggle[i]); return 1; }
U(SetKeyboardState, 1) {
    for (int i = 0; i < 256; i++) { u8 v = r8(a[0] + i); g_keys[i] = v & 0x80; g_toggle[i] = v & 1; }
    return 1;
}
static void synth_key(int vk, int sc, bool up) {
    HostEvent e{HostEvent::Key}; e.vk = vk; e.dik = sc ? sc : vk_to_scan(vk); e.down = !up;
    e.ch = vk_to_char(vk, keydown(VK_SHIFT), keydown(VK_CONTROL), g_toggle[VK_CAPITAL]);
    input_event(e);
}
U(keybd_event, 4) { synth_key(a[0] & 255, a[1] & 255, a[2] & 2); return 0; }
static void synth_mouse(u32 f, int dx, int dy, int data) {
    HostEvent e{HostEvent::MouseMove};
    if (f & 1) {
        if (f & 0x8000) { e.x = dx / 65535.f; e.y = dy / 65535.f; }
        else { e.x = (g_mx + dx + .5f) / g_screen_w; e.y = (g_my + dy + .5f) / g_screen_h; e.dx = dx; e.dy = dy; }
        input_event(e);
    }
    static const u32 fl[] = {2, 4, 8, 16, 32, 64};
    for (int i = 0; i < 6; i++) if (f & fl[i]) { HostEvent b{HostEvent::MouseButton}; b.button = i / 2; b.down = !(i & 1); input_event(b); }
    if (f & 0x800) { HostEvent b{HostEvent::Wheel}; b.dy = data / 120.f; input_event(b); }
}
U(mouse_event, 5) { synth_mouse(a[0], a.i(1), a.i(2), a.i(3)); return 0; }
U(SendInput, 3) {
    for (u32 i = 0; i < a[0]; i++) {
        u32 p = a[1] + i * a[2];
        if (r32(p) == 0) synth_mouse(r32(p + 16), r32(p + 4), r32(p + 8), r32(p + 12));
        else if (r32(p) == 1) synth_key(r16(p + 4), r16(p + 6), r32(p + 8) & 2);
    }
    return a[0];
}
U(RegisterHotKey, 4) { return 1; }
U(UnregisterHotKey, 2) { return 1; }
U(BlockInput, 1) { return 1; }
U(GetDoubleClickTime, 0) { return 500; }
U(SetDoubleClickTime, 1) { return 1; }
U(SwapMouseButton, 1) { return 0; }
U(DragDetect, 3) { return 0; }
U(TrackMouseEvent, 1) {
    u32 p = a[0], f = r32(p + 4), h = r32(p + 8);
    if (f & 0x40000000) { w32(p + 4, 0); return 1; }
    (void)h; return 1;
}

}  // namespace ui

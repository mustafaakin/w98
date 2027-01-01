// Win16 USER: hooks. Each hook type keeps its own chain of 16-bit procedures behind one 32-bit hook.
#include "user16.h"

namespace u16w {
namespace {
struct Hk { u32 id; int type; u32 proc; bool dead; };
std::vector<Hk> hooks;
u32 hnext = 0x100;
std::map<int, u32> installed;
struct Run { Thread* t; int type; u32 id; };
std::vector<Run> runs;

Hk* find(u32 id) { for (auto& k : hooks) if (k.id == id) return &k; return nullptr; }
void sweep() { if (runs.empty()) std::erase_if(hooks, [](const Hk& k) { return k.dead; }); }

// Run the newest live hook of this type older than `before` (0 = from the top).
u32 chain(int type, u32 before, int code, u32 wp, u32 lp, bool* ran = nullptr) {
    for (int i = (int)hooks.size() - 1; i >= 0; i--) {
        Hk k = hooks[i];
        if (k.dead || k.type != type || (before && k.id >= before)) continue;
        if (ran) *ran = true;
        runs.push_back({cur, type, k.id});
        u32 r = call16(k.proc, "wwl", {(u32)code & 0xffff, wp & 0xffff, lp});
        for (auto it = runs.end(); it != runs.begin();) if ((--it)->t == cur) { runs.erase(it); break; }
        // Callers often leave garbage in DX; only the low word is meaningful.
        return type == WH_JOURNALPLAYBACK ? r : r & 0xffff;
    }
    return 0;
}
bool any(int type) { for (auto& k : hooks) if (!k.dead && k.type == type) return true; return false; }

u32 mouse16(Frame& f, u32 s) {
    Tmp16 t = f.alloc(12);
    l2i(t.lin, s, 2); w16(t.lin + 4, to16(r32(s + 8))); w16(t.lin + 6, r32(s + 12)); w32(t.lin + 8, r32(s + 16));
    return t.seg;
}
u32 enter(int type, int code, u32 wp, u32 lp) {
    if (!any(type)) return ua("CallNextHookEx", {0, (u32)code, wp, lp});
    Frame f;
    switch (type) {
    case -1: case WH_SYSMSGFILTER: case WH_GETMESSAGE: {
        Tmp16 t = f.alloc(20); msg_to16(t.lin, lp);
        u8 orig[18]; memcpy(orig, gptr(t.lin), 18);
        u32 r = chain(type, 0, code, wp, t.seg);
        if (type == WH_GETMESSAGE && memcmp(orig, gptr(t.lin), 18)) msg_to32(lp, t.lin);
        return r;
    }
    case WH_CALLWNDPROC:
        return to_16(r32(lp + 12), r32(lp + 8), r32(lp + 4), r32(lp), [&](u32 h, u32 m, u32 w, u32 l) {
            Tmp16 t = f.alloc(12); w32(t.lin, l); w16(t.lin + 4, w); w16(t.lin + 6, m); w16(t.lin + 8, to16(h));
            return chain(type, 0, code, wp, t.seg);
        });
    case WH_MOUSE: return chain(type, 0, code, wp, mouse16(f, lp));
    case WH_CBT:
        switch (code) {
        case HCBT_CREATEWND: {
            u32 cs = r32(lp), c16 = cs_to16(f, wp, cs);
            Tmp16 t = f.alloc(8); w32(t.lin, c16); w16(t.lin + 4, after16(r32(lp + 4)));
            u32 r = chain(type, 0, code, to16(wp), t.seg);
            cs_back(cs, c16); w32(lp + 4, after32(r16(t.lin + 4)));
            return r;
        }
        case HCBT_ACTIVATE: { Tmp16 t = f.alloc(4); w16(t.lin, r32(lp)); w16(t.lin + 2, to16(r32(lp + 4))); return chain(type, 0, code, to16(wp), t.seg); }
        case HCBT_CLICKSKIPPED: return chain(type, 0, code, wp, mouse16(f, lp));
        case HCBT_MOVESIZE: { Tmp16 t = f.alloc(8); l2i(t.lin, lp, 4); u32 r = chain(type, 0, code, to16(wp), t.seg); i2l(lp, t.lin, 4); return r; }
        case HCBT_SETFOCUS: return chain(type, 0, code, to16(wp), to16(lp));
        case HCBT_DESTROYWND: case HCBT_MINMAX: return chain(type, 0, code, to16(wp), lp);
        }
        return chain(type, 0, code, wp, lp);
    case WH_SHELL: return chain(type, 0, code, to16(wp), lp);
    }
    return chain(type, 0, code, wp, lp);
}

u32 add(int type, u32 proc) {
    if (type < -1 || type > (int)WH_SHELL || !lin(proc)) return 0;
    init16();
    if (!installed.count(type)) {
        static std::map<int, u32> th;  // MFC installs and removes a hook for every window
        u32& t = th[type];
        if (!t) t = thunk32("hook16", 3, [type](const Args& a) { return enter(type, a.i(0), a[1], a[2]); });
        u32 h = ua("SetWindowsHookExA", {(u32)type, t, 0, 0});
        if (!h) return 0;
        installed[type] = h;
    }
    hooks.push_back({++hnext, type, proc, false});
    TRACE("user16: hook %d proc %08x", type, proc);
    return hnext;
}
u32 del(u32 id) {
    Hk* k = find(id); if (!k || k->dead) return 0;
    k->dead = true; int type = k->type;
    if (!any(type)) { ua("UnhookWindowsHookEx", {installed[type]}); installed.erase(type); }
    sweep();
    return 1;
}
u32 next(u32 id, int code, u32 wp, u32 lp) {
    for (auto it = runs.rbegin(); it != runs.rend(); ++it) if (it->t == cur) return chain(it->type, it->id, code, wp, lp);
    if (Hk* k = find(id)) return chain(k->type, k->id, code, wp, lp);
    return 0;
}
}  // namespace

bool cwp_active() { return !hooks.empty() && any(WH_CALLWNDPROC); }
void cwp_hook16(u32 h, u32 m, u32 wp, u32 lp) {
    Frame f; Tmp16 t = f.alloc(12);
    w32(t.lin, lp); w16(t.lin + 4, wp); w16(t.lin + 6, m); w16(t.lin + 8, to16(h));
    chain(WH_CALLWNDPROC, 0, 0, 0, t.seg);
}
}  // namespace u16w

using namespace u16w;

U16(121, SetWindowsHook, "sS") { return add(a.s(0), a[1]); }
U16(291, SetWindowsHookEx, "sSww") { return add(a.s(0), a[1]); }
U16(292, UnhookWindowsHookEx, "l") { return del(a[0]); }
U16(234, UnhookWindowsHook, "sS") {
    for (auto it = hooks.rbegin(); it != hooks.rend(); ++it) if (!it->dead && it->type == a.s(0) && it->proc == a[1]) return del(it->id);
    return 0;
}
U16(293, CallNextHookEx, "lswl") { return next(a[0], a.s(1), a[2], a[3]); }
U16(235, DefHookProc, "swlp") { return next(a[3] ? r32(a[3]) : 0, a.s(0), a[1], a[2]); }
U16(123, CallMsgFilter, "Ss") {
    if (!lin(a[0])) return 0;
    return (chain(WH_SYSMSGFILTER, 0, a.s(1), 0, a[0]) || chain(-1, 0, a.s(1), 0, a[0])) ? 1 : 0;
}

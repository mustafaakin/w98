// Win16 USER: helpers, window procedure bridging, classes and window management.
#include "user16.h"
#include <array>
#include <utility>

namespace u16w {

u32 api(const char* dll, const char* name, std::initializer_list<u32> a) { return w32api(dll, name, a); }

// ---------------- scratch ----------------
// Private arena, because callbacks also arrive outside any 16-bit API call (32-bit callers, timers).
namespace {
struct Arena { u32 base = 0, used = 0; u16 sel = 0; std::map<u32, u32> live; };
std::vector<Arena> arenas;
std::unordered_map<u32, std::pair<int, u32>> blocks;  // lin -> (arena, offset) or (-1, selector)
}
static Tmp16 scratch(u32 n) {
    n = (std::max<u32>(n, 1) + 7) & ~7u;
    if (n > 0x8000) {
        u16 s = gmem_alloc(n + 16, 0x40);
        if (!s) return {0, 0};
        u32 l = lin16(mkseg(s, 0)); memset(gptr(l), 0, n);
        blocks[l] = {-1, s};
        return {l, mkseg(s, 0)};
    }
    for (int i = 0;; i++) {
        if (i == (int)arenas.size()) {
            Arena r; r.sel = gmem_alloc(0x10000, 0x40);
            if (!r.sel) return {0, 0};
            r.base = lin16(mkseg(r.sel, 0)); arenas.push_back(r);
        }
        Arena& r = arenas[i];
        if (r.used + n > 0xfff0) continue;
        u32 off = r.used; r.used += n; r.live[off] = n;
        memset(gptr(r.base + off), 0, n);
        blocks[r.base + off] = {i, off};
        return {r.base + off, mkseg(r.sel, off)};
    }
}
static void unscratch(u32 l) {
    auto it = blocks.find(l); if (it == blocks.end()) return;
    auto [i, off] = it->second; blocks.erase(it);
    if (i < 0) { gmem_free(off); return; }
    Arena& r = arenas[i]; r.live.erase(off);
    r.used = r.live.empty() ? 0 : r.live.rbegin()->first + r.live.rbegin()->second;
}
Frame::~Frame() {
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) unscratch(it->lin);
    for (u32 b : bufs) gfree(b);
}
Tmp16 Frame::alloc(u32 n) { Tmp16 t = scratch(n); if (t.lin) blocks.push_back(t); return t; }
u32 Frame::copy(u32 l, u32 n) {
    if (!okp(l)) return 0;
    Tmp16 t = alloc(n + 2); if (!t.lin) return 0;
    memcpy(gptr(t.lin), gptr(l), n); return t.seg;
}
u32 Frame::str(u32 l) {
    if (l < 0x10000) return l;
    if (!okp(l)) return 0;
    if (u32 s = seg_from_lin(l)) return s;
    if (r8(l) == 0xff) return copy(l, 3);  // resource ordinal in a control title
    return copy(l, strnlen(gstr(l), 0x7ff0));
}
u32 perm_str(const std::string& s) {
    static std::map<std::string, u32> m; static u16 sel; static u32 base, used;
    auto it = m.find(s); if (it != m.end()) return it->second;
    u32 n = std::min<u32>(s.size(), 4000) + 1;
    if (!sel || used + n > 0xfff0) { sel = gmem_alloc(0x10000, 0x40); if (!sel) return 0; base = lin16(mkseg(sel, 0)); used = 0; }
    gstrcpy(base + used, s, n);
    u32 r = mkseg(sel, used); used += (n + 1) & ~1u;
    return m[s] = r;
}

// ---------------- other 16-bit modules ----------------
u32 kern16(int ord, const char* sig, std::initializer_list<u32> a, u16 ds) {
    static std::map<int, u32> cache;
    auto it = cache.find(ord);
    u32 f = it != cache.end() ? it->second : (cache[ord] = api16_addr("KERNEL", ord));
    if (!f) return 0;
    if (!ds) return call16(f, sig, a);
    Cpu16 r = *cpu16_cur(); r.s[S_DS] = r.s[S_ES] = ds;
    u16 w[32]; int n = 0, cnt = a.size();
    for (int i = cnt - 1; i >= 0; i--) { u32 v = a.begin()[i]; w[n++] = v; if (sig[i] != 'w' && sig[i] != 's') w[n++] = v >> 16; }
    call16_regs(f, r, w, n);
    return u32(reg16(&r, EDX)) << 16 | reg16(&r, EAX);
}
// There is a single 16-bit task.
u16 task16(u32 tid) { return tid ? w16_task() : 0; }
u32 task32(u16) { Win* w = W(g_main); return w && w->thr ? w->thr->id : cur ? cur->id : 0; }

// ---------------- generic forwarding ----------------
namespace {
struct FwdE { const char* dll; Fwd f; };
std::vector<FwdE> fwds;
u32 fwd_call(int idx, const A16& a) {
    const FwdE& e = fwds[idx];
    u32 v[16]; int n = 0, i = 0;
    struct Back { u32 d, s; int n; } back[4]; int nb = 0;
    u32 tmp[8]; int nt = 0;
    for (const char* m = e.f.map; *m; m++, i++) {
        u32 x = a[i];
        switch (*m) {
        case 'h': v[n++] = to32(x); break;
        case 's': v[n++] = sx(x); break;
        case 'r': case 'i': case 'p': case 'n': {
            int cnt = *m == 'p' ? 2 : *m == 'n' ? 1 : 4;
            if (!x) { v[n++] = 0; break; }
            u32 b = tmp[nt++] = galloc(4 * cnt + 8); i2l(b, x, cnt);
            if (*m != 'i') back[nb++] = {x, b, cnt};
            v[n++] = b; break;
        }
        case 't': v[n++] = sx(x); v[n++] = sx(x >> 16); break;
        default: v[n++] = x;
        }
    }
    u32 r;
    switch (n) {
    case 0: r = api(e.dll, e.f.target, {}); break;
    case 1: r = api(e.dll, e.f.target, {v[0]}); break;
    case 2: r = api(e.dll, e.f.target, {v[0], v[1]}); break;
    case 3: r = api(e.dll, e.f.target, {v[0], v[1], v[2]}); break;
    case 4: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3]}); break;
    case 5: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3], v[4]}); break;
    case 6: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3], v[4], v[5]}); break;
    case 7: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3], v[4], v[5], v[6]}); break;
    case 8: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]}); break;
    default: r = api(e.dll, e.f.target, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]}); break;
    }
    for (int k = 0; k < nb; k++) l2i(back[k].d, back[k].s, back[k].n);
    for (int k = 0; k < nt; k++) gfree(tmp[k]);
    switch (e.f.ret) {
    case 'h': return to16(r);
    case 'l': return r;
    case 's': return rets(r);
    default: return ret16(r);
    }
}
template <int N> u32 fwd_thunk(const A16& a) { return fwd_call(N, a); }
template <int... N> constexpr auto mk_thunks(std::integer_sequence<int, N...>) { return std::array<Fn16, sizeof...(N)>{fwd_thunk<N>...}; }
constexpr auto thunks = mk_thunks(std::make_integer_sequence<int, 320>());
}
void forward(const char* mod, const char* dll, const Fwd* t, size_t n) {
    for (size_t i = 0; i < n; i++) {
        std::string sig;
        for (const char* m = t[i].map; *m; m++) switch (*m) {
            case 's': sig += 's'; break;
            case 'l': case 't': sig += 'l'; break;
            case 'r': case 'i': case 'p': case 'n': case 'P': sig += 'p'; break;
            case 'z': sig += 'z'; break;
            default: sig += 'w';
        }
        if (fwds.size() >= thunks.size()) fatal("user16: too many forwarders");
        fwds.push_back({dll, t[i]});
        api16(mod, t[i].ord, t[i].name, sig.c_str(), thunks[fwds.size() - 1]);
    }
}

// ---------------- window procedure bridging ----------------
namespace {
std::unordered_map<u32, u32> p16to32, d16to32, p32to16;
std::unordered_map<u32, u32> far16, far32;  // 32-bit proc <-> 16-bit entry
std::unordered_map<u32, Kind> prockind;
std::set<u32> seen;
u32 call_native(u32 p, u32 h, u32 m, u32 wp, u32 lp);
}

void reap() {
    for (auto it = seen.begin(); it != seen.end();) {
        if (W(*it)) { ++it; continue; }
        forget_window(*it); h16_drop(*it); it = seen.erase(it);
    }
    static u32 last;
    for (auto it = wins.upper_bound(last); it != wins.end(); ++it) { last = it->first; if (!it->second.dead) seen.insert(last); }
}

u32 call_wp(u32 p16, u32 h, u32 m, u32 wp, u32 lp) {
    if (!lin(p16)) return 0;
    return call16(p16, "wwwl", {to16(h), m & 0xffff, wp & 0xffff, lp});
}
bool is16proc(u32 p) { return p32to16.count(p) > 0; }

static u32 far_target(u32 p16) { auto it = far32.find(p16); return it == far32.end() ? 0 : it->second; }
u32 proc32(u32 p16, bool dlg) {
    if (!p16) return 0;
    if (u32 t = far_target(p16)) return t;
    auto& map = dlg ? d16to32 : p16to32;
    auto it = map.find(p16); if (it != map.end()) return it->second;
    u32 t = thunk32(dlg ? "dlgproc16" : "wndproc16", 4, [p16, dlg](const Args& a) -> u32 {
        return to_16(a[0], a[1], a[2], a[3], [p16, dlg](u32 h, u32 m, u32 wp, u32 lp) -> u32 {
            u32 r = call_wp(p16, h, m, wp, lp);
            return dlg ? r & 0xffff : r;
        });
    });
    map[p16] = t; p32to16[t] = p16;
    return t;
}
u32 proc16(u32 p) {
    if (!p) return 0;
    auto it = p32to16.find(p); if (it != p32to16.end()) return it->second;
    auto f = far16.find(p); if (f != far16.end()) return f->second;
    u32 t = thunk16("wndproc32", "wwwl", [p](const A16& a) { return call_native(p, to32(a[0]), a[1], a[2], a[3]); });
    far32[t] = p;
    return far16[p] = t;
}
Kind kind_of(u32 h) { Win* w = W(h); return w ? w->kind : K_USER; }
Kind kind_of_proc(u32 p, u32 h) {
    auto it = prockind.find(p);
    return it != prockind.end() ? it->second : kind_of(h);
}
namespace {
u32 call_native(u32 p, u32 h, u32 m, u32 wp, u32 lp) {
    return to_32(h, m, wp, lp, kind_of_proc(p, h), [p](u32 h, u32 m, u32 wp, u32 lp) { return ua("CallWindowProcA", {p, h, m, wp, lp}); });
}
}
u32 callproc16(u32 p16, u32 h, u32 m, u32 wp, u32 lp) {
    if (!p16) return 0;
    if (u32 t = far_target(p16)) return call_native(t, h, m, wp, lp);
    return call_wp(p16, h, m, wp, lp);
}

// Builtin controls created on behalf of 16-bit code need their images loaded from NE resources.
static u32 static_orig;
static u32 static_wrap(u32 h, u32 m, u32 wp, u32 lp) {
    if (m == WM_NCCREATE && okp(lp)) {
        Win* w = W(h); u32 inst = r32(lp + 4);
        u32 t = w ? w->style & SS_TYPEMASK : 0;
        if (w && inst && inst < 0x10000 && (t == SS_ICON || t == SS_BITMAP)) {
            u32 nm = r32(lp + 36);
            if (okp(nm) && r8(nm) == 0xff) nm = r16(nm + 1);
            else if (okp(nm) && !r8(nm)) nm = 0;
            w32(lp + 36, 0);
            u32 r = callproc(static_orig, h, m, wp, lp);
            w32(lp + 36, nm);
            if (nm) {
                u32 img = t == SS_ICON ? load_icon16(inst, nm, false) : load_bmp16(inst, nm);
                if (!img && t == SS_ICON) img = load_icon16(inst, nm, true);
                if (img) callproc(static_orig, h, STM_SETIMAGE, t == SS_ICON ? IMAGE_ICON : IMAGE_BITMAP, img);
            }
            return r;
        }
    }
    return callproc(static_orig, h, m, wp, lp);
}
static u32 mdi_orig;
static u32 mdi_wrap(u32 h, u32 m, u32 wp, u32 lp) {
    if (m == WM_CREATE && okp(lp)) {
        u32 inst = r32(lp + 4), p = r32(lp);
        if (inst && inst < 0x10000 && p) {
            u32 l = lin(p);
            GBuf b({l ? to32(r16(l)) : 0, l ? r16(l + 2) : 0xff00u});
            w32(lp, b);
            u32 r = callproc(mdi_orig, h, m, wp, lp);
            w32(lp, p);
            return r;
        }
    }
    return callproc(mdi_orig, h, m, wp, lp);
}

static u32 dlg_orig;
static u32 dlg_wrap(u32 h, u32 m, u32 wp, u32 lp) {
    if (!dlgctx.empty() && m == WM_NCCREATE && okp(lp)) dlg_created(h, lp);
    return callproc(dlg_orig, h, m, wp, lp);
}
// GetAsyncKeyState bit 0: the key went down since the previous query. The 32-bit side omits it.
static u8 kdown[256], kpressed[256];
void track_keys() {
    for (int i = 1; i < 256; i++) {
        u8 d = g_keys[i] & 0x80;
        if (d && !kdown[i]) kpressed[i] = 1;
        kdown[i] = d;
    }
}
static std::map<WClass*, Cls16> classes16;
void init16() {
    static bool done; if (done) return;
    done = true;
    ensure_init();
    for (auto* n : {"Button", "Edit", "Static", "ListBox", "ComboLBox", "ScrollBar", "ComboBox", "#32770", "MDIClient", "#32768"}) {
        WClass* c = find_class(std::string(n)); if (!c) continue;
        prockind[c->proc] = c->kind;
        if (c->kind == K_STATIC) { static_orig = c->proc; c->proc = native_thunk("Static16", static_wrap); prockind[c->proc] = c->kind; }
        if (c->kind == K_DLG) { dlg_orig = c->proc; c->proc = native_thunk("DefDlgProc16", dlg_wrap); prockind[c->proc] = c->kind; }
        if (c->name == "mdiclient") { mdi_orig = c->proc; c->proc = native_thunk("MDIClient16", mdi_wrap); prockind[c->proc] = c->kind; }
    }
    prockind[api_find("user32.dll", "DefWindowProcA")] = K_USER;
    on_tick(track_keys);
    w16_on_module([](u16 inst, bool attach) {
        if (attach) return;
        for (auto it = classes16.begin(); it != classes16.end();) {
            if (it->second.inst != inst) { ++it; continue; }
            ua("UnregisterClassA", {it->first->atom, inst});
            it = classes16.erase(it);
        }
    });
}

// ---------------- classes ----------------
Cls16* cls16(WClass* c) { auto it = classes16.find(c); return it == classes16.end() ? nullptr : &it->second; }

static u32 class_name32(u32 n, Frame& f) {
    if (n >= 0xc000 && n < 0x10000 && !find_class(n)) {
        u32 b = f.buf(256);
        if (ka("GlobalGetAtomNameA", {n, b, 256})) return b;
    }
    return n;
}
static u32 reg_class(u32 style, u32 proc, int cx, int wx, u16 inst, u16 icon, u16 cur_, u16 br, u32 menu, u32 name, u16 sm) {
    init16();
    Frame f;
    u32 nm = class_name32(idres(name), f);
    if (!nm) return 0;
    if (WClass* e = find_class(nm); e && cls16(e) && (cls16(e)->inst == inst || (e->style & CS_GLOBALCLASS))) return 0;
    u32 p = proc32(proc);
    GBuf b({48, style, p, (u32)std::max(cx, 0), (u32)std::max(wx, 0), inst, to32(icon), to32(cur_), to32(br), 0, nm, to32(sm)});
    u32 atom = ua("RegisterClassExA", {b});
    if (!atom) return 0;
    if (WClass* c = find_class(atom)) {
        Cls16& k = classes16[c];
        k.inst = inst;
        k.menu = menu >> 16 ? (lin(menu) ? perm_str(gstr(lin(menu))) : 0) : menu;
        auto it = prockind.find(p);
        if (it != prockind.end() && c->kind == K_USER) c->kind = it->second;
    }
    return atom;
}
static u32 class_info(u16 inst, u32 name, u32 out, bool ex) {
    init16();
    if (!out) return 0;
    Frame f; GBuf b(48); b.set(0, 48);
    u32 nm = class_name32(idres(name), f);
    u32 atom = ua("GetClassInfoExA", {inst, nm, b});
    if (!atom) return 0;
    WClass* c = find_class(nm); Cls16* k = c ? cls16(c) : nullptr;
    u32 o = out;
    if (ex) { w32(o + 4, b[1]); o += 6; } else w16(o, b[1]);
    w32(o + 2, proc16(b[2]));
    w16(o + 6, b[3]); w16(o + 8, b[4]);
    w16(o + 10, k ? k->inst : b[5] ? inst16(b[5]) : inst);
    w16(o + 12, to16(b[6])); w16(o + 14, to16(b[7])); w16(o + 16, to16(b[8]));
    w32(o + 18, k ? k->menu : 0); w32(o + 22, name);
    if (ex) w16(o + 26, to16(b[11]));
    return atom;
}

std::vector<Creating*> creating;
std::vector<DlgCtx*> dlgctx;

static u32 create16(u32 ex, u32 cls, u32 title, u32 style, u32 x, u32 y, u32 cx, u32 cy, u32 parent, u32 menu, u32 inst, u32 param) {
    init16();
    static u32 n; if ((++n & 127) == 0) reap();
    Frame f;
    u32 nm = class_name32(idres(cls), f);
    u32 t = idres(title);
    bool child = (style & (WS_CHILD | WS_POPUP)) == WS_CHILD;
    u32 m = idmenu32(menu, style);
    WClass* c = nm ? find_class(nm) : nullptr;
    if (!child && !m && c) if (Cls16* k = cls16(c); k && k->menu) m = load_menu16(k->inst ? k->inst : inst, idres(k->menu));
    Creating cr; cr.cls = nm; cr.title = t; cr.cls16 = cls; cr.title16 = title; cr.param = cr.param16 = param;
    creating.push_back(&cr);
    u32 h = ua("CreateWindowExA", {ex, nm, t, style, cw32(x), cw32(y), cw32(cx), cw32(cy), to32(parent), m, inst32(inst), param});
    std::erase(creating, &cr);
    if (h) seen.insert(h);
    return to16(h);
}

// ---------------- window and class longs ----------------
static bool is_dlg(Win* w) { return w && (w->dlg || w->kind == K_DLG); }
static u32 getwl(u32 h, int i) {
    Win* w = W(h);
    u32 v = ua("GetWindowLongA", {h, (u32)i});
    if (!w) return v;
    switch (i) {
    case GWL_WNDPROC: return proc16(v);
    case GWL_HINSTANCE: return inst16(v);
    case GWL_HWNDPARENT: return to16(v);
    case GWL_ID: return idmenu16(v);
    case DWL_DLGPROC: if (is_dlg(w)) return proc16(v); break;
    }
    return v;
}
static u32 setwl(u32 h, int i, u32 v) {
    Win* w = W(h); if (!w) return 0;
    u32 old = getwl(h, i);
    switch (i) {
    case GWL_WNDPROC: if (!v) return 0; v = proc32(v); break;
    case GWL_HINSTANCE: v = inst32(v); break;
    case GWL_HWNDPARENT: v = to32(v); break;
    case GWL_ID: v = w->child() ? v & 0xffff : to32(v); break;
    case DWL_DLGPROC: if (is_dlg(w)) v = proc32(v, true); break;
    }
    ua("SetWindowLongA", {h, (u32)i, v});
    return old;
}
static u32 getcl(u32 h, int i) {
    Win* w = W(h); if (!w) return 0;
    Cls16* k = cls16(w->cls);
    u32 v = ua("GetClassLongA", {h, (u32)i});
    switch (i) {
    case GCL_WNDPROC: return proc16(v);
    case GCL_MENUNAME: return k ? k->menu : 0;
    case GCL_HMODULE: return k ? k->inst : inst16(v);
    case GCL_HBRBACKGROUND: case GCL_HCURSOR: case GCL_HICON: case GCL_HICONSM: return to16(v);
    }
    return v;
}
static u32 setcl(u32 h, int i, u32 v) {
    Win* w = W(h); if (!w) return 0;
    Cls16* k = cls16(w->cls);
    u32 old = getcl(h, i);
    switch (i) {
    case GCL_WNDPROC: v = proc32(v); break;
    case GCL_MENUNAME: if (k) k->menu = v >> 16 && lin(v) ? perm_str(gstr(lin(v))) : v & 0xffff; return old;
    case GCL_HMODULE: if (k) k->inst = v; v = inst32(v); break;
    case GCL_HBRBACKGROUND: case GCL_HCURSOR: case GCL_HICON: case GCL_HICONSM: v = to32(v); break;
    }
    ua("SetClassLongA", {h, (u32)i, v});
    return old;
}

// ---------------- enumeration ----------------
struct EnumCtx { u32 proc, lp; };
static std::vector<EnumCtx> enums;
static u32 enum_thunk() {
    static u32 t = thunk32("enumwnd16", 2, [](const Args& a) -> u32 {
        if (enums.empty()) return 0;
        EnumCtx e = enums.back();
        return call16(e.proc, "wl", {to16(a[0]), e.lp}) & 0xffff;
    });
    return t;
}
static u32 enum16(const char* fn, bool arg, u32 first, u32 proc, u32 lp) {
    if (!lin(proc)) return 0;
    enums.push_back({proc, lp});
    u32 r = arg ? ua(fn, {first, enum_thunk(), 0}) : ua(fn, {enum_thunk(), 0});
    enums.pop_back();
    return ret16(r);
}

}  // namespace u16w

using namespace u16w;

// ---------------- exports ----------------
FWD_TABLE(USER, "user32.dll",
    {6, "PostQuitMessage", "PostQuitMessage", "s", 'w'},
    {12, "KillTimer", "KillTimer", "hw", 'w'},
    {16, "ClipCursor", "ClipCursor", "i", 'w'},
    {17, "GetCursorPos", "GetCursorPos", "p", 'w'},
    {18, "SetCapture", "SetCapture", "h", 'h'},
    {19, "ReleaseCapture", "ReleaseCapture", "", 'w'},
    {20, "SetDoubleClickTime", "SetDoubleClickTime", "w", 'w'},
    {21, "GetDoubleClickTime", "GetDoubleClickTime", "", 'w'},
    {22, "SetFocus", "SetFocus", "h", 'h'},
    {23, "GetFocus", "GetFocus", "", 'h'},
    {28, "ClientToScreen", "ClientToScreen", "hp", 'w'},
    {29, "ScreenToClient", "ScreenToClient", "hp", 'w'},
    {30, "WindowFromPoint", "WindowFromPoint", "t", 'h'},
    {31, "IsIconic", "IsIconic", "h", 'w'},
    {32, "GetWindowRect", "GetWindowRect", "hr", 'w'},
    {33, "GetClientRect", "GetClientRect", "hr", 'w'},
    {34, "EnableWindow", "EnableWindow", "hw", 'w'},
    {35, "IsWindowEnabled", "IsWindowEnabled", "h", 'w'},
    {38, "GetWindowTextLength", "GetWindowTextLengthA", "h", 'w'},
    {42, "ShowWindow", "ShowWindow", "hw", 'w'},
    {43, "CloseWindow", "CloseWindow", "h", 'w'},
    {44, "OpenIcon", "OpenIcon", "h", 'w'},
    {45, "BringWindowToTop", "BringWindowToTop", "h", 'w'},
    {46, "GetParent", "GetParent", "h", 'h'},
    {47, "IsWindow", "IsWindow", "h", 'w'},
    {48, "IsChild", "IsChild", "hh", 'w'},
    {49, "IsWindowVisible", "IsWindowVisible", "h", 'w'},
    {53, "DestroyWindow", "DestroyWindow", "h", 'w'},
    {56, "MoveWindow", "MoveWindow", "hssssw", 'w'},
    {58, "GetClassName", "GetClassNameA", "hPs", 'w'},
    {59, "SetActiveWindow", "SetActiveWindow", "h", 'h'},
    {60, "GetActiveWindow", "GetActiveWindow", "", 'h'},
    {61, "ScrollWindow", "ScrollWindow", "hssii", 'w'},
    {62, "SetScrollPos", "SetScrollPos", "hwsw", 's'},
    {63, "GetScrollPos", "GetScrollPos", "hw", 's'},
    {65, "GetScrollRange", "GetScrollRange", "hwnn", 'w'},
    {66, "GetDC", "GetDC", "h", 'h'},
    {67, "GetWindowDC", "GetWindowDC", "h", 'h'},
    {68, "ReleaseDC", "ReleaseDC", "hh", 'w'},
    {69, "SetCursor", "SetCursor", "h", 'h'},
    {70, "SetCursorPos", "SetCursorPos", "ss", 'w'},
    {71, "ShowCursor", "ShowCursor", "w", 's'},
    {102, "AdjustWindowRect", "AdjustWindowRect", "rlw", 'w'},
    {104, "MessageBeep", "MessageBeep", "w", 'w'},
    {105, "FlashWindow", "FlashWindow", "hw", 'w'},
    {106, "GetKeyState", "GetKeyState", "w", 's'},
    {115, "ReplyMessage", "ReplyMessage", "l", 'w'},
    {117, "WindowFromDC", "WindowFromDC", "h", 'h'},
    {118, "RegisterWindowMessage", "RegisterWindowMessageA", "z", 'w'},
    {119, "GetMessagePos", "GetMessagePos", "", 'l'},
    {120, "GetMessageTime", "GetMessageTime", "", 'l'},
    {124, "UpdateWindow", "UpdateWindow", "h", 'w'},
    {125, "InvalidateRect", "InvalidateRect", "hiw", 'w'},
    {126, "InvalidateRgn", "InvalidateRgn", "hhw", 'w'},
    {127, "ValidateRect", "ValidateRect", "hi", 'w'},
    {128, "ValidateRgn", "ValidateRgn", "hh", 'w'},
    {160, "DrawMenuBar", "DrawMenuBar", "h", 'w'},
    {163, "CreateCaret", "CreateCaret", "hhss", 'w'},
    {164, "DestroyCaret", "DestroyCaret", "", 'w'},
    {165, "SetCaretPos", "SetCaretPos", "ss", 'w'},
    {166, "HideCaret", "HideCaret", "h", 'w'},
    {167, "ShowCaret", "ShowCaret", "h", 'w'},
    {168, "SetCaretBlinkTime", "SetCaretBlinkTime", "w", 'w'},
    {169, "GetCaretBlinkTime", "GetCaretBlinkTime", "", 'w'},
    {170, "ArrangeIconicWindows", "ArrangeIconicWindows", "h", 'w'},
    {172, "SwitchToThisWindow", "SwitchToThisWindow", "hw", 'w'},
    {179, "GetSystemMetrics", "GetSystemMetrics", "s", 's'},
    {180, "GetSysColor", "GetSysColor", "w", 'l'},
    {182, "KillSystemTimer", "KillSystemTimer", "hw", 'w'},
    {183, "GetCaretPos", "GetCaretPos", "p", 'w'},
    {186, "SwapMouseButton", "SwapMouseButton", "w", 'w'},
    {190, "GetUpdateRect", "GetUpdateRect", "hrw", 'w'},
    {191, "ChildWindowFromPoint", "ChildWindowFromPoint", "ht", 'h'},
    {192, "InSendMessage", "InSendMessage", "", 'w'},
    {222, "GetKeyboardState", "GetKeyboardState", "P", 'w'},
    {223, "SetKeyboardState", "SetKeyboardState", "P", 'w'},
    {229, "GetTopWindow", "GetTopWindow", "h", 'h'},
    {230, "GetNextWindow", "GetWindow", "hw", 'h'},
    {233, "SetParent", "SetParent", "hh", 'h'},
    {236, "GetCapture", "GetCapture", "", 'h'},
    {237, "GetUpdateRgn", "GetUpdateRgn", "hhw", 'w'},
    {238, "ExcludeUpdateRgn", "ExcludeUpdateRgn", "hh", 'w'},
    {247, "GetCursor", "GetCursor", "", 'h'},
    {259, "BeginDeferWindowPos", "BeginDeferWindowPos", "s", 'h'},
    {261, "EndDeferWindowPos", "EndDeferWindowPos", "h", 'w'},
    {262, "GetWindow", "GetWindow", "hw", 'h'},
    {265, "ShowOwnedPopups", "ShowOwnedPopups", "hw", 'w'},
    {266, "SetMessageQueue", "SetMessageQueue", "w", 'w'},
    {267, "ShowScrollBar", "ShowScrollBar", "hww", 'w'},
    {272, "IsZoomed", "IsZoomed", "h", 'w'},
    {277, "GetDlgCtrlID", "GetDlgCtrlID", "h", 'w'},
    {278, "GetDesktopHwnd", "GetDesktopWindow", "", 'h'},
    {281, "GetSysColorBrush", "GetSysColorBrush", "w", 'h'},
    {286, "GetDesktopWindow", "GetDesktopWindow", "", 'h'},
    {287, "GetLastActivePopup", "GetLastActivePopup", "h", 'h'},
    {288, "GetMessageExtraInfo", "GetMessageExtraInfo", "", 'l'},
    {290, "RedrawWindow", "RedrawWindow", "hihw", 'w'},
    {294, "LockWindowUpdate", "LockWindowUpdate", "h", 'w'},
    {309, "GetClipCursor", "GetClipCursor", "r", 'w'},
    {319, "ScrollWindowEx", "ScrollWindowEx", "hssiihrw", 'w'},
    {334, "GetQueueStatus", "GetQueueStatus", "w", 'l'},
    {335, "GetInputState", "GetInputState", "", 'w'},
    {359, "GetDCEx", "GetDCEx", "hhl", 'h'},
    {399, "ChildWindowFromPointEx", "ChildWindowFromPointEx", "htw", 'h'},
    {454, "AdjustWindowRectEx", "AdjustWindowRectEx", "rlwl", 'w'},
    {465, "DragDetect", "DragDetect", "ht", 'w'},
    {475, "SetScrollInfo", "SetScrollInfo", "hsPw", 'w'},
    {476, "GetScrollInfo", "GetScrollInfo", "hsP", 'w'},
    {482, "EnableScrollBar", "EnableScrollBar", "hww", 'w'},
    {52, "AnyPopup", "AnyPopup", "", 'w'},
    {600, "GetShellWindow", "GetShellWindow", "", 'h'},
    {608, "GetForegroundWindow", "GetForegroundWindow", "", 'h'},
    {609, "SetForegroundWindow", "SetForegroundWindow", "h", 'w'},
    {668, "SetWindowRgn", "SetWindowRgn", "hhw", 'w'},
)

U16(5, InitApp, "w") { init16(); return 1; }
U16(409, InitThreadInput, "ww") { init16(); return 0xbeef; }
U16(10, SetTimer, "wwwS") { init16(); return ret16(ua("SetTimer", {H(0), a[1], a[2], proc32(a[3])})); }
U16(11, SetSystemTimer, "wwwS") { init16(); return ret16(ua("SetSystemTimer", {H(0), a[1], a[2], proc32(a[3])})); }

U16(24, RemoveProp, "wS") { return ret16(ua("RemovePropA", {H(0), idres(a[1])})); }
U16(25, GetProp, "wS") { return ret16(ua("GetPropA", {H(0), idres(a[1])})); }
U16(26, SetProp, "wSw") { return ret16(ua("SetPropA", {H(0), idres(a[1]), a[2]})); }
U16(27, EnumProps, "wS") {
    Win* w = W(H(0)); if (!w || !lin(a[1])) return 0xffff;
    auto props = w->props; u32 r = 0xffff;
    for (auto& [k, v] : props) {
        Frame f; u32 key;
        if (k.size() > 1 && k[0] == '#' && isdigit((u8)k[1])) key = atoi(k.c_str() + 1) & 0xffff;
        else { Tmp16 t = f.alloc(k.size() + 1); gstrcpy(t.lin, k, k.size() + 1); key = t.seg; }
        r = call16(a[1], "wlw", {a[0], key, v & 0xffff}) & 0xffff;
        if (!r) break;
    }
    return r;
}

U16(36, GetWindowText, "wSw") {
    u32 h = H(0);
    if (!W(h)) { if (u32 p = lin(a[1]); p && a[2]) w8(p, 0); return 0; }
    return ret16(send16(h, WM_GETTEXT, a[2], a[1]));
}
U16(37, SetWindowText, "wP") { return ret16(send16(H(0), WM_SETTEXT, 0, a[1])); }

U16(39, BeginPaint, "wp") {
    GBuf b(64);
    u32 dc = ua("BeginPaint", {H(0), b});
    if (u32 p = a[1]) {
        memset(gptr(p), 0, 32);
        w16(p, to16(b[0])); w16(p + 2, b[1]); l2i(p + 4, b + 8, 4); w16(p + 12, b[6]); w16(p + 14, b[7]);
    }
    return to16(dc);
}
U16(40, EndPaint, "wp") {
    GBuf b(64); u32 p = a[1];
    if (!p) return 1;
    b.set(0, to32(r16(p))); b.set(1, r16(p + 2)); i2l(b + 8, p + 4, 4);
    return ret16(ua("EndPaint", {H(0), b}));
}

U16(41, CreateWindow, "SSlsssswwwS") { return create16(0, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]); }
U16(452, CreateWindowEx, "lSSlsssswwwS") { return create16(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]); }
U16(50, FindWindow, "SP") { Frame f; return to16(ua("FindWindowA", {class_name32(idres(a[0]), f), lin(a[1])})); }
U16(427, FindWindowEx, "wwSP") { Frame f; return to16(ua("FindWindowExA", {H(0), H(1), class_name32(idres(a[2]), f), lin(a[3])})); }
U16(54, EnumWindows, "Sl") { return enum16("EnumWindows", false, 0, a[0], a[1]); }
U16(55, EnumChildWindows, "wSl") { return enum16("EnumChildWindows", true, H(0), a[1], a[2]); }
U16(224, GetWindowTask, "w") { Win* w = W(H(0)); return w && w->thr ? task16(w->thr->id) : 0; }
U16(225, EnumTaskWindows, "wSl") { return a[0] ? enum16("EnumWindows", false, 0, a[1], a[2]) : 0; }

U16(57, RegisterClass, "p") {
    u32 p = a[0]; if (!p) return 0;
    return reg_class(r16(p), r32(p + 2), rs(p + 6), rs(p + 8), r16(p + 10), r16(p + 12), r16(p + 14), r16(p + 16), r32(p + 18), r32(p + 22), 0);
}
U16(397, RegisterClassEx, "p") {
    u32 p = a[0]; if (!p) return 0;
    u32 o = p + 6;
    return reg_class(r32(p + 4), r32(o + 2), rs(o + 6), rs(o + 8), r16(o + 10), r16(o + 12), r16(o + 14), r16(o + 16), r32(o + 18), r32(o + 22), r16(o + 26));
}
U16(403, UnregisterClass, "Sw") {
    Frame f; u32 nm = class_name32(idres(a[0]), f);
    WClass* c = nm ? find_class(nm) : nullptr;
    u32 r = ua("UnregisterClassA", {nm, a[1]});
    if (r && c) classes16.erase(c);
    return ret16(r);
}
U16(404, GetClassInfo, "wPp") { return class_info(a[0], a[1], a[2], false); }
U16(398, GetClassInfoEx, "wPp") { return class_info(a[0], a[1], a[2], true); }

U16(64, SetScrollRange, "wwssw") {
    int lo = a.s(2), hi = a.s(3);
    if (hi - lo > 0x7fff) lo = hi = 0;
    return ret16(ua("SetScrollRange", {H(0), a[1], (u32)lo, (u32)hi, a[4]}));
}

U16(107, DefWindowProc, "wwwl") {
    return to_32(H(0), a[1], a[2], a[3], K_USER, [](u32 h, u32 m, u32 wp, u32 lp) { return ua("DefWindowProcA", {h, m, wp, lp}); });
}
U16(308, DefDlgProc, "wwwl") {
    return to_32(H(0), a[1], a[2], a[3], K_DLG, [](u32 h, u32 m, u32 wp, u32 lp) { return ua("DefDlgProcA", {h, m, wp, lp}); });
}
U16(445, DefFrameProc, "wwwwl") {
    u32 c = H(1);
    return to_32(H(0), a[2], a[3], a[4], K_USER, [c](u32 h, u32 m, u32 wp, u32 lp) { return ua("DefFrameProcA", {h, c, m, wp, lp}); });
}
U16(447, DefMDIChildProc, "wwwl") {
    return to_32(H(0), a[1], a[2], a[3], K_USER, [](u32 h, u32 m, u32 wp, u32 lp) { return ua("DefMDIChildProcA", {h, m, wp, lp}); });
}
U16(122, CallWindowProc, "Swwwl") { return callproc16(a[0], H(1), a[2], a[3], a[4]); }

// Undocumented control procedures exported by USER.
static u32 ctlproc(const char* cls, const A16& a) {
    init16(); WClass* c = find_class(std::string(cls));
    return c ? call_native(c->proc, H(0), a[1], a[2], a[3]) : 0;
}
U16(301, EditWndProc, "wwwl") { return ctlproc("Edit", a); }
U16(302, StaticWndProc, "wwwl") { return ctlproc("Static", a); }
U16(303, ButtonWndProc, "wwwl") { return ctlproc("Button", a); }
U16(304, SBWndProc, "wwwl") { return ctlproc("ScrollBar", a); }
U16(307, LBoxCtlWndProc, "wwwl") { return ctlproc("ListBox", a); }
U16(344, ComboBoxCtlWndProc, "wwwl") { return ctlproc("ComboBox", a); }

U16(129, GetClassWord, "ws") { return ret16(getcl(H(0), a.s(1))); }
U16(130, SetClassWord, "wsw") {
    Win* w = W(H(0)); int i = a.s(1);
    if (!w) return 0;
    if (i >= 0) {
        auto& e = w->cls->extra; if (i + 2 > (int)e.size()) return 0;
        u16 o, n = a[2]; memcpy(&o, &e[i], 2); memcpy(&e[i], &n, 2); return o;
    }
    return ret16(setcl(H(0), i, a[2]));
}
U16(131, GetClassLong, "ws") { return getcl(H(0), a.s(1)); }
U16(132, SetClassLong, "wsl") { return setcl(H(0), a.s(1), a[2]); }
U16(133, GetWindowWord, "ws") { return ret16(getwl(H(0), a.s(1))); }
U16(134, SetWindowWord, "wsw") {
    int i = a.s(1);
    if (i < 0) return ret16(setwl(H(0), i, a[2]));
    return ret16(ua("SetWindowWord", {H(0), (u32)i, a[2]}));
}
U16(135, GetWindowLong, "ws") { return getwl(H(0), a.s(1)); }
U16(136, SetWindowLong, "wsl") { return setwl(H(0), a.s(1), a[2]); }

U16(156, GetSystemMenu, "ww") { return to16(ua("GetSystemMenu", {H(0), a[1]})); }
U16(157, GetMenu, "w") { return idmenu16(ua("GetMenu", {H(0)})); }
U16(158, SetMenu, "ww") { return ret16(ua("SetMenu", {H(0), H(1)})); }
U16(280, SetSystemMenu, "ww") { Win* w = W(H(0)); if (!w) return 0; w->sysmenu = H(1); return 1; }

static u16 sysmodal;
U16(188, SetSysModalWindow, "w") { u16 o = sysmodal; sysmodal = a[0]; return o; }
U16(189, GetSysModalWindow, "") { return sysmodal; }
U16(198, CascadeChildWindows, "ww") { return ret16(ua("CascadeWindows", {H(0), a[1], 0, 0, 0})); }
U16(199, TileChildWindows, "ww") { return ret16(ua("TileWindows", {H(0), a[1], 0, 0, 0})); }

U16(232, SetWindowPos, "wwssssw") { return ret16(ua("SetWindowPos", {H(0), after32(a[1]), I(2), I(3), I(4), I(5), a[6]})); }
U16(260, DeferWindowPos, "wwwssssw") { return to16(ua("DeferWindowPos", {H(0), H(1), after32(a[2]), I(3), I(4), I(5), I(6), a[7]})); }
U16(258, MapWindowPoints, "wwpw") {
    if (!a[2] || !a[3]) return 0;
    X32 x(a[2], 2 * a[3]);
    return ret16(ua("MapWindowPoints", {H(0), H(1), x, a[3]}));
}
U16(282, SelectPalette, "www") {
    // USER's SelectPalette forwards to GDI's, which also tracks the foreground palette.
    static u32 f = api16_addr("GDI", 361);
    return f ? ret16(call16(f, "www", {a[0], a[1], a[2]})) : to16(ga("SelectPalette", {H(0), H(1), a[2]}));
}
U16(283, RealizePalette, "w") { return ret16(ga("RealizePalette", {H(0)})); }

static u32 ctlbrush(u32 parent, u32 h, u32 dc, u32 type) {
    if (!parent || type > 6) return 0;
    u32 b = ua("SendMessageA", {parent, WM_CTLCOLORMSGBOX + type, dc, h});
    return b ? b : ua("DefWindowProcA", {parent, WM_CTLCOLORMSGBOX + type, dc, h});
}
static u32 paintrect(u32 parent, u32 h, u32 dc, u32 br, u32 r) {
    if (br <= 6) br = ctlbrush(parent, h, dc, br); else br = to32(br);
    return br ? ua("FillRect", {dc, r, br}) : 0;
}
U16(324, FillWindow, "wwww") { GBuf b(16); ua("GetClientRect", {H(1), b}); ga("DPtoLP", {H(2), b, 2}); return ret16(paintrect(H(0), H(1), H(2), a[3], b)); }
U16(325, PaintRect, "wwwwp") { X32 x(a[4], 4, false); return ret16(paintrect(H(0), H(1), H(2), a[3], x)); }
U16(326, GetControlBrush, "www") { u32 h = H(0), p = ua("GetParent", {h}); return to16(ctlbrush(p ? p : h, h, H(1), a[2])); }

U16(370, GetWindowPlacement, "wp") {
    GBuf b({44});
    if (!a[1] || !ua("GetWindowPlacement", {H(0), b})) return 0;
    l2i(a[1], b, 11); w16(a[1], 22); return 1;
}
U16(371, SetWindowPlacement, "wp") {
    if (!a[1]) return 0;
    GBuf b(44); i2l(b, a[1], 11); b.set(0, 44);
    return ret16(ua("SetWindowPlacement", {H(0), b}));
}
U16(460, GetInternalWindowPos, "wpp") {
    GBuf b({44});
    if (!ua("GetWindowPlacement", {H(0), b})) return 0;
    if (a[1]) l2i(a[1], b + 28, 4);
    if (a[2]) l2i(a[2], b + 12, 2);
    return b[2];
}
U16(461, SetInternalWindowPos, "wwpp") {
    GBuf b({44});
    if (!ua("GetWindowPlacement", {H(0), b})) return 0;
    b.set(2, a[1]); if (a[2]) i2l(b + 28, a[2], 4);
    return ret16(ua("SetWindowPlacement", {H(0), b}));
}
U16(462, CalcChildScroll, "ww") { return 0; }
U16(463, ScrollChildren, "wwwl") { return 0; }
U16(249, GetAsyncKeyState, "w") {
    init16();
    u32 k = a[0] & 255, r = ua("GetAsyncKeyState", {k});
    track_keys();
    r = (r & 0x8000) | kpressed[k]; kpressed[k] = 0;
    return rets(r);
}

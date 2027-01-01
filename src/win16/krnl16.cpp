// KERNEL: task, modules, resources, atoms, strings, system information.
#include "core16.h"
using namespace k16;

static inline u32 S(u32 v) { return v < 0x10000 ? 0 : v; }

namespace k16 {
// WF_PMODE | WF_CPU486 | WF_ENHANCED | WF_80x87 | WF_PAGING
u32 winflags16() { return 0x0c29; }
u32 version16() {
    // Windows 95/98 report 3.95 and DOS 7.0 to 16-bit programs. w16ver=3.1 selects 3.10 / DOS 6.22.
    std::string v = g_game.get("w16ver");
    if (v == "3.1" || v == "3.10" || v == "3.11") return 0x06160a03;
    return 0x07005f03;
}
void krnl_init() {
    set_equate("KERNEL", 178, winflags16());
    u32 d = dosmem();
    auto eq = [&](int o, u32 at, u32 n) { set_equate("KERNEL", o, seg_alloc(d + at, n)); };
    eq(183, 0, 0x10000); eq(193, 0x400, 0x100); eq(173, 0xf0000, 0x10000); eq(194, 0xf0000, 0x10000);
    eq(174, 0xa0000, 0x10000); eq(181, 0xb0000, 0x10000); eq(182, 0xb8000, 0x8000); eq(195, 0xc0000, 0x10000);
    eq(179, 0xd0000, 0x10000); eq(190, 0xe0000, 0x10000);
    for (int k = 0; k < 2; k++) {
        u16 s = seg_alloc_n(1); Seg16* g = seg_get(s); g->base = 0; g->limit = 0xffffffff; g->big = true; g->code = !k;
        set_equate("KERNEL", 454 + k, s);
    }
    stub16("KERNEL", {{41, 0}, {42, 0}, {94, 1}, {98, 0}, {99, 0}, {100, 0}, {106, 0}, {123, 0}, {124, 0}, {125, 0}, {130, 1},
        {140, 0}, {154, 0}, {156, 0}, {157, 0}, {158, 0}, {165, 0}, {200, 0}, {207, 0}, {237, 0}, {311, 0}, {323, 0}, {324, 0},
        {325, 0}, {326, 0}, {338, 0}, {339, 0}, {351, 0}, {354, 0}, {355, 0}, {356, 0}, {361, 0}, {423, 0},
        {436, 0}, {437, 0}, {438, 0}, {439, 0}, {440, 0}, {480, 0}, {481, 0}, {491, 1}});
}
}

// ---------------- task ----------------
K16(91, InitTask, "!") {
    Cpu16* c = a.c;
    if (!task.exe) { setreg16(c, EAX, 0); return 0; }
    u16 sp = reg16(c, ESP) + 4, stack = reg16(c, EBX), heap = reg16(c, ECX);
    u32 ret = r32(a.sp - 4);
    u32 d = lin16(mkseg(c->s[S_DS], 0));
    u16 top = (sp > stack ? sp - stack : 0) + 150;
    w16(d + 0xa, top); w16(d + 0xc, sp); w16(d + 0xe, sp);
    if (heap) local_init(task.hinst, 0, heap);
    task.inited = true;
    mod_init16(task.exe);
    u32 p = lin16(mkseg(task.psp, 0));
    u16 bx = 0x80;
    if (r8(p + 0x80)) { bx = 0x81; while (r8(p + bx) == ' ' || r8(p + bx) == '\t') bx++; }
    setreg16(c, EAX, 1); setreg16(c, ECX, top); setreg16(c, EDX, task.cmdshow);
    setreg16(c, ESI, 0); setreg16(c, EDI, task.hinst); setreg16(c, EBX, bx);
    c->s[S_ES] = task.psp;
    setreg16(c, ESP, sp); push16(c, 0);
    c->s[S_CS] = ret >> 16; c->eip = ret & 0xffff;
    api16_redirect();
    return 0;
}
K16(1, FatalExit, "w") { logf("win16: FatalExit(%x)", a[0]); dump16(); task_exit(255); }
K16(2, ExitKernel, "") { task_exit(0); }
K16(466, ExitProcess, "w") { task_exit(a[0]); }
K16(137, FatalAppExit, "wz") { logf("FatalAppExit: %s", gstr(S(a[1]))); dump16(); task_exit(255); }
K16(203, DebugBreak, "!") { logf("win16: DebugBreak"); return 0; }
K16(115, OutputDebugString, "z") { k32("OutputDebugStringA", {S(a[0])}); return 0; }
K16(340, DiagOutput, "z") { k32("OutputDebugStringA", {S(a[0])}); return 0; }
K16(328, _DebugOutput, "wz") { logf("debug: %s", gstr(S(a[1]))); return 0; }
K16(3, GetVersion, "") { return version16(); }
K16(149, GetVersionEx, "p") { return a[0] ? k32("GetVersionExA", {a[0]}) : 0; }
K16(132, GetWinFlags, "") { return winflags16(); }
K16(105, GetExeVersion, "") { return task.expver; }
K16(107, SetErrorMode, "w") { u16 o = task.errmode; task.errmode = a[0]; return o; }
K16(147, SetLastError, "l") { set_last_error(a[0]); return 0; }
K16(148, GetLastError, "") { return cur->last_error; }
K16(131, GetDOSEnvironment, "") { return mkseg(task.env, 0); }

static u32 yield16() {
    // Deliver sent messages like USER's Yield does.
    GBuf m(32);
    w32api("user32.dll", "PeekMessageA", {m, 0, 0, 0, 0x00400000 | 0});
    sched_yield();
    return 0;
}
K16(29, Yield, "") { return yield16(); }
K16(117, OldYield, "") { sched_yield(); return 0; }
K16(447, WIN32_OldYield, "") { sched_yield(); return 0; }
K16(150, DirectedYield, "w") { sched_yield(); return 0; }
K16(30, WaitEvent, "w") { if (task.events > 0) { task.events--; return 0; } sched_yield(); return 1; }
K16(31, PostEvent, "w") { task.events++; return 0; }
K16(32, SetPriority, "ws") { return 0; }
static u16 locked;
K16(33, LockCurrentTask, "w") { locked = a[0] ? task.htask : 0; return locked; }
K16(122, IsTaskLocked, "") { return locked; }
static u16 tqueue() { if (!task.queue) { task.queue = galloc16(0x100, 0, task.exe ? task.exe->hmod : 0); w16(lin16(mkseg(task.htask, 0x20)), task.queue); } return task.queue; }
K16(34, SetTaskQueue, "ww") { u16 o = tqueue(); return o; }
K16(35, GetTaskQueue, "w") { return tqueue(); }
K16(118, GetTaskQueueDS, "") { a.c->s[S_DS] = tqueue(); return tqueue(); }
K16(119, GetTaskQueueES, "") { a.c->s[S_ES] = tqueue(); return tqueue(); }
K16(36, GetCurrentTask, "") { return mkseg(task.htask, task.htask); }
K16(37, GetCurrentPDB, "") { return task.psp; }
K16(38, SetTaskSignalProc, "wS") { u32 o = task.sigproc; task.sigproc = a[1]; return o; }
K16(152, GetNumTasks, "") { return 1; }
K16(155, GetTaskDS, "") { return mkseg(task.hinst, task.hinst); }
K16(320, IsTask, "w") { return a[0] && (a[0] | 1) == task.htask; }
K16(54, GetInstanceData, "www") {
    u32 s = lin16(mkseg(a[0], 0)), d = lin16(mkseg(ds_of(a), 0));
    if (!s || !d) return 0;
    u32 n = std::min<u32>(a[2], 0x10000 - a[1]); memmove(gptr(d + a[1]), gptr(s + a[1]), n); return n;
}
K16(108, SwitchStackTo, "!www") {
    Cpu16* c = a.c; u32 d = lin16(mkseg(a[0], 0)); if (!d) return 0;
    u32 ret = r32(a.sp - 4);
    u16 sp = reg16(c, ESP) + 10, bp = reg16(c, EBP);
    u16 n = bp > sp ? bp - sp : 0;
    w16(d + 2, sp); w16(d + 4, c->s[S_SS]); w16(d + 0xa, a[2]); w16(d + 0xc, a[1]); w16(d + 0xe, a[1]);
    w16(stack_lin(c) + 10 + n, bp);
    memcpy(gptr(d + a[1] - n), gptr(a.sp + 6), n); w16(d + a[1], 0);
    c->s[S_SS] = a[0] | 1; setreg16(c, ESP, a[1] - n); setreg16(c, EBP, a[1]);
    c->s[S_CS] = ret >> 16; c->eip = ret & 0xffff; api16_redirect(); return 0;
}
K16(109, SwitchStackBack, "!") {
    Cpu16* c = a.c; u32 d = lin16(mkseg(c->s[S_SS], 0)), ret = r32(a.sp - 4);
    u16 sp = r16(d + 2), ss = r16(d + 4); if (!ss) return 0;
    w32(d + 2, 0);
    c->s[S_SS] = ss; setreg16(c, ESP, sp); setreg16(c, EBP, pop16(c));
    c->s[S_CS] = ret >> 16; c->eip = ret & 0xffff; api16_redirect(); return 0;
}

// ---------------- Catch / Throw ----------------
K16(55, Catch, "!p") {
    Cpu16* c = a.c; u32 b = a[0];
    if (b) {
        w32(b, r32(a.sp - 4));
        w16(b + 4, reg16(c, ESP) + 8 - 8);  // Windows records SP four words below the caller's
        w16(b + 6, reg16(c, EBP)); w16(b + 8, reg16(c, ESI)); w16(b + 10, reg16(c, EDI));
        w16(b + 12, c->s[S_DS]); w16(b + 14, 0); w16(b + 16, c->s[S_SS]);
    }
    setreg16(c, EAX, 0); return 0;
}
K16(56, Throw, "!pw") {
    Cpu16* c = a.c; u32 b = a[0]; if (!b) return 0;
    u16 sp = r16(b + 4) + 8, ss = r16(b + 16) ? r16(b + 16) : c->s[S_SS];
    c->eip = r16(b); c->s[S_CS] = r16(b + 2);
    setreg16(c, ESP, sp); setreg16(c, EBP, r16(b + 6)); setreg16(c, ESI, r16(b + 8)); setreg16(c, EDI, r16(b + 10));
    c->s[S_DS] = r16(b + 12); c->s[S_SS] = ss;
    setreg16(c, EAX, a[1]);
    unwind16(ss, sp);
    api16_redirect(); return 0;
}

// ---------------- modules ----------------
static Mod16* M(u16 h) { return h ? mod_of(h) : task.exe; }
K16(95, LoadLibrary, "z") { u16 r = w16_load(gstr(S(a[0]))); TRACE("LoadLibrary16 %s = %x", gstr(S(a[0])), r); return r; }
K16(96, FreeLibrary, "w") { w16_free(a[0]); return 0; }
K16(46, FreeModule, "w") { w16_free(a[0]); return 1; }
K16(47, GetModuleHandle, "P") {
    Mod16* m = a[0] >> 16 ? mod_by_name(str16(a[0])) : mod_of(a[0]);
    return mkseg(mods.empty() ? 0 : mods[0]->hmod, m ? m->hmod : 0);
}
K16(48, GetModuleUsage, "w") { Mod16* m = mod_of(a[0]); return m ? m->refs : 0; }
static u32 putstr(u32 d, const std::string& s, int cap) {
    if (!d || cap <= 0) return 0;
    gstrcpy(d, s, cap); return std::min<int>(s.size(), cap - 1);
}
K16(49, GetModuleFileName, "wps") {
    Mod16* m = M(a[0]);
    if (!m) return !a[0] && g_exe ? putstr(a[1], upper(g_exe->path), a.s(2)) : 0;
    return putstr(a[1], m->path, a.s(2));
}
K16(27, GetModuleName, "wpw") { Mod16* m = M(a[0]); return m ? putstr(a[1], m->name, a[2]) > 0 : 0; }
K16(50, GetProcAddress, "wz") {
    Mod16* m = M(a[0]); if (!m) return 0;
    u32 r = a[1] < 0x10000 ? mod_entry(m, a[1]) : mod_export(m, gstr(a[1]));
    if (!r) logf("GetProcAddress16(%s, %s) -> null", m->name.c_str(), a[1] < 0x10000 ? std::to_string(a[1]).c_str() : gstr(a[1]));
    return r;
}
K16(133, GetExePtr, "w") { u16 r = w16_module_of(a[0]); setreg16(a.c, ECX, r); if (r && task.exe && r == task.exe->hmod && (a[0] | 1) != r) a.c->s[S_ES] = task.htask; return r; }
K16(228, K228, "w") { return w16_module_of(a[0]); }
K16(167, GetExpWinVer, "w") { Mod16* m = mod_of(a[0]); return m ? m->expver : 0; }
K16(431, IsPeFormat, "zw") { return 0; }

static u32 exec16(const std::string& cmd) {
    logf("WinExec16: %s", cmd.c_str());
    GStr g(cmd);
    u32 r = k32("WinExec", {g, 1});
    return r;
}
K16(166, WinExec, "zw") { return exec16(gstr(S(a[0]))); }
K16(45, LoadModule, "zS") {
    std::string n = gstr(S(a[0]));
    if (a[1] == 0xffffffff || !a[1]) return w16_load(n);
    std::string cmd = n;
    if (u32 pb = lin16(a[1])) if (u32 t = lin16(r32(pb + 2))) cmd += " " + std::string(gstr(t + 1), std::min<int>(r8(t), 127));
    return exec16(cmd);
}

// MakeProcInstance thunks: mov ax, ds-value; jmp far proc
static u16 thseg; static std::vector<u32> thfree;
static u32 th_alloc() {
    if (thfree.empty()) {
        thseg = galloc16(0x1000, 0, 0, true);
        for (int i = 0x1000 - 8; i >= 0; i -= 8) thfree.push_back(mkseg(thseg, i));
    }
    u32 t = thfree.back(); thfree.pop_back(); return t;
}
static std::set<u32> thlive;
K16(51, MakeProcInstance, "Sw") {
    u32 f = a[0]; if (!(f >> 16)) return 0;
    if ((f >> 16) == trap16_sel || thlive.count(f)) return f;
    u16 ds = ds_of(a);
    Mod16* m = mod_of(f >> 16);
    if (m && m->lib()) return f;
    if (m && m->autodata) ds = m->hinst;
    else if (Mod16* o = mod_of(ds); o && o->lib()) return f;
    u32 t = th_alloc(), l = lin16(t);
    w8(l, 0xb8); w16(l + 1, ds); w8(l + 3, 0xea); w32(l + 4, f);
    thlive.insert(t); return t;
}
K16(52, FreeProcInstance, "S") { if (thlive.erase(a[0])) thfree.push_back(a[0]); return 0; }

static int code_seg(u32 p, Mod16*& m) {
    m = mod_of(p >> 16);
    if (m && (p >> 16 | 1) == m->hmod) return (p & 0xffff) && (p & 0xffff) <= m->segs.size() ? p & 0xffff : 0;
    if (thlive.count(p)) { p = r32(lin16(p) + 4); m = mod_of(p >> 16); }
    if (m) for (size_t i = 0; i < m->segs.size(); i++) if (m->segs[i].sel == (p >> 16 | 1)) return i + 1;
    return 0;
}
K16(93, GetCodeHandle, "S") { Mod16* m; int n = code_seg(a[0], m); return n ? mkseg(m->segs[n - 1].sel, m->segs[n - 1].sel) : 0; }
K16(104, GetCodeInfo, "Sp") {
    Mod16* m; int n = code_seg(a[0], m); if (!n || !a[1]) return 0;
    auto& s = m->segs[n - 1]; u32 o = a[1];
    w16(o, s.filepos); w16(o + 2, s.size); w16(o + 4, s.flags);
    w16(o + 6, s.minsize + (n == m->autodata ? m->heap + m->stack : 0)); w16(o + 8, s.sel); w16(o + 10, m->align);
    a.c->s[S_ES] = m->hmod; return 1;
}
K16(110, PatchCodeHandle, "w") { Mod16* m; int n = code_seg(mkseg(a[0], 0), m); if (n) mod_patch_prologs(m, n); return mkseg(a[0] | 1, a[0]); }
K16(667, EntryAddrProc, "ww") { setreg16(a.c, ECX, a[0]); return mod_entry(mod_of(a[0]), a[1]); }
K16(668, MyAlloc, "www") {
    u32 n = u32(a[1]) << a[2]; if (!n) return 0;
    u16 h = galloc16(n, 2, 0, (a[0] & 7) != 1 && (a[0] & 7) != 7); return mkseg(h, h);
}

// ---------------- resources ----------------
K16(60, FindResource, "wzz") {
    NeRes* r = res_lookup(M(a[0]), a[2], a[1]);
    if (!r) TRACE("FindResource16(%x, %s, %s) not found", a[0], a[1] < 0x10000 ? std::to_string(a[1]).c_str() : gstr(a[1]), a[2] < 0x10000 ? std::to_string(a[2]).c_str() : gstr(a[2]));
    return r ? r->h : 0;
}
K16(61, LoadResource, "ww") { Mod16* m = M(a[0]); return res_load(m, res_by_handle(m, a[1])); }
K16(62, LockResource, "w") { GBlock* b = gblock(a[0]); u16 s = b ? b->sel : 0; setreg16(a.c, ECX, s); return mkseg(s, 0); }
K16(63, FreeResource, "w") {
    if (!a[0]) return 0;
    u16 h = a[0] | 1;
    Mod16* m = mod_of(h);
    if (m) for (auto& r : m->res) if (r.mem && (r.mem | 1) == h) {
        u32 d = lin16(mkseg(m->hmod, r.h));
        if (r.refs > 0) r.refs--;
        w16(d + 10, r.refs);
        if (!r.refs) {
            // Keep discardable resources resident, as Windows does until memory runs short.
            if (!(r.flags & 0x1000) || r32(lin16(mkseg(m->hmod, m->types[r.type].h + 4))) != res_defhandler()) {
                gmem_free(r.mem); r.mem = 0; w16(d + 8, 0);
            }
        }
        return 0;
    }
    if (GBlock* b = gblock(h); b && b->kind < 2) gmem_free(h);
    return 0;
}
K16(64, AccessResource, "ww") {
    Mod16* m = M(a[0]); NeRes* r = res_by_handle(m, a[1]); if (!r) return 0xffff;
    u16 f = file_open16(m->path, 0); if (f != 0xffff) file_seek16(f, r->off, 0); return f;
}
K16(65, SizeofResource, "ww") { Mod16* m = M(a[0]); NeRes* r = res_by_handle(m, a[1]); return r ? r->size : 0; }
K16(66, AllocResource, "wwl") {
    Mod16* m = M(a[0]); NeRes* r = res_by_handle(m, a[1]); if (!r) return 0;
    return galloc16(std::max<u32>({a[2], r->size, 1}), 2, m->hmod);
}
K16(67, SetResourceHandler, "wzS") {
    Mod16* m = M(a[0]); if (!m) return 0;
    u32 prev = res_defhandler();
    std::string s = a[1] >= 0x10000 ? upper(gstr(a[1])) : ""; u16 id = a[1] & 0x7fff;
    if (!s.empty() && s[0] == '#') { id = atoi(s.c_str() + 1); s.clear(); }
    for (auto& t : m->types) if (s.empty() ? t.id.s.empty() && t.id.id == id : t.id.s == s) {
        u32 p = lin16(mkseg(m->hmod, t.h + 4)); prev = r32(p); w32(p, a[2]);
    }
    return prev;
}
K16(168, DirectResAlloc, "www") { Mod16* m = M(a[0]); return galloc16(std::max<u32>(a[2], 1), 2, m ? m->hmod : 0); }
K16(456, DefResourceHandler, "www") { Mod16* m = M(a[1]); NeRes* r = res_by_handle(m, a[2]); return r ? res_defload(m, r, a[0]) : 0; }

// ---------------- atoms ----------------
K16(68, InitAtomTable, "w") { return 1; }
K16(69, FindAtom, "z") { return k32("FindAtomA", {a[0]}); }
K16(70, AddAtom, "z") { return k32("AddAtomA", {a[0]}); }
K16(71, DeleteAtom, "w") { return k32("DeleteAtom", {a[0]}); }
K16(72, GetAtomName, "wpw") { return k32("GetAtomNameA", {a[0], a[1], a[2]}); }
K16(73, GetAtomHandle, "w") { return 0; }

// ---------------- strings ----------------
K16(88, lstrcpy, "Sz") {
    u32 d = lin16(a[0]), s = S(a[1]); if (!d || !s) return 0;
    memmove(gptr(d), gptr(s), strlen(gstr(s)) + 1); return a[0];
}
K16(89, lstrcat, "Pz") {
    u32 d = lin16(a[0]), s = S(a[1]); if (!d || !s) return 0;
    memmove(gptr(d + strlen(gstr(d))), gptr(s), strlen(gstr(s)) + 1); return a[0];
}
K16(90, lstrlen, "z") { return strlen(gstr(S(a[0]))); }
K16(353, lstrcpyn, "Szw") {
    u32 d = lin16(a[0]), s = S(a[1]); if (!d || !s) return 0;
    int n = a.s(2); if (n <= 0) return a[0];
    u32 l = strnlen(gstr(s), n - 1); memmove(gptr(d), gptr(s), l); w8(d + l, 0); return a[0];
}
K16(352, lstrcatn, "Pzw") {
    u32 d = lin16(a[0]), s = S(a[1]); if (!d || !s) return 0;
    int have = strlen(gstr(d)), n = a.s(2) - have; if (n <= 0) return a[0];
    u32 l = strnlen(gstr(s), n - 1); memmove(gptr(d + have), gptr(s), l); w8(d + have + l, 0); return a[0];
}
K16(77, Reserved1, "S") { u32 l = lin16(a[0]); return l && r8(l) ? a[0] + 1 : a[0]; }
K16(78, Reserved2, "SS") { return a[1] > a[0] ? a[1] - 1 : a[0]; }
static u32 chcase(u32 p, bool up) {
    auto f = [&](u8 c) { return w_to_cp(up ? w_upper(cp_to_w(c)) : w_lower(cp_to_w(c))); };
    if (!(p >> 16)) return f(p);
    for (u32 l = lin16(p); l && r8(l); l++) w8(l, f(r8(l)));
    return p;
}
K16(79, Reserved3, "P") { return chcase(a[0], true); }
K16(80, Reserved4, "P") { return chcase(a[0], false); }
K16(87, Reserved5, "zz") { return u16(k32("lstrcmpA", {S(a[0]), S(a[1])})); }

// ---------------- registry ----------------
static u32 rk(u32 k) { return k <= 1 ? 0x80000000 : k; }
static u32 rg(const char* n, std::initializer_list<u32> a) { return w32api("advapi32.dll", n, a); }
K16(216, RegEnumKey, "llpl") { return rg("RegEnumKeyA", {rk(a[0]), a[1], a[2], a[3]}); }
K16(217, RegOpenKey, "lzp") { return rg("RegOpenKeyA", {rk(a[0]), S(a[1]), a[2]}); }
K16(218, RegCreateKey, "lzp") { return rg("RegCreateKeyA", {rk(a[0]), S(a[1]), a[2]}); }
K16(219, RegDeleteKey, "lz") { return rg("RegDeleteKeyA", {rk(a[0]), S(a[1])}); }
K16(220, RegCloseKey, "l") { return rg("RegCloseKey", {rk(a[0])}); }
K16(221, RegSetValue, "lzlpl") { return rg("RegSetValueA", {rk(a[0]), S(a[1]), a[2], a[3], a[4]}); }
K16(222, RegDeleteValue, "lz") { return rg("RegDeleteValueA", {rk(a[0]), S(a[1])}); }
K16(223, RegEnumValue, "llpppppp") { return rg("RegEnumValueA", {rk(a[0]), a[1], a[2], a[3], a[4], a[5], a[6], a[7]}); }
K16(224, RegQueryValue, "lzpp") { return rg("RegQueryValueA", {rk(a[0]), S(a[1]), a[2], a[3]}); }
K16(225, RegQueryValueEx, "lzpppp") { return rg("RegQueryValueExA", {rk(a[0]), S(a[1]), a[2], a[3], a[4], a[5]}); }
K16(226, RegSetValueEx, "lzllpl") { return rg("RegSetValueExA", {rk(a[0]), S(a[1]), a[2], a[3], a[4], a[5]}); }
K16(227, RegFlushKey, "l") { return rg("RegFlushKey", {rk(a[0])}); }

// ---------------- Win32 passthroughs available to 4.0 DLLs ----------------
K16(457, CreateW32Event, "ll") { return k32("CreateEventA", {0, a[0], a[1], 0}); }
K16(458, SetW32Event, "l") { return k32("SetEvent", {a[0]}); }
K16(459, ResetW32Event, "l") { return k32("ResetEvent", {a[0]}); }
K16(460, WaitForSingleObject, "ll") { return k32("WaitForSingleObject", {a[0], a[1]}); }
K16(461, WaitForMultipleObjects, "lpll") { return k32("WaitForMultipleObjects", {a[0], a[1], a[2], a[3]}); }
K16(462, GetCurrentThreadId, "") { return cur->id; }
K16(471, GetCurrentProcessId, "") { return 0x42; }
K16(474, CloseW32Handle, "l") { return k32("CloseHandle", {a[0]}); }

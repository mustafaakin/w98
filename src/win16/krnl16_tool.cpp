// TOOLHELP, WIN87EM and SYSTEM.
#include "core16.h"
#include "cpu/internal.h"
using namespace k16;

#define T16(o, n, s) M16(TOOLHELP, o, n, s)

static u32 gentry(u32 o, GBlock* b) {
    if (!o || !b) return 0;
    memset(gptr(o + 4), 0, 32);
    w32(o + 4, lin_to_dos(b->base)); w32(o + 8, b->size); w16(o + 12, b->sel);
    w16(o + 14, b->locks); w16(o + 16, b->pagelocks); w16(o + 18, (b->flags & 2) ? 2 : 1); w16(o + 20, b->owner);
    u16 type = b->sel == task.htask ? 4 : b->kind == 3 ? 6 : b->kind == 2 ? 1 : 0, data = 0;
    if (Mod16* m = mod_of(b->sel)) for (size_t i = 0; i < m->segs.size(); i++) if (m->segs[i].sel == b->sel) {
        data = i + 1; if (!type) type = (m->segs[i].flags & 1) ? 2 : 3;
    }
    w16(o + 22, type); w16(o + 24, data); w32(o + 28, b->sel);
    return 1;
}
T16(50, GlobalHandleToSel, "w") { return seg_get(a[0]) ? a[0] | 1 : 0; }
T16(51, GlobalFirst, "pw") { if (a[1]) return 0; auto v = gblocks(); return v.empty() ? 0 : gentry(a[0], v[0]); }
T16(52, GlobalNext, "pw") {
    if (!a[0]) return 0;
    u32 prev = r32(a[0] + 28);
    for (GBlock* b : gblocks()) if (b->sel > prev) return gentry(a[0], b);
    return 0;
}
T16(53, GlobalInfo, "p") { if (!a[0]) return 0; w16(a[0] + 4, gblocks().size()); w16(a[0] + 6, 1); w16(a[0] + 8, 0); return 1; }
T16(54, GlobalEntryHandle, "pw") { return gentry(a[0], gblock(a[1])); }
T16(55, GlobalEntryModule, "pww") { u16 s = w16_seg(a[1], a[2]); return s ? gentry(a[0], gblock(s)) : 0; }
T16(56, LocalInfo, "pw") { if (!a[0] || !local_heap_size(a[1])) return 0; w16(a[0] + 4, 4); return 1; }
T16(57, LocalFirst, "pw") { return 0; }
T16(58, LocalNext, "p") { return 0; }

static u32 mentry(u32 o, Mod16* m) {
    if (!o || !m) return 0;
    memset(gptr(o + 4), 0, 272);
    gstrcpy(o + 4, m->name, 10); w16(o + 14, m->hmod); w16(o + 16, m->refs); gstrcpy(o + 18, m->path, 256);
    for (size_t i = 0; i + 1 < mods.size(); i++) if (mods[i] == m) w16(o + 274, mods[i + 1]->hmod);
    return m->hmod;
}
T16(59, ModuleFirst, "p") { return !mods.empty() && mentry(a[0], mods[0]); }
T16(60, ModuleNext, "p") { return a[0] && r16(a[0] + 274) && mentry(a[0], mod_of(r16(a[0] + 274))); }
T16(61, ModuleFindName, "pz") { return mentry(a[0], mod_by_name(gstr(a[1]))); }
T16(62, ModuleFindHandle, "pw") { return mentry(a[0], mod_of(a[1])); }
static u32 tentry(const A16& a) {
    u32 o = a[0]; if (!o) return 0;
    Cpu16* c = task.main ? &task.main->c : a.c;
    u32 d = lin16(mkseg(c->s[S_SS], 0));
    memset(gptr(o + 4), 0, 36);
    w16(o + 4, task.htask); w16(o + 8, task.hinst); w16(o + 10, task.exe ? task.exe->hmod : 0);
    w16(o + 12, c->s[S_SS]); w16(o + 14, c->r[ESP]);
    if (d) memcpy(gptr(o + 16), gptr(d + 0xa), 6);
    w16(o + 22, task.events); w16(o + 24, task.queue);
    gstrcpy(o + 26, task.exe ? task.exe->name : "", 10); w16(o + 36, 0x100);
    return 1;
}
T16(63, TaskFirst, "p") { return tentry(a); }
T16(64, TaskNext, "p") { return 0; }
T16(65, TaskFindHandle, "pw") { return (a[1] | 1) == task.htask ? tentry(a) : 0; }
T16(71, SystemHeapInfo, "p") {
    if (!a[0]) return 0;
    w16(a[0] + 4, 80); w16(a[0] + 6, 80); w16(a[0] + 8, w16_module("USER")); w16(a[0] + 10, w16_module("GDI")); return 1;
}
T16(72, MemManInfo, "p") {
    if (!a[0]) return 0;
    u32 v[9] = {32 << 20, 16384, 16384, 32768, 32768, 16384, 32768, 16384, 16384};
    memcpy(gptr(a[0] + 4), v, 36); w16(a[0] + 40, 4096); return 1;
}
T16(73, NotifyRegister, "wSw") { return 1; }
T16(74, NotifyUnregister, "w") { return 1; }
T16(75, InterruptRegister, "wS") { return 1; }
T16(76, InterruptUnRegister, "w") { return 1; }
T16(77, TerminateApp, "ww") { logf("win16: TerminateApp"); task_exit(255); }
static u32 memrw(const A16& a, bool wr_) {
    Seg16* s = seg_get(a[0]); if (!s || !a[2] || a[1] > s->limit) return 0;
    u32 n = std::min<u64>(a[3], u64(s->limit) + 1 - a[1]);
    if (wr_) memmove(gptr(s->base + a[1]), gptr(a[2]), n); else memmove(gptr(a[2]), gptr(s->base + a[1]), n);
    return n;
}
T16(78, MemoryRead, "wlpl") { return memrw(a, false); }
T16(79, MemoryWrite, "wlpl") { return memrw(a, true); }
T16(80, TimerCount, "p") { if (!a[0]) return 0; w32(a[0] + 4, now_ms()); w32(a[0] + 8, now_ms()); return 1; }

// ---------------- WIN87EM ----------------
static u16 cw87 = 0x1332, sw87;
static u32 scratch87;
static void fop(Cpu16* c, u8 op, u8 m) { x86::fpu_exec(c->fpu, 0, op, m, scratch87, true); }
static void setcw(Cpu16* c, u16 v) { cw87 = v; x86::P(c->fpu)->fcw = (v & 0x1f3f) | 0x40; }
static void init87(Cpu16* c) { x86::fpu_reset(x86::P(c->fpu)); setcw(c, 0x1332); sw87 = 0; }

M16(WIN87EM, 1, __fpMath, "!") {
    Cpu16* c = a.c; auto* p = x86::P(c->fpu);
    if (!scratch87) scratch87 = galloc(128);
    u16 ax = reg16(c, EAX);
    auto rnd_with = [&](u8 op, u8 m) { u32 s = p->fcw; p->fcw = (s & ~0xc00) | (ax & 0xc00); fop(c, op, m); p->fcw = s; };
    switch (reg16(c, EBX)) {
    case 0: case 1: case 2: init87(c); setreg16(c, EAX, 0); break;
    case 3: break;  // exception handler address in DX:AX
    case 4: setcw(c, ax); setreg16(c, EAX, ax & 0x1f3f); break;
    case 5: setreg16(c, EAX, cw87); break;
    case 6: rnd_with(0xd9, 0xfc); break;  // frndint
    case 7: rnd_with(0xdb, 0x18); { u32 v = r32(scratch87); setreg16(c, EAX, v); setreg16(c, EDX, v >> 16); } break;  // fistp m32
    case 8: sw87 |= p->fsw & 0x3f; setreg16(c, EAX, sw87); break;
    case 9: p->fsw = 0; sw87 = 0; setreg16(c, EAX, 0); break;
    case 10: setreg16(c, EAX, __builtin_popcount(p->tags & 0xff)); break;
    case 11: setreg16(c, EAX, 1); setreg16(c, EDX, 0); break;
    case 12: break;
    default: logf("win16: __fpMath(%d)", reg16(c, EBX)); setreg16(c, EAX, 0xffff); setreg16(c, EDX, 0xffff);
    }
    return 0;
}
M16(WIN87EM, 3, __WinEm87Info, "pw") { if (a[0]) memset(gptr(a[0]), 0, std::min<u32>(a[1], 12)); return 0; }
static void fsave(Cpu16* c, u32 o, bool save) { if (o) x86::fpu_exec(c->fpu, 0, 0xdd, save ? 0x30 : 0x20, o, true); }
M16(WIN87EM, 4, __WinEm87Restore, "pw") { if (a[1] >= 94) fsave(a.c, a[0], false); return 0; }
M16(WIN87EM, 5, __WinEm87Save, "pw") { if (a[1] >= 94) { fsave(a.c, a[0], true); fsave(a.c, a[0], false); } return 0; }

// ---------------- SYSTEM ----------------
M16(SYSTEM, 1, InquireSystem, "ww") {
    switch (a[0]) { case 0: return 54925; case 1: return a[1] == 2 || a[1] == 3 ? 3 : a[1] == 4 && cd_present() ? 4 : 0; case 2: return 1; }
    return 0;
}
M16(SYSTEM, 6, GetSystemMSecCount, "") { return now_ms(); }
M16(SYSTEM, 7, Get80x87SaveSize, "") { return 94; }
M16(SYSTEM, 8, Save80x87State, "p") { fsave(a.c, a[0], true); return 0; }
M16(SYSTEM, 9, Restore80x87State, "p") { fsave(a.c, a[0], false); return 0; }
M16(SYSTEM, 20, A20_Proc, "w") { return 0; }

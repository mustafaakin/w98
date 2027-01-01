// DPMI 0.9 host for 16- and 32-bit clients.
#include "dpmi.h"
#include <cstdio>
#include <cstdlib>
#include <set>

namespace dos {
namespace dpmi {

Client* cl;
bool trace;

namespace {

constexpr int CPL = 3;
constexpr u32 IOPL3 = 0x3000;
constexpr int NLDT = 8192, FIRST = 16, NCB = 64;
constexpr u32 LOCK_SZ = 0x8000, RMSTK_SZ = 0x2000;

// Host area layout.
constexpr u32 O_GDT = 0, O_TSS = 0x400, O_IDT = 0x800, O_CODE = 0x1000, O_LOCK = 0x4000, O_LDT = 0x10000, HOST_SZ = 0x20000;
constexpr u16 G_CODE0 = 0x08, G_DATA0 = 0x10, G_TSS = 0x18, G_LDT = 0x20;

u32 host, gdt, idt, ldt, tss, code, lockb;
bool built;
std::vector<Client*> clients;
int next_id = 1;
u32 next_handle = 0x100;
DCpu rm_saved_sys;  // system registers before the first client

struct Slot { u8 kind; u16 owner; };
Slot slots[NLDT];
std::map<u16, u16> segmap;

u16 hcode, hstack, hldt;  // host selectors visible to clients
u16 rmseg; u32 rmbase;    // real-mode stubs and stack

// stub offsets in the host code segment
constexpr u32 S_INT = 0x000, S_EXC = 0x800, S_REXC = 0x900, S_MISC = 0xa00;
enum { M_RET, M_EXCRET, M_EXCRET2, M_RAW, M_SAVE, M_VENDOR, M_IRET, M_COUNT };
u32 misc(int i) { return S_MISC + i * 8; }
// real-mode stub offsets
constexpr u32 R_ENTER = 0x00, R_RET = 0x08, R_RAW = 0x10, R_SAVE = 0x18, R_EXIT = 0x20, R_MOUSE = 0x28, R_UP = 0x40, R_CB = 0x200;

// ---------------- descriptors ----------------
void put_desc(u32 a, u32 base, u32 limit, u8 acc, u8 fl) {
    if (limit > 0xfffff) { limit >>= 12; fl |= 0x80; } else fl &= 0x7f;
    s16w(a, limit); s16w(a + 2, base); s8w(a + 4, base >> 16); s8w(a + 5, acc);
    s8w(a + 6, (fl & 0xf0) | (limit >> 16 & 15)); s8w(a + 7, base >> 24);
}
u32 daddr(u16 sel) { return (sel & 4 ? ldt : gdt) + (sel & 0xfff8); }
u32 dbase(u32 a) { return m16(a + 2) | m8(a + 4) << 16 | u32(m8(a + 7)) << 24; }
u32 dlimit(u32 a) { u32 l = m16(a) | (m8(a + 6) & 15) << 16; return m8(a + 6) & 0x80 ? l << 12 | 0xfff : l; }
void dbase_set(u32 a, u32 b) { s16w(a + 2, b); s8w(a + 4, b >> 16); s8w(a + 7, b >> 24); }
void dlimit_set(u32 a, u32 l) {
    u8 f = m8(a + 6) & 0x70;
    if (l > 0xfffff) { l >>= 12; f |= 0x80; }
    s16w(a, l); s8w(a + 6, f | (l >> 16 & 15));
}
u8 ACC_DATA = 0x92 | CPL << 5, ACC_CODE = 0x9a | CPL << 5;
u16 mk(int i) { return i << 3 | 4 | CPL; }
int idx(u16 sel) { return sel >> 3; }

void reload(u16 sel) {
    if (!(C.cr0 & 1)) return;
    for (int i = 0; i < 6; i++) if ((C.s[i].sel | 3) == (sel | 3) && (C.s[i].sel & ~3)) {
        u8 acc = m8(daddr(sel) + 5);
        if (acc & 0x80) cpu_set_seg(i, C.s[i].sel);
    }
}
bool is_free(int i) { return slots[i].kind == D_FREE && !(m8(ldt + i * 8 + 5) & 0x80); }

}  // namespace

u16 sel_alloc(int n, int kind) {
    if (n < 1) return 0;
    for (int i = FIRST, run = 0; i < NLDT; i++) {
        run = is_free(i) ? run + 1 : 0;
        if (run == n) {
            int s = i - n + 1;
            for (int k = s; k <= i; k++) {
                slots[k] = {u8(kind), u16(cl ? cl->id : 0)};
                put_desc(ldt + k * 8, 0, 0, ACC_DATA, cl && cl->b32 ? 0x40 : 0);
            }
            return mk(s);
        }
    }
    return 0;
}
bool sel_valid(u16 sel) {
    if (!(sel & 4)) return false;
    int i = idx(sel);
    return slots[i].kind != D_FREE || (m8(ldt + i * 8 + 5) & 0x10);
}
u32 sel_base(u16 sel) { return dbase(daddr(sel)); }
u32 sel_limit(u16 sel) { return dlimit(daddr(sel)); }
u16 sel_attr(u16 sel) { return m16(daddr(sel) + 5); }
void sel_set(u16 sel, u32 base, u32 limit, u8 acc, bool big) {
    put_desc(daddr(sel), base, limit, (acc & 0x9f) | 0x10 | CPL << 5, big ? 0x40 : 0);
    reload(sel);
}
void sel_free(u16 sel) {
    int i = idx(sel);
    slots[i] = {};
    memset(P(ldt + i * 8), 0, 8);
    if (C.cr0 & 1) for (int s : {ES, DS, FS, GS}) if ((C.s[s].sel | 3) == (sel | 3)) cpu_set_seg(s, 0);
}
u16 sel_for_seg(u16 seg) {
    auto it = segmap.find(seg);
    if (it != segmap.end()) return it->second;
    u16 s = sel_alloc(1, D_FIXED);
    if (!s) return 0;
    slots[idx(s)].owner = 0;
    sel_set(s, u32(seg) << 4, 0xffff, 0x92, false);
    return segmap[seg] = s;
}
void set_seg_safe(int s, u16 sel) {
    if (!(sel & ~3)) { cpu_set_seg(s, sel); return; }
    if (!(sel & 4) && (sel | 7) > 0x3ff) { cpu_set_seg(s, 0); return; }
    cpu_set_seg(s, sel);
}

namespace {

// ---------------- mode switching ----------------
bool in_pm() { return C.cr0 & 1; }
u32 pm_flags(u32 f) { return (f & 0x240fd5) | IOPL3 | 2; }
u32 rm_flags(u32 f) { return (f & 0x0fd5) | 2; }

void enter_pm() {
    C.cr0 = (C.cr0 & ~0x8000000eu) | 0x13 | (cl && (cl->fpu & 2) ? 4 : 0);
    if (paging) { C.cr3 = page_dir(); C.cr0 |= 0x80000000u; }
    C.gdt = gdt; C.gdtl = 0x3ff; C.idt = idt; C.idtl = 0x7ff;
    C.ldt = G_LDT; C.ldtb = ldt; C.ldtl = NLDT * 8 - 1;
    C.tr = G_TSS; C.trb = tss; C.trl = 0x67;
    C.cpl = CPL; C.fl = pm_flags(C.fl);
    for (int i : {ES, DS, FS, GS}) cpu_set_seg(i, 0);
}
void enter_rm() {
    C.cr0 = (rm_saved_sys.cr0 & ~1u); C.cr3 = rm_saved_sys.cr3;
    C.gdt = rm_saved_sys.gdt; C.gdtl = rm_saved_sys.gdtl; C.idt = rm_saved_sys.idt; C.idtl = rm_saved_sys.idtl;
    C.ldt = rm_saved_sys.ldt; C.ldtb = rm_saved_sys.ldtb; C.ldtl = rm_saved_sys.ldtl;
    C.tr = rm_saved_sys.tr; C.trb = rm_saved_sys.trb; C.trl = rm_saved_sys.trl;
    C.cpl = 0; C.fl = rm_flags(C.fl);
    for (int i = 0; i < 6; i++) cpu_set_real_seg(i, 0);
}
void restore(const DCpu& s) {
    Cpu* f = C.fpu; u32 cr2 = C.cr2;
    C = s; C.fpu = f; C.cr2 = cr2; C.halted = false;
    if (in_pm()) {
        C.cr0 = (C.cr0 & ~4u) | (cl && (cl->fpu & 2) ? 4 : 0);
        if (paging) { C.cr3 = page_dir(); C.cr0 |= 0x80000000u; }
        for (int i : {ES, DS, FS, GS}) {
            u16 v = C.s[i].sel;
            if ((v & 4) && !sel_valid(v)) cpu_set_seg(i, 0);
            else if (v & ~3) { if (m8(daddr(v) + 5) & 0x80) cpu_set_seg(i, v); }
        }
    }
}

// stack helpers on the current stack
u32 sp_get() { return C.s[SS].big ? C.r[ESP] : C.sp(); }
void sp_set(u32 v) { if (C.s[SS].big) C.r[ESP] = v; else C.w(ESP, v); }
int wsz() { return cl->b32 ? 4 : 2; }
u32 stk(u32 o) { return C.s[SS].base + (C.s[SS].big ? sp_get() + o : u16(sp_get() + o)); }
u32 sget(u32 o) { return cl->b32 ? l32(stk(o)) : l16(stk(o)); }
void sput(u32 o, u32 v) { if (cl->b32) l32w(stk(o), v); else l16w(stk(o), v); }
void push(u32 v) { sp_set(sp_get() - wsz()); sput(0, v); }
void rpush(u16 v) { C.w(ESP, C.sp() - 2); s16w(C.at(SS, C.sp()), v); }
void jump(u16 sel, u32 o) { cpu_set_seg(CS, sel); C.eip = o; }
void rjump(u32 f) { cpu_set_real_seg(CS, f >> 16); C.eip = f & 0xffff; }
u32 rfar(u32 o) { return farp(rmseg, o); }

// ---------------- transition frames ----------------
enum { F_DOWN, F_UP, F_IRQ, F_EXC };
struct Frame {
    int type;
    int owner;
    DCpu saved;
    bool locked = false;
    std::function<void(Frame&)> cont;
    u32 a = 0, b = 0;
};
std::vector<Frame> frames;
struct Sync { bool* done; int id; };
std::vector<Sync> syncs;

// State of the "other" mode for raw switches.
u16 other_rm_ss, other_rm_sp;
u16 other_pm_ss; u32 other_pm_sp;

void rm_stack(u16& ss, u16& sp) {
    for (size_t i = frames.size(); i-- > 0;) if (frames[i].type == F_UP) {
        ss = frames[i].saved.s[SS].sel; sp = (frames[i].saved.sp() - 0x20) & ~1; return;
    }
    if (other_rm_ss && other_rm_ss != rmseg) { ss = other_rm_ss; sp = (other_rm_sp - 0x20) & ~1; return; }
    ss = rmseg; sp = RMSTK_SZ - 0x10;
}

bool on_locked() {
    for (size_t i = frames.size(); i-- > 0;) if (frames[i].locked) return true;
    return false;
}
// Choose the protected-mode stack for an interrupt, exception or callback.
void lock_stack(const DCpu& from) {
    bool pm = from.cr0 & 1;
    if (on_locked()) {
        if (pm) { cpu_set_seg(SS, from.s[SS].sel); C.r[ESP] = from.r[ESP]; return; }
        for (size_t i = frames.size(); i-- > 0;) if (frames[i].type == F_DOWN) {
            cpu_set_seg(SS, frames[i].saved.s[SS].sel); C.r[ESP] = frames[i].saved.r[ESP]; sp_set(sp_get() - 0x20); return;
        }
    }
    cpu_set_seg(SS, hstack); C.r[ESP] = LOCK_SZ - 0x10;
}

void pop_to(size_t i) { frames.resize(i); }
int top(int t1, int t2 = -1) {
    for (size_t i = frames.size(); i-- > 0;) if (frames[i].type == t1 || frames[i].type == t2) return i;
    return -1;
}

// ---------------- real-mode calls ----------------
const int RMAP[8] = {EDI, ESI, EBP, -1, EBX, EDX, ECX, EAX};
void rc_read(u32 a, RmRegs& r) {
    for (int i = 0; i < 8; i++) if (RMAP[i] >= 0) r.r[RMAP[i]] = l32(a + i * 4);
    u16* f[] = {&r.fl, &r.es, &r.ds, &r.fs, &r.gs, &r.ip, &r.cs, &r.sp, &r.ss};
    for (int i = 0; i < 9; i++) *f[i] = l16(a + 0x20 + i * 2);
}
void rc_write(u32 a, const RmRegs& r, bool full) {
    for (int i = 0; i < 8; i++) if (RMAP[i] >= 0) l32w(a + i * 4, r.r[RMAP[i]]);
    l16w(a + 0x20, r.fl); l16w(a + 0x22, r.es); l16w(a + 0x24, r.ds); l16w(a + 0x26, r.fs); l16w(a + 0x28, r.gs);
    if (full) { l16w(a + 0x2a, r.ip); l16w(a + 0x2c, r.cs); l16w(a + 0x2e, r.sp); l16w(a + 0x30, r.ss); }
}

enum { K_INT, K_FAR, K_IRET };
void terminate(u16 ax, bool from_pm);

// Switch to real mode and run `target`. `cont` runs back in protected mode with the result in `out`.
RmRegs last_rm;
bool held;
void go_down(int kind, u32 target, const RmRegs& r, const std::vector<u16>& args, std::function<void(Frame&)> cont) {
    u16 ss = r.ss, sp = r.sp;
    if (!ss && !sp) rm_stack(ss, sp);
    Frame f{F_DOWN, cl->id, C};
    f.cont = std::move(cont);
    frames.push_back(std::move(f));
    enter_rm();
    rm_load(r);
    cpu_set_real_seg(SS, ss); C.r[ESP] = sp;
    for (size_t i = args.size(); i-- > 0;) rpush(args[i]);
    u32 fl = rm_flags(r.fl);
    if (kind != K_FAR) { rpush(fl); fl &= ~(IF | TF); }
    rpush(rmseg); rpush(R_RET);
    C.fl = fl;
    rjump(target);
}
void rm_returned() {
    int i = top(F_DOWN);
    if (i < 0) fatal("dpmi: stray return from real mode");
    rm_store(last_rm);
    Frame f = std::move(frames[i]);
    pop_to(i);
    restore(f.saved);
    if (f.cont) f.cont(f);
    if (held) { held = false; cpu_stop(); }
}

bool run_sync(int kind, u32 target, RmRegs& r) {
    bool done = false, ok = false;
    int id = cl->id;
    RmRegs res;
    syncs.push_back({&done, id});
    go_down(kind, target, r, {}, [&](Frame&) { res = last_rm; done = ok = true; cpu_stop(); });
    mach_run_until(done);
    for (size_t i = 0; i < syncs.size(); i++) if (syncs[i].done == &done) { syncs.erase(syncs.begin() + i); break; }
    if (!ok) return false;
    r = res;
    return true;
}

// ---------------- vectors ----------------
bool is_irq(u8 v) { return (v >= 8 && v <= 0x0f) || (v >= 0x70 && v <= 0x77); }
const u8 UPV[] = {8, 9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x1c, 0x23, 0x24};
constexpr int NUP = sizeof UPV;
u32 up_prev[NUP];
bool up_on[NUP];
int up_idx(u8 v) { for (int i = 0; i < NUP; i++) if (UPV[i] == v) return i; return -1; }
u32 up_far(int i) { return rfar(R_UP + i * 8); }
Far def_vec(u8 v) { return {hcode, S_INT + v * 8}; }
Far def_exc(u8 v) { return {hcode, S_EXC + v * 8}; }
bool hooked(u8 v) { return !(cl->vec[v] == def_vec(v)); }

u32 real_vec(u8 v) {
    int i = up_idx(v);
    if (i >= 0 && up_on[i] && ivt(v) == up_far(i)) return up_prev[i];
    return ivt(v);
}
void up_sync(u8 v) {
    int i = up_idx(v); if (i < 0) return;
    bool want = cl && hooked(v);
    if (want && !up_on[i]) { up_prev[i] = ivt(v); ivt_set(v, up_far(i)); up_on[i] = true; }
    else if (!want && up_on[i]) { if (ivt(v) == up_far(i)) ivt_set(v, up_prev[i]); up_on[i] = false; }
}

}  // namespace

u32 new_handle() { return next_handle++; }
void sel_move(u16 sel, u32 base) { dbase_set(daddr(sel), base); reload(sel); }
bool rm_call(u8 vec, RmRegs& r) { return run_sync(K_INT, real_vec(vec), r); }
bool rm_farcall(u32 t, RmRegs& r) { return run_sync(K_FAR, t, r); }
void set_vec(u8 v, Far f) { cl->vec[v] = f; up_sync(v); }
Far get_vec(u8 v) { return cl->vec[v]; }

// ---------------- DOS memory ----------------
static int nsel_for(u16 paras) { return cl->b32 ? 1 : std::max(1, (paras + 0xfff) >> 12); }
static void map_dos(DosBlk& b) {
    u32 bytes = std::max<u32>(b.paras * 16u, 16);
    for (int i = 0; i < b.nsel; i++) {
        u32 o = i * 0x10000, l = bytes - o;
        if (i && l > 0x10000) l = 0x10000;
        sel_set(b.sel + i * 8, (u32(b.seg) << 4) + o, l - 1, 0x92, cl->b32);
    }
}
DosBlk* dos_find(u16 sel) {
    for (auto& b : cl->dos) if ((b.sel | 3) == (sel | 3)) return &b;
    return nullptr;
}
u16 dos_block(u16 paras, u16* sel, u16* largest) {
    int n = nsel_for(paras);
    u16 s = sel_alloc(n, D_DOS);
    if (!s) { *largest = 0; return 0; }
    u16 seg = dos_alloc(paras, largest);
    if (!seg) { for (int i = 0; i < n; i++) sel_free(s + i * 8); return 0; }
    DosBlk b{seg, paras, s, u16(n)};
    map_dos(b); cl->dos.push_back(b); *sel = s;
    return seg;
}
bool dos_unblock(u16 sel) {
    for (size_t i = 0; i < cl->dos.size(); i++) if ((cl->dos[i].sel | 3) == (sel | 3)) {
        DosBlk b = cl->dos[i];
        cl->dos.erase(cl->dos.begin() + i);
        for (int k = 0; k < b.nsel; k++) sel_free(b.sel + k * 8);
        return dos_free(b.seg);
    }
    return false;
}
bool dos_reblock(u16 sel, u16 paras, u16* largest) {
    DosBlk* b = dos_find(sel);
    if (!b) return false;
    int n = nsel_for(paras);
    for (int i = b->nsel; i < n; i++) if (!is_free(idx(b->sel) + i)) { *largest = b->nsel * 0x1000; return false; }
    if (!dos_resize(b->seg, paras, largest)) return false;
    for (int i = n; i < b->nsel; i++) sel_free(b->sel + i * 8);
    for (int i = b->nsel; i < n; i++) slots[idx(b->sel) + i] = {D_DOS, u16(cl->id)};
    b->paras = paras; b->nsel = n; map_dos(*b);
    return true;
}

namespace {

// ---------------- interrupt delivery ----------------
void int31_traced();

void pm_iret() {
    int w = wsz();
    u32 ip = sget(0); u16 cs = sget(w); u32 fl = sget(2 * w);
    sp_set(sp_get() + 3 * w);
    C.fl = pm_flags(cl->b32 ? fl : (C.fl & 0xffff0000) | fl);
    jump(cs, ip);
}
void reflect(u8 v) {
    RmRegs r;
    memcpy(r.r, C.r, 32);
    r.fl = C.fl;
    go_down(K_INT, real_vec(v), r, {}, [](Frame&) {
        for (int i = 0; i < 8; i++) if (i != ESP) C.r[i] = last_rm.r[i];
        C.fl = (C.fl & ~(STATUS_FLAGS | DF)) | (last_rm.fl & (STATUS_FLAGS | DF));
    });
}

bool vendor_lookup(u32 name) {
    std::string s = lstr(name, 64);
    if (trace || dos_trace) logf("dpmi: vendor API '%s'", s.c_str());
    if (s != "MS-DOS") return false;
    cpu_set_seg(ES, hcode); setoff(EDI, misc(M_VENDOR));
    return true;
}

// Default protected-mode handler; C is at the return point.
void default_int(u8 v) {
    switch (v) {
    case 0x31: int31_traced(); return;
    case 0x21:
        if (C.ah() == 0x4c) { terminate(C.ax(), true); return; }
        break;
    case 0x20: if (xlate_on()) { terminate(0x4c00, true); return; } break;
    case 0x2f:
        if (C.ax() == 0x1686) { C.w(EAX, 0); return; }
        if (C.ax() == 0x168a) { if (vendor_lookup(ptr(DS, ESI))) C.l(EAX, 0); return; }
        if (C.ax() == 0x1680) { emu_idle(200000); C.l(EAX, 0); return; }
        break;
    case 0x23: return;
    case 0x24: C.l(EAX, 3); return;
    }
    if (trace && !is_irq(v) && v != 0x1c) logf("dpmi: reflect int %02x ax=%04x bx=%04x cx=%04x dx=%04x", v, C.ax(), C.bx(), C.cx(), C.dx());
    if (xlate_on() && xlate(v)) return;
    reflect(v);
}

void call_handler(u8 v, bool hw) {
    Far h = cl->vec[v];
    if (!hooked(v)) { default_int(v); return; }
    u32 fl = C.fl;
    if (hw || v == 0x1c || v == 0x23 || v == 0x24) {
        Frame f{F_IRQ, cl->id, C, true};
        bool nested = on_locked();
        if (!nested) {
            frames.push_back(f);
            cpu_set_seg(SS, hstack); C.r[ESP] = LOCK_SZ - 0x10;
            push(fl); push(hcode); push(misc(M_RET));
        } else { push(fl); push(C.s[CS].sel); push(C.eip); }
    } else { push(fl); push(C.s[CS].sel); push(C.eip); }
    if (hw || v < 8) C.fl &= ~IF;
    C.fl &= ~TF;
    jump(h.sel, h.off);
}

// Real-mode interrupt reflected up to a protected-mode handler.
void go_up(Far h, std::function<void(Frame&)> setup, std::function<void(Frame&)> cont) {
    Frame f{F_UP, cl->id, C, true};
    f.cont = std::move(cont);
    DCpu from = C;
    // Segment registers of the interrupted protected-mode context.
    int d = top(F_DOWN);
    DCpu ctx = d >= 0 ? frames[d].saved : DCpu{};
    enter_pm();
    if (d >= 0) for (int i : {ES, DS, FS, GS}) if (sel_valid(ctx.s[i].sel) && (sel_attr(ctx.s[i].sel) & 0x80)) cpu_set_seg(i, ctx.s[i].sel);
    lock_stack(from);
    frames.push_back(std::move(f));
    push(C.fl); push(hcode); push(misc(M_RET));
    C.fl &= ~(IF | TF);
    if (setup) setup(frames.back());
    jump(h.sel, h.off);
}

void pm_returned() {
    int i = top(F_UP, F_IRQ);
    if (i < 0) fatal("dpmi: stray return to host");
    Frame f = std::move(frames[i]);
    pop_to(i);
    if (f.type == F_IRQ) {
        u32 r[8]; memcpy(r, C.r, 32);
        DSeg s[6]; memcpy(s, C.s, sizeof s);
        restore(f.saved);
        for (int k = 0; k < 8; k++) if (k != ESP) C.r[k] = r[k];
        for (int k : {ES, DS, FS, GS}) C.s[k] = s[k];
        return;
    }
    if (f.cont) f.cont(f); else restore(f.saved);
}

void upcall(int i) {
    u8 v = UPV[i];
    if (!cl || !hooked(v) || !up_on[i]) { rjump(up_prev[i]); return; }
    go_up(cl->vec[v], nullptr, [v](Frame& f) {
        u32 r[8]; memcpy(r, C.r, 32);
        restore(f.saved);
        if (v == 0x23 || v == 0x24) for (int k = 0; k < 8; k++) if (k != ESP) C.r[k] = r[k];
        // IRET
        u32 a = C.at(SS, C.sp());
        u16 ip = m16(a), cs = m16(a + 2), fl = m16(a + 4);
        C.w(ESP, C.sp() + 6); C.fl = rm_flags(fl);
        rjump(farp(cs, ip));
    });
}

// ---------------- callbacks ----------------
struct Rmcb { bool used; int owner; Far proc, regs; u16 ssel; };
Rmcb cbs[NCB];
void rmcb_enter(int i) {
    Rmcb& c = cbs[i];
    if (!c.used || !cl) fatal("dpmi: call to freed real-mode callback %d", i);
    RmRegs r; rm_store(r);
    r.ip = C.eip - 4; r.cs = C.s[CS].sel; r.sp = C.sp(); r.ss = C.s[SS].sel;
    u32 a = sel_base(c.regs.sel) + c.regs.off;
    rc_write(a, r, true); l32w(a + 0xc, 0);
    sel_set(c.ssel, u32(r.ss) << 4, 0xffff, 0x92, false);
    go_up(c.proc, [&](Frame&) {
        cpu_set_seg(DS, c.ssel); C.r[ESI] = r.sp;
        cpu_set_seg(ES, c.regs.sel); C.r[EDI] = c.regs.off;
    }, [](Frame& f) {
        RmRegs o; rc_read(ptr(ES, EDI), o);
        restore(f.saved);
        rm_load(o);
        C.fl = rm_flags(o.fl);
        cpu_set_real_seg(SS, o.ss); C.r[ESP] = o.sp;
        rjump(farp(o.cs, o.ip));
    });
}

Far mouse_cb; int mouse_owner;
void mouse_enter() {
    if (!cl || cl->id != mouse_owner) { C.eip = R_MOUSE + 4; return; }
    go_up(mouse_cb, [](Frame&) { sp_set(sp_get() + wsz()); }, [](Frame& f) { restore(f.saved); C.eip = R_MOUSE + 4; });
}

// ---------------- exceptions ----------------
void dump(const char* what, u8 v, u32 err) {
    logf("dpmi: %s %02x err=%04x at %04x:%08x (lin %08x) cr2=%08x", what, v, err, C.s[CS].sel, C.eip, C.at(CS, C.eip), C.cr2);
    logf("  eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ebp=%08x esp=%08x fl=%08x", C.r[0], C.r[3], C.r[1], C.r[2], C.r[6], C.r[7], C.r[5], C.r[4], C.fl);
    static const char* n[] = {"es", "cs", "ss", "ds", "fs", "gs"};
    for (int i = 0; i < 6; i++) logf("  %s=%04x base=%08x limit=%08x attr=%04x", n[i], C.s[i].sel, C.s[i].base, C.s[i].limit, C.s[i].attr);
    std::string s; char b[4]; u8 code_[24]; lread(C.at(CS, C.eip), code_, 24);
    for (u8 x : code_) { snprintf(b, 4, "%02x ", x); s += b; }
    logf("  code: %s", s.c_str());
    s.clear();
    for (int i = 0; i < 12; i++) { char t[12]; snprintf(t, 12, "%x ", sget(i * wsz())); s += t; }
    logf("  stack: %s", s.c_str());
}

void default_exc(u8 v, u32 err) {
    if (v <= 5 || v == 7) {
        if (v == 0 && ivt(0) == int_default(0)) { dump("divide error", v, err); fatal("dpmi: divide error"); }
        if (hooked(v)) { call_handler(v, false); return; }
        if (v == 7) { dump("no FPU", v, err); fatal("dpmi: unhandled FPU exception"); }
        reflect(v); return;
    }
    dump("unhandled exception", v, err);
    fatal("dpmi: unhandled exception %02x", v);
}

void exc_enter(u8 v, u32 err) {
    if (trace) dump("exception", v, err);
    if (cl->exc[v] == def_exc(v)) { default_exc(v, err); return; }
    int depth = 0; for (auto& f : frames) depth += f.type == F_EXC;
    if (depth > 8) { dump("recursive exception", v, err); fatal("dpmi: recursive exception %02x", v); }
    Frame f{F_EXC, cl->id, C, true};
    f.a = v;
    lock_stack(f.saved);
    frames.push_back(f);
    const DCpu& s = f.saved;
    // DPMI 1.0 extended frame above the classic one.
    u32 ext[14] = {misc(M_EXCRET2), hcode, err, s.eip, s.s[CS].sel, s.fl, s.r[ESP], s.s[SS].sel,
                   s.s[ES].sel, s.s[DS].sel, s.s[FS].sel, s.s[GS].sel, C.cr2, 0};
    if (!cl->b32) { ext[0] = farp(hcode, misc(M_EXCRET2)); ext[1] = 0; }
    sp_set(sp_get() - 0x58);
    u32 base = stk(0);
    u8 z[0x20] = {};
    lwrite(base, z, 0x20);
    lwrite(base + 0x20, ext, sizeof ext);
    u32 fr[8] = {misc(M_EXCRET), hcode, err, s.eip, s.s[CS].sel, s.fl, s.r[ESP], s.s[SS].sel};
    for (int i = 0; i < 8; i++) sput(i * wsz(), fr[i]);
    C.fl &= ~(IF | TF);
    jump(cl->exc[v].sel, cl->exc[v].off);
}
void exc_leave(u32 ip, u16 cs, u32 fl, u32 sp, u16 ss) {
    int i = top(F_EXC);
    if (i < 0) fatal("dpmi: stray exception return");
    u32 old = frames[i].saved.fl;
    pop_to(i);
    C.fl = pm_flags(cl->b32 ? fl : (old & 0xffff0000) | fl);
    cpu_set_seg(SS, ss); C.r[ESP] = sp;
    jump(cs, ip);
}
void exc_return() {
    int w = wsz();
    exc_leave(sget(w), sget(2 * w), sget(3 * w), sget(4 * w), sget(5 * w));
}
void exc_return2() {
    u32 a = stk(0) - 8;
    cpu_set_seg(ES, l16(a + 0x20)); cpu_set_seg(DS, l16(a + 0x24)); cpu_set_seg(FS, l16(a + 0x28)); cpu_set_seg(GS, l16(a + 0x2c));
    exc_leave(l32(a + 0xc), l16(a + 0x10), l32(a + 0x14), l32(a + 0x18), l16(a + 0x1c));
}
void exc_default_stub(u8 v) {
    int w = wsz();
    u32 err = sget(2 * w);
    exc_leave(sget(3 * w), sget(4 * w), sget(5 * w), sget(6 * w), sget(7 * w));
    default_exc(v, err);
}

// Privileged instructions that clients commonly execute.
bool emulate_priv() {
    u32 a = C.at(CS, C.eip); u8 b[8]; lread(a, b, 8);
    int n = 0; bool o32 = C.s[CS].big;
    while (n < 4 && (b[n] == 0x66 || b[n] == 0x26 || b[n] == 0x2e || b[n] == 0x36 || b[n] == 0x3e || b[n] == 0x64 || b[n] == 0x65 || b[n] == 0xf0)) { if (b[n] == 0x66) o32 = !o32; n++; }
    u8 op = b[n];
    if (op == 0xf4) { C.eip += n + 1; if (C.fl & IF) { C.halted = true; cpu_stop(); } return true; }
    if (op == 0xfa) { C.fl &= ~IF; C.eip += n + 1; return true; }
    if (op == 0xfb) { C.fl |= IF; C.eip += n + 1; return true; }
    if (op != 0x0f) return false;
    u8 o2 = b[n + 1], m = b[n + 2]; int r = (m >> 3) & 7, g = m & 7;
    switch (o2) {
    case 0x06: case 0x08: case 0x09: C.eip += n + 2; return true;
    case 0x20: C.r[g] = r == 0 ? C.cr0 : r == 2 ? C.cr2 : r == 3 ? C.cr3 : r == 4 ? C.cr4 : 0; C.eip += n + 3; return true;
    case 0x22: if (r == 0) cl->fpu = (C.r[g] >> 1) & 3, C.cr0 = (C.cr0 & ~4u) | (C.r[g] & 4); C.eip += n + 3; return true;
    case 0x21: C.r[g] = C.dr[r]; C.eip += n + 3; return true;
    case 0x23: C.dr[r] = C.r[g]; C.eip += n + 3; return true;
    case 0x32: C.r[EAX] = C.r[EDX] = 0; C.eip += n + 2; return true;
    case 0x30: C.eip += n + 2; return true;
    }
    return false;
}

bool int_hook_fn(u8 v, int kind, u32 err, bool haserr) {
    if (!cl || C.idt != idt) return false;
    if (kind == 1 && (v == 1 || v == 3 || v == 4)) kind = 2;
    if (kind == 2) {
        if (v == 13 && !err && emulate_priv()) return true;
        exc_enter(v, haserr ? err : 0);
        return true;
    }
    call_handler(v, kind == 1);
    return true;
}

// Host stubs are meant to be atomic: an interrupt taken between a handler's IRET and the stub that
// collects its result would run on a stack the client considers free.
bool irq_hold() {
    if (!cl) return false;
    bool h = in_pm() ? (C.idt == idt && C.s[CS].sel == hcode) : (C.s[CS].sel == rmseg && C.eip < 0x400);
    if (h) held = true;
    return h;
}

// ---------------- raw mode switch ----------------
void raw_to_rm() {
    u16 ds = C.ax(), es = C.cx(), ss = C.dx(), cs = C.si(), sp = C.bx(), ip = C.di();
    other_pm_ss = C.s[SS].sel; other_pm_sp = C.r[ESP];
    other_rm_ss = 0;
    enter_rm();
    cpu_set_real_seg(DS, ds); cpu_set_real_seg(ES, es); cpu_set_real_seg(SS, ss);
    C.r[ESP] = sp; rjump(farp(cs, ip));
}
void raw_to_pm() {
    if (!cl) fatal("dpmi: raw switch without a client");
    u16 ds = C.ax(), es = C.cx(), ss = C.dx(), cs = C.si();
    u32 sp = off(EBX), ip = off(EDI);
    other_rm_ss = C.s[SS].sel; other_rm_sp = C.sp();
    enter_pm();
    set_seg_safe(DS, ds); set_seg_safe(ES, es); cpu_set_seg(SS, ss);
    C.r[ESP] = sp; jump(cs, ip);
}
void save_state() {
    bool pm = in_pm();
    u32 a = pm ? ptr(ES, EDI) : C.at(ES, C.di());
    if (C.al() == 0) {
        if (pm) { l16w(a, other_rm_ss); l32w(a + 2, other_rm_sp); }
        else { l16w(a, other_pm_ss); l32w(a + 2, other_pm_sp); }
    } else if (C.al() == 1) {
        if (pm) { other_rm_ss = l16(a); other_rm_sp = l32(a + 2); }
        else { other_pm_ss = l16(a); other_pm_sp = l32(a + 2); }
    }
}

// ---------------- int 31h ----------------
void err31(u16 e) { C.w(EAX, e); C.flag(CF, true); }

bool modifiable(u16 sel) {
    if (!sel_valid(sel)) return false;
    return slots[idx(sel)].kind != D_HOST;
}
bool code_ok(u16 sel) { return (sel | 3) == (hcode | 3) || sel_valid(sel); }

bool acc_ok(u8 acc) { return acc & 0x10; }
u8 acc_fix(u8 acc) { return (acc & 0x9f) | CPL << 5; }

void translate(int kind) {
    u32 a = ptr(ES, EDI);
    RmRegs r; rc_read(a, r);
    u16 n = C.cx();
    if (n > 0x400) return err31(0x8021);
    std::vector<u16> args(n);
    for (int i = 0; i < n; i++) args[i] = l16(stk(i * 2));
    u8 v = C.bl();
    if (trace && (kind != K_INT || (v != 0x16 && v != 0x33 && v != 0x1a)))
        logf("dpmi: rm %s %02x %04x:%04x ax=%04x bx=%04x cx=%04x dx=%04x ds=%04x es=%04x fl=%04x", kind == K_INT ? "int" : "call", v, r.cs, r.ip,
             u16(r.r[EAX]), u16(r.r[EBX]), u16(r.r[ECX]), u16(r.r[EDX]), r.ds, r.es, r.fl);
    u32 target = kind == K_INT ? real_vec(v) : farp(r.cs, r.ip);
    if (kind == K_INT && v == 0x21 && (r.r[EAX] >> 8 & 0xff) == 0x4c && dos_psp() == cl->psp) { terminate(r.r[EAX], true); return; }
    if (kind == K_INT && v == 0x2f && u16(r.r[EAX]) == 0x1686) return;
    go_down(kind, target, r, args, [a](Frame&) { rc_write(a, last_rm, false); });
}

u32 mem_new(u32 size, u32& h) {
    u32 a = ext_alloc(size);
    if (!a) return 0;
    memset(P(a), 0, ext_size(a));
    h = next_handle++; cl->mem[h] = a;
    return a;
}

void int31() {
    u16 fn = C.ax(), bx = C.bx();
    C.flag(CF, false);
    u32 edi = ptr(ES, EDI);
    if ((fn == 0x0401 || (fn >= 0x0500 && fn <= 0x050b)) && page_api(fn)) return;
    switch (fn) {
    case 0x0000: {
        if (!C.cx()) return err31(0x8021);
        u16 s = sel_alloc(C.cx()); if (!s) return err31(0x8011);
        C.w(EAX, s); return;
    }
    case 0x0001:
        if (!modifiable(bx)) return err31(0x8022);
        if (slots[idx(bx)].kind == D_FIXED) return;
        sel_free(bx); return;
    case 0x0002: { u16 s = sel_for_seg(bx); if (!s) return err31(0x8011); C.w(EAX, s); return; }
    case 0x0003: C.w(EAX, 8); return;
    case 0x0004: case 0x0005: return;
    case 0x0006:
        if (!sel_valid(bx) && !((bx & ~3) && !(bx & 4) && bx < 0x400)) return err31(0x8022);
        setpair(ECX, EDX, sel_base(bx)); return;
    case 0x0007:
        if (!modifiable(bx)) return err31(0x8022);
        dbase_set(daddr(bx), pair(ECX, EDX)); reload(bx); return;
    case 0x0008: {
        if (!modifiable(bx)) return err31(0x8022);
        u32 l = pair(ECX, EDX);
        if (l > 0xfffff) l |= 0xfff;
        dlimit_set(daddr(bx), l); reload(bx); return;
    }
    case 0x0009: {
        if (!modifiable(bx)) return err31(0x8022);
        if (!acc_ok(C.cl())) return err31(0x8021);
        u32 a = daddr(bx);
        s8w(a + 5, acc_fix(C.cl())); s8w(a + 6, (C.ch() & 0xd0) | (m8(a + 6) & 15));
        reload(bx); return;
    }
    case 0x000a: {
        if (!sel_valid(bx)) return err31(0x8022);
        u16 s = sel_alloc(); if (!s) return err31(0x8011);
        memcpy(P(daddr(s)), P(daddr(bx)), 8); s8w(daddr(s) + 5, ACC_DATA);
        C.w(EAX, s); return;
    }
    case 0x000b:
        if (!sel_valid(bx)) return err31(0x8022);
        lwrite(edi, P(daddr(bx)), 8); return;
    case 0x000c: {
        if (!modifiable(bx)) return err31(0x8022);
        u8 d[8]; lread(edi, d, 8);
        if (!acc_ok(d[5])) return err31(0x8021);
        d[5] = acc_fix(d[5]); d[6] &= 0xdf;
        memcpy(P(daddr(bx)), d, 8); reload(bx); return;
    }
    case 0x000d: {
        if (!(bx & 4) || idx(bx) >= FIRST) return err31(0x8022);
        if (!is_free(idx(bx))) return err31(0x8011);
        slots[idx(bx)] = {D_USER, u16(cl->id)};
        put_desc(daddr(bx), 0, 0, ACC_DATA, cl->b32 ? 0x40 : 0); return;
    }
    case 0x000e: case 0x000f:
        for (int i = 0; i < C.cx(); i++) {
            u32 e = edi + i * 10; u16 s = l16(e);
            if (fn == 0xe) { if (!sel_valid(s)) { C.w(ECX, i); return err31(0x8022); } lwrite(e + 2, P(daddr(s)), 8); }
            else {
                if (!modifiable(s)) { C.w(ECX, i); return err31(0x8022); }
                u8 d[8]; lread(e + 2, d, 8);
                if (!acc_ok(d[5])) { C.w(ECX, i); return err31(0x8021); }
                d[5] = acc_fix(d[5]); memcpy(P(daddr(s)), d, 8); reload(s);
            }
        }
        return;

    case 0x0100: {
        u16 s, big = 0, seg = dos_block(bx, &s, &big);
        if (!seg) { C.w(EBX, big); return err31(8); }
        C.w(EAX, seg); C.w(EDX, s); return;
    }
    case 0x0101:
        if (!dos_find(C.dx())) {
            // Some clients free the environment or a block allocated before entering.
            if (sel_valid(C.dx()) && sel_base(C.dx()) < 0x100000 && dos_free(sel_base(C.dx()) >> 4)) {
                if ((C.dx() | 3) == (cl->env_sel | 3)) { cl->env_seg = 0; s16w(lin(cl->psp, 0x2c), 0); }
                return;
            }
            return err31(0x8022);
        }
        if (!dos_unblock(C.dx())) return err31(9);
        return;
    case 0x0102: {
        u16 big = 0;
        if (!dos_find(C.dx())) {
            if (sel_valid(C.dx()) && sel_base(C.dx()) < 0x100000) {
                if (dos_resize(sel_base(C.dx()) >> 4, bx, &big)) return;
                C.w(EBX, big); return err31(8);
            }
            return err31(0x8022);
        }
        if (!dos_reblock(C.dx(), bx, &big)) { C.w(EBX, big); return err31(8); }
        return;
    }

    case 0x0200: setpair(ECX, EDX, real_vec(C.bl())); return;
    case 0x0201: {
        u8 v = C.bl(); int i = up_idx(v); u32 f = pair(ECX, EDX);
        if (i >= 0 && up_on[i] && ivt(v) == up_far(i)) up_prev[i] = f;
        else ivt_set(v, f);
        return;
    }
    case 0x0202: case 0x0210:
        if (C.bl() > 31) return err31(0x8021);
        C.w(ECX, cl->exc[C.bl()].sel); setoff(EDX, cl->exc[C.bl()].off); return;
    case 0x0203: case 0x0212:
        if (C.bl() > 31) return err31(0x8021);
        if (!code_ok(C.cx())) return err31(0x8022);
        cl->exc[C.bl()] = {C.cx(), off(EDX)}; return;
    case 0x0211:
        if (C.bl() > 31) return err31(0x8021);
        C.w(ECX, cl->rexc[C.bl()].sel); setoff(EDX, cl->rexc[C.bl()].off); return;
    case 0x0213:
        if (C.bl() > 31) return err31(0x8021);
        cl->rexc[C.bl()] = {C.cx(), off(EDX)}; return;
    case 0x0204: C.w(ECX, cl->vec[C.bl()].sel); setoff(EDX, cl->vec[C.bl()].off); return;
    case 0x0205:
        if (!code_ok(C.cx())) return err31(0x8022);
        set_vec(C.bl(), {C.cx(), off(EDX)}); return;

    case 0x0300: return translate(K_INT);
    case 0x0301: return translate(K_FAR);
    case 0x0302: return translate(K_IRET);
    case 0x0303: {
        for (int i = 0; i < NCB; i++) if (!cbs[i].used) {
            u16 s = sel_alloc(1, D_HOST); if (!s) return err31(0x8015);
            cbs[i] = {true, cl->id, {C.s[DS].sel, off(ESI)}, {C.s[ES].sel, off(EDI)}, s};
            setpair(ECX, EDX, rfar(R_CB + i * 4)); return;
        }
        return err31(0x8015);
    }
    case 0x0304: {
        u32 o = C.dx() - R_CB;
        if (C.cx() != rmseg || o >= NCB * 4 || (o & 3) || !cbs[o / 4].used) return err31(0x8024);
        sel_free(cbs[o / 4].ssel); cbs[o / 4].used = false; return;
    }
    case 0x0305:
        C.w(EAX, 8); C.w(EBX, rmseg); C.w(ECX, R_SAVE); C.w(ESI, hcode); setoff(EDI, misc(M_SAVE)); return;
    case 0x0306:
        C.w(EBX, rmseg); C.w(ECX, R_RAW); C.w(ESI, hcode); setoff(EDI, misc(M_RAW)); return;

    case 0x0400: C.w(EAX, 0x005a); C.w(EBX, 3); C.l(ECX, 4); C.w(EDX, 0x0870); return;

    case 0x0500: {
        u32 big = ext_largest(), fr = ext_total_free() >> 12, tot = ext_total() >> 12;
        u32 v[12] = {big, big >> 12, big >> 12, tot, fr, fr, tot, fr, 0, ~0u, ~0u, ~0u};
        lwrite(edi, v, 48); return;
    }
    case 0x0501: {
        u32 n = pair(EBX, ECX), h;
        if (!n) return err31(0x8021);
        u32 a = mem_new(n, h); if (!a) return err31(0x8012);
        setpair(EBX, ECX, a); setpair(ESI, EDI, h); return;
    }
    case 0x0502: {
        auto it = cl->mem.find(pair(ESI, EDI));
        if (it == cl->mem.end()) return err31(0x8023);
        ext_free(it->second); cl->mem.erase(it); return;
    }
    case 0x0503: {
        auto it = cl->mem.find(pair(ESI, EDI));
        if (it == cl->mem.end()) return err31(0x8023);
        u32 n = pair(EBX, ECX); if (!n) return err31(0x8021);
        u32 old = ext_size(it->second), a = ext_realloc(it->second, n);
        if (!a) return err31(0x8012);
        u32 now = ext_size(a); if (now > old) memset(P(a + old), 0, now - old);
        it->second = a;
        setpair(EBX, ECX, a); return;
    }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: case 0x0700: case 0x0701: case 0x0702: case 0x0703: return;
    case 0x0604: setpair(EBX, ECX, 4096); return;
    case 0x0800:
        if (pair(EBX, ECX) < 0x100000) return err31(0x8021);
        page_identity(pair(EBX, ECX), pair(ESI, EDI));
        return;  // identity mapped
    case 0x0801: return;
    case 0x0900: C.l(EAX, C.fl & IF ? 1 : 0); C.fl &= ~IF; return;
    case 0x0901: C.l(EAX, C.fl & IF ? 1 : 0); C.fl |= IF; cpu_stop(); return;
    case 0x0902: C.l(EAX, C.fl & IF ? 1 : 0); return;
    case 0x0a00: if (!vendor_lookup(ptr(DS, ESI))) return err31(0x8001); return;
    case 0x0b00: C.w(EBX, 0); return;
    case 0x0b01: case 0x0b03: return;
    case 0x0b02: C.w(EAX, 0); return;
    case 0x0e00: C.w(EAX, 0x44 | cl->fpu); return;
    case 0x0e01: cl->fpu = bx & 3; C.cr0 = (C.cr0 & ~4u) | (bx & 2 ? 4 : 0); return;
    }
    static std::set<u16> seen;
    if (fn >= 0x0504 && fn <= 0x050b && !trace && !dos_trace) return err31(0x8001);  // DOS/4GW probes these
    if (seen.insert(fn).second) logf("dpmi: unsupported int 31h ax=%04x", fn);
    err31(0x8001);
}

void int31_traced() {
    if (!trace) { int31(); return; }
    u16 fn = C.ax();
    if (fn >= 0x900 && fn <= 0x902) { int31(); return; }
    if ((fn < 0x300 || fn > 0x302) && (fn < 0x600 || fn > 0x603)) logf("dpmi %04x bx=%04x cx=%04x dx=%08x si=%08x di=%08x @%04x:%x", fn, C.bx(), C.cx(), C.r[EDX], C.r[ESI], C.r[EDI], C.s[CS].sel, C.eip);
    int31();
    if ((fn < 0x300 || fn > 0x302) && (fn < 0x600 || fn > 0x603) && in_pm()) logf("   -> %s ax=%04x bx=%04x cx=%04x dx=%08x", C.fl & CF ? "ERR" : "ok", C.ax(), C.bx(), C.cx(), C.r[EDX]);
}

// ---------------- setup and teardown ----------------
void stub(u32 at, const char* name, std::function<void()> fn) { cb_code(at, cb_new(name, std::move(fn))); }

void build() {
    if (built) return;
    built = true;
    host = ext_alloc_top(HOST_SZ);
    if (!host) fatal("dpmi: no extended memory");
    memset(P(host), 0, HOST_SZ);
    gdt = host + O_GDT; tss = host + O_TSS; idt = host + O_IDT; code = host + O_CODE; lockb = host + O_LOCK; ldt = host + O_LDT;
    put_desc(gdt + G_CODE0, 0, 0xffffffff, 0x9a, 0x40);
    put_desc(gdt + G_DATA0, 0, 0xffffffff, 0x92, 0x40);
    put_desc(gdt + G_TSS, tss, 0x67, 0x8b, 0);
    put_desc(gdt + G_LDT, ldt, NLDT * 8 - 1, 0x82, 0);
    put_desc(gdt + 0x40, 0x400, 0xffff, ACC_DATA, 0);  // BIOS data selector some 16-bit code assumes
    s32w(tss + 4, tss + 0x400); s16w(tss + 8, G_DATA0); s16w(tss + 0x66, 0x68);
    for (int i = 0; i < 256; i++) {
        u32 o = code + S_INT + i * 8;
        s32w(idt + i * 8, (o & 0xffff) | G_CODE0 << 16); s32w(idt + i * 8 + 4, (o & 0xffff0000) | 0xee00);
        stub(o, "dpmi int", [i] { pm_iret(); default_int(i); });
    }
    for (int i = 0; i < 32; i++) {
        stub(code + S_EXC + i * 8, "dpmi exc", [i] { exc_default_stub(i); });
        stub(code + S_REXC + i * 8, "dpmi rexc", [i] { exc_default_stub(i); });
    }
    stub(code + misc(M_RET), "dpmi ret", pm_returned);
    stub(code + misc(M_EXCRET), "dpmi exc ret", exc_return);
    stub(code + misc(M_EXCRET2), "dpmi exc ret2", exc_return2);
    stub(code + misc(M_RAW), "dpmi raw->rm", raw_to_rm);
    stub(code + misc(M_SAVE), "dpmi save", save_state); s8w(code + misc(M_SAVE) + 4, 0xcb);
    stub(code + misc(M_VENDOR), "dpmi vendor", [] {
        if (C.ax() == 0x100) { C.w(EAX, hldt); C.flag(CF, false); } else C.flag(CF, true);
    });
    s8w(code + misc(M_VENDOR) + 4, 0xcb);

    stub(rmbase + R_RET, "dpmi rm ret", rm_returned);
    s8w(rmbase + R_RET + 4, 0xeb); s8w(rmbase + R_RET + 5, 0xfa);
    s8w(rmbase + R_EXIT, 0xcd); s8w(rmbase + R_EXIT + 1, 0x21); s8w(rmbase + R_EXIT + 2, 0xcd); s8w(rmbase + R_EXIT + 3, 0x20);
    stub(rmbase + R_MOUSE, "dpmi mouse", mouse_enter); s8w(rmbase + R_MOUSE + 4, 0xcb);
    stub(rmbase + R_RAW, "dpmi raw->pm", raw_to_pm);
    stub(rmbase + R_SAVE, "dpmi rm save", save_state); s8w(rmbase + R_SAVE + 4, 0xcb);
    for (int i = 0; i < NUP; i++) stub(rmbase + R_UP + i * 8, "dpmi upcall", [i] { upcall(i); });
    for (int i = 0; i < NCB; i++) stub(rmbase + R_CB + i * 4, "dpmi rmcb", [i] { rmcb_enter(i); });

    hcode = sel_alloc(1, D_HOST); hstack = sel_alloc(1, D_HOST); hldt = sel_alloc(1, D_HOST);
    sel_set(hldt, ldt, NLDT * 8 - 1, 0x92, false);
    cpu_int_hook = int_hook_fn;
    cpu_irq_hold = irq_hold;
}

void activate() {
    if (!cl) return;
    sel_set(hcode, code, 0x2fff, 0x9a, cl->b32);
    sel_set(hstack, lockb, LOCK_SZ - 1, 0x92, cl->b32);
    for (u8 v : UPV) up_sync(v);
}

void enter() {
    u32 a = C.at(SS, C.sp());
    u16 rip = m16(a), rcs = m16(a + 2);
    bool b32 = C.ax() & 1;
    if (cl && cl->b32 != b32) { logf("dpmi: nested client with different bitness"); C.w(EAX, 0x8021); C.flag(CF, true); return; }
    if (clients.empty()) rm_saved_sys = C;
    build();
    auto* c = new Client;
    c->id = next_id++; c->b32 = b32; c->psp = dos_psp();
    c->rm_ss = C.s[SS].sel; c->rm_sp = C.sp() + 4;
    for (int i = 0; i < 256; i++) c->vec[i] = cl ? cl->vec[i] : def_vec(i);
    for (int i = 0; i < 32; i++) { c->exc[i] = def_exc(i); c->rexc[i] = {hcode, S_REXC + i * 8}; }
    clients.push_back(c); cl = c;
    activate();
    u16 rds = C.s[DS].sel, rss = C.s[SS].sel;
    u16 cs = sel_alloc(), ds = sel_alloc(), ss = rds == rss ? ds : sel_alloc();
    sel_set(cs, u32(rcs) << 4, 0xffff, 0x9a, false);
    sel_set(ds, u32(rds) << 4, 0xffff, 0x92, b32);
    if (ss != ds) sel_set(ss, u32(rss) << 4, 0xffff, 0x92, b32);
    c->psp_sel = sel_alloc(); sel_set(c->psp_sel, u32(c->psp) << 4, 0xff, 0x92, b32);
    c->env_seg = m16(lin(c->psp, 0x2c));
    if (c->env_seg) {
        u32 sz = 0x10000;
        u32 mcb = lin(c->env_seg - 1, 0);
        if (m8(mcb) == 'M' || m8(mcb) == 'Z') sz = std::clamp<u32>(m16(mcb + 3) * 16u, 16, 0x10000);
        c->env_sel = sel_alloc(); sel_set(c->env_sel, u32(c->env_seg) << 4, sz - 1, 0x92, b32);
        s16w(lin(c->psp, 0x2c), c->env_sel);
    }
    c->dta = {c->psp_sel, 0x80};
    logf("dpmi: %d-bit client entered (psp %04x)", b32 ? 32 : 16, c->psp);
    other_rm_ss = 0;
    enter_pm();
    cpu_set_seg(DS, ds); cpu_set_seg(ES, c->psp_sel); cpu_set_seg(SS, ss);
    C.r[ESP] = c->rm_sp;
    C.fl &= ~CF;
    jump(cs, rip);
}

void destroy(Client* c) {
    if (c->env_seg && m16(lin(c->psp, 0x2c)) == c->env_sel) s16w(lin(c->psp, 0x2c), c->env_seg);
    xlate_end(c);
    if (mouse_owner == c->id) {
        mouse_owner = 0;
        DCpu s = C; C.r[EAX] = 0x0c; C.r[ECX] = 0; C.r[EDX] = 0; cpu_set_real_seg(ES, 0); int_call(0x33); C = s;
    }
    page_end(c->id);
    for (auto& [h, a] : c->mem) ext_free(a);
    for (auto& b : cbs) if (b.used && b.owner == c->id) b.used = false;
    for (int i = 0; i < NLDT; i++) if (slots[i].kind != D_FREE && slots[i].owner == c->id) { slots[i] = {}; memset(P(ldt + i * 8), 0, 8); }
    for (size_t i = 0; i < frames.size(); i++) if (frames[i].owner == c->id) { frames.resize(i); break; }
    for (auto& s : syncs) if (s.id == c->id) { *s.done = true; cpu_stop(); }
    clients.erase(std::find(clients.begin(), clients.end(), c));
    delete c;
    cl = clients.empty() ? nullptr : clients.back();
    if (cl) activate();
    else {
        for (u8 v : UPV) up_sync(v);
        for (auto& [k, s] : segmap) { slots[idx(s)] = {}; memset(P(daddr(s)), 0, 8); }
        segmap.clear();
        frames.clear();
    }
    other_rm_ss = 0;
}

void terminate(u16 ax, bool) {
    Client* c = cl;
    u16 ss = c->rm_ss, sp = c->rm_sp, psp = c->psp;
    if (trace || dos_trace) logf("dpmi: client exit %02x", ax & 0xff);
    enter_rm();
    destroy(c);
    cpu_set_real_seg(SS, ss); C.r[ESP] = sp;
    cpu_set_real_seg(DS, psp); cpu_set_real_seg(ES, psp);
    C.w(EAX, ax); C.fl = 0x202;
    rjump(rfar(R_EXIT));
}

}  // namespace
u32 mouse_bridge(Far f) { mouse_cb = f; mouse_owner = cl->id; return rfar(R_MOUSE); }
}  // namespace dpmi

}  // namespace dos

namespace dos {
using namespace dpmi;

bool dpmi_active() { return cl != nullptr; }
void dpmi_proc_exit(u16 psp) {
    while (cl && cl->psp == psp) {
        if (trace || dos_trace) logf("dpmi: client process %04x ended in real mode", psp);
        destroy(cl);
    }
}
// Run a real-mode far call on behalf of a host device while the CPU is in protected mode.
bool dpmi_rm_farcall(u32 target) {
    if (!cl || !(C.cr0 & 1) || C.idt != idt) return false;
    RmRegs r; memcpy(r.r, C.r, 32); r.fl = C.fl;
    DCpu save = C;
    if (rm_farcall(target, r)) restore(save);
    return true;
}

void dpmi_init() {
    dmem_setup();
    trace = getenv("W98_DPMITRACE") != nullptr || cfg.trace;
    std::string o = g_game.get("dpmi", "1");
    if (getenv("W98_DPMI")) o = getenv("W98_DPMI");
    if (o == "0" || ext_largest() < 0x40000) return;
    if (o == "force") cpu_msw_or = 1;  // extenders that prefer their own kernel (CauseWay) then pick DPMI
    rmseg = dmem_low(RMSTK_SZ); rmbase = u32(rmseg) << 4;
    stub(rmbase + R_ENTER, "dpmi enter", enter);
    s8w(rmbase + R_ENTER + 4, 0xcb);
    int_chain(0x2f, "dpmi 2f", [] {
        if (C.ax() == 0x1687) {
            C.w(EAX, 0); C.w(EBX, 1); C.l(ECX, 4); C.w(EDX, 0x005a); C.w(ESI, 0);
            cpu_set_real_seg(ES, rmseg); C.w(EDI, R_ENTER);
            return true;
        }
        if (C.ax() == 0x1680 && cl) { emu_idle(200000); C.l(EAX, 0); return true; }
        return false;
    });
}

}  // namespace dos

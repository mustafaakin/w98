// DOS machine core: memory, I/O dispatch, callbacks, ROM, scheduler, clock and main loop.
#include "dmach.h"
#include <set>
#include <unistd.h>

extern u64 g_frames;
namespace x86 { extern u64 g_icount; }  // feeds cpu_icount() for fps and the exit log
extern void (*g_dump_hook)(bool stats);

namespace dos {

__attribute__((weak)) double vga_refresh() { return 70.0; }

u8* RAM;
u32 RAM_SIZE;
int dos_trace;
u64 mach_icount;

// ---------------- I/O ----------------
struct IoH { std::function<u32(u16, int)> in; std::function<void(u16, u32, int)> out; bool byte; };
static std::deque<IoH> ioh;
static u16 iomap[65536];
static u8 ioseen[65536 / 8];

void io_reg(u16 port, u16 count, std::function<u32(u16, int)> in, std::function<void(u16, u32, int)> out) {
    if (ioh.empty()) ioh.emplace_back();
    ioh.push_back({std::move(in), std::move(out), false});
    for (u32 i = 0; i < count; i++) iomap[u16(port + i)] = ioh.size() - 1;
}
void io_reg8(u16 port, u16 count, std::function<u8(u16)> in, std::function<void(u16, u8)> out) {
    io_reg(port, count, in ? std::function<u32(u16, int)>([in](u16 p, int) -> u32 { return in(p); }) : nullptr,
           out ? std::function<void(u16, u32, int)>([out](u16 p, u32 v, int) { out(p, v); }) : nullptr);
    ioh.back().byte = true;
}
static inline void io_cost();
static void io_unknown(u16 p, bool w, u32 v) {
    if (ioseen[p >> 3] & (1 << (p & 7))) return;
    ioseen[p >> 3] |= 1 << (p & 7);
    if (dos_trace || g_verbose) logf("dos: unclaimed port %03x %s %x", p, w ? "<-" : "->", v);
}
static inline bool split_io(u16 p, int n) {
    u16 h = iomap[p];
    if (ioh[h].byte) return true;
    for (int i = 1; i < n; i++) { u16 o = iomap[u16(p + i)]; if (o && o != h) return true; }
    return false;
}
u32 io_in(u16 p, int n) {
    io_cost();
    u32 mask = n >= 4 ? ~0u : (1u << (n * 8)) - 1;
    u16 h = iomap[p];
    if (n > 1 && (!h || split_io(p, n))) { u32 v = 0; for (int i = 0; i < n; i++) v |= io_in(p + i, 1) << (8 * i); return v; }
    if (!h) { io_unknown(p, false, 0); return mask; }
    u32 v = ioh[h].in ? ioh[h].in(p, n) & mask : mask;
    if (dos_trace >= 4) logf("in  %03x -> %x", p, v);
    return v;
}
void io_out(u16 p, u32 v, int n) {
    io_cost();
    u16 h = iomap[p];
    if (n > 1 && (!h || split_io(p, n))) { for (int i = 0; i < n; i++) io_out(p + i, v >> (8 * i) & 0xff, 1); return; }
    if (dos_trace >= 4) logf("out %03x <- %x", p, v);
    if (!h) { io_unknown(p, true, v); return; }
    if (ioh[h].out) ioh[h].out(p, v, n);
}

// ---------------- clock and events ----------------
static u64 now_ns, slice_start, slice_extra;
static bool in_slice;
static double cycles = 12000, ns_per_ins = 1e6 / 12000;
static u64 io_ns = 500;
static inline void io_cost() { if (in_slice) { now_ns += io_ns; slice_extra += io_ns; } }
u64 emu_ns() { return now_ns; }
double emu_cycles() { return cycles; }

struct Ev { u64 at; u32 id; std::function<void()> fn; };
static std::vector<Ev> evs;  // sorted, soonest last
static u32 ev_id;
static u64 next_ev = ~0ull;
u32 sched(u64 ns, std::function<void()> fn) {
    u64 at = now_ns + ns;
    if (!++ev_id) ++ev_id;
    size_t i = evs.size();
    while (i > 0 && evs[i - 1].at <= at) i--;
    evs.insert(evs.begin() + i, Ev{at, ev_id, std::move(fn)});
    next_ev = evs.back().at;
    if (in_slice && at < slice_start + 200000) cpu_stop();
    return ev_id;
}
void sched_cancel(u32 id) {
    if (!id) return;
    for (size_t i = evs.size(); i-- > 0;) if (evs[i].id == id) { evs.erase(evs.begin() + i); break; }
    next_ev = evs.empty() ? ~0ull : evs.back().at;
}
static void run_events() {
    int guard = 0;
    while (!evs.empty() && evs.back().at <= now_ns && guard++ < 1000) {
        auto fn = std::move(evs.back().fn);
        evs.pop_back();
        next_ev = evs.empty() ? ~0ull : evs.back().at;
        fn();
    }
}
void emu_idle(u64 ns) { now_ns += ns; if (in_slice) { slice_extra += ns; cpu_stop(); } }

// ---------------- ROM and callbacks ----------------
struct Cb { std::string name; std::function<void()> fn; u64 calls; };
static std::deque<Cb> cbs;
static u32 rom_next = 0xf1000;
u16 cb_new(const char* name, std::function<void()> fn) {
    if (cbs.size() >= 0xffff) fatal("dos: out of callbacks");
    cbs.push_back({name ? name : "", std::move(fn), 0});
    return cbs.size() - 1;
}
u32 cb_code(u32 at, u16 id) { RAM[at] = 0x0f; RAM[at + 1] = 0xff; s16w(at + 2, id); return at + 4; }
void host_cb(u16 id) {
    if (id >= cbs.size()) { logf("dos: bad callback %04x at %04x:%04x", id, C.s[CS].sel, C.eip); return; }
    cbs[id].calls++;
    cbs[id].fn();
}
u32 rom_alloc(u32 n) {
    u32 a = rom_next;
    rom_next = (rom_next + n + 3) & ~3u;
    if (rom_next > 0xfe000) fatal("dos: out of ROM space");
    return a;
}
void rom_put(u32 at, std::initializer_list<u8> b) { for (u8 v : b) RAM[at++] = v; }
u32 rom_code(std::initializer_list<u8> b) { u32 a = rom_alloc(b.size()); rom_put(a, b); return a; }

// ---------------- tracing ----------------
static bool trace_vec[256];
static bool trace_all_vec;
static std::unordered_map<u32, u64> icount_by;
static u32 recent[32][4]; static u32 recent_i;
bool trace_on(u8 vec, u16 ax) {
    if (!dos_trace) return false;
    if (trace_all_vec) return trace_vec[vec];
    if (dos_trace >= 3) return true;
    if (vec == 8 || vec == 0x1c || vec == 0x28 || (vec >= 0x0a && vec <= 0x0f) || (vec >= 0x70 && vec <= 0x77)) return false;
    if (dos_trace >= 2) return true;
    u8 ah = ax >> 8;
    if (vec == 0x16 && (ah == 1 || ah == 2 || ah == 0x11 || ah == 0x12)) return false;
    if (vec == 0x1a && ah == 0) return false;
    if (vec == 0x33 && (ax == 3 || ax == 0xb)) return false;
    if (vec == 0x10 && (ah == 0x0e || ah == 0x0c || ah == 0x0d || ah == 2 || ah == 9 || ah == 0x0a || ah == 3)) return false;
    if (vec == 0x21 && (ah == 2 || ah == 6 || ah == 0xb || ah == 0x2c)) return false;
    if (vec == 0x29 || (vec == 0x15 && ah == 0x4f)) return false;
    return true;
}
void trace_int(u8 vec, const char* ph) {
    u32 sp = C.at(SS, C.sp());
    logf("int %02x%s ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x ds=%04x es=%04x %c%c <- %04x:%04x", vec, ph, C.ax(), C.bx(), C.cx(), C.dx(),
         C.si(), C.di(), C.s[DS].sel, C.s[ES].sel, C.fl & CF ? 'C' : '-', C.fl & ZF ? 'Z' : '-', m16(sp + 2), m16(sp));
}
void stat_int(u8 vec, u8 ah) {
    icount_by[vec << 8 | ah]++;
    if (vec != 8 && vec != 0x1c && vec != 0x28) { auto* r = recent[recent_i++ & 31]; r[0] = vec; r[1] = C.ax(); r[2] = C.bx(); r[3] = C.dx(); }
}

// ---------------- interrupt hooks ----------------
struct Hook { std::function<void()> fn; u32 far = 0; std::string name; };
static Hook hooks[256];
static bool redirected;
void int_redirected() { redirected = true; }
void int_set(u8 vec, u32 f) { s32w(vec * 4, f); }
u32 int_default(u8 vec) { return hooks[vec].far; }
bool int_is_default(u8 vec) {
    u32 v = m32(vec * 4);
    // Follow host chains installed by dmem/dpmi/dcd.
    for (int i = 0; i < 8 && v != hooks[vec].far; i++) {
        u32 a = far2lin(v);
        if (a < DMEM_PRIV_BASE || a >= DMEM_PRIV_END || m16(a) != 0xff0f || m8(a + 4) != 0xcf || m8(a + 5) != 0xea) return false;
        v = m32(a + 6);
    }
    return v == hooks[vec].far;
}
void int_raw(u8 vec, u32 f, std::function<void()> fn) { hooks[vec].far = f; hooks[vec].fn = std::move(fn); int_set(vec, f); }

static void run_hook(u8 vec) {
    stat_int(vec, C.ah());
    bool tr = trace_on(vec, C.ax());
    if (tr) trace_int(vec, "");
    hooks[vec].fn();
    if (tr) trace_int(vec, " =>");
}
bool int_call(u8 vec) {
    if (!hooks[vec].fn) return false;
    bool r = redirected;
    run_hook(vec);
    redirected = r;
    return true;
}
static const u32 ARITH = CF | PF | AF | ZF | SF | OF;
void int_hook_at(u8 vec, const char* name, u32 at, std::function<void()> fn) {
    u16 id = cb_new(name, [vec] {
        bool real = !(C.cr0 & 1) || (C.fl & 0x20000);
        u32 sp = C.at(SS, C.sp()), eip = C.eip; u16 cs = C.s[CS].sel, ss = C.s[SS].sel;
        u32 frame = real ? m32(sp) : 0;
        u32 before = C.fl;
        bool saved = redirected; redirected = false;
        if (real) { u16 st = m16(sp + 4); C.fl = (C.fl & ~ARITH) | (st & ARITH); before = C.fl; }
        run_hook(vec);
        bool moved = redirected || C.eip != eip || C.s[CS].sel != cs || C.s[SS].sel != ss || C.at(SS, C.sp()) != sp;
        redirected = saved;
        if (!real || moved || m32(sp) != frame) return;
        u32 chg = ARITH | ((C.fl ^ before) & (IF | DF | TF));
        s16w(sp + 4, (m16(sp + 4) & ~chg) | (C.fl & chg));
    });
    s8w(cb_code(at, id), 0xcf);
    hooks[vec] = {std::move(fn), romfar(at), name};
    int_set(vec, hooks[vec].far);
}
void int_hook(u8 vec, const char* name, std::function<void()> fn) { int_hook_at(vec, name, rom_alloc(8), std::move(fn)); }
void int_chain(u8 vec, const char* name, std::function<bool()> fn) {
    auto prev = hooks[vec].fn;
    auto both = [fn, prev] { if (!fn() && prev) prev(); };
    if (prev && hooks[vec].far >> 16 == 0xf000 && m8(far2lin(hooks[vec].far)) == 0x0f && m8(far2lin(hooks[vec].far) + 4) == 0xcf) {
        hooks[vec].fn = both;
        return;
    }
    u32 old = m32(vec * 4), def = hooks[vec].far;
    int_hook(vec, name, both);
    if (old != def && def) int_set(vec, old);
}

// ---------------- main loop ----------------
int pic_next();
void pic_ack(int irq);
u8 pic_vec(int irq);

static std::vector<std::function<void()>> frame_fns;
void on_frame(std::function<void()> fn) { frame_fns.push_back(std::move(fn)); }

static u64 next_frame, wall0, emu0, last_yield, adj_t, busy_us, busy_ins, idle_ns;
static u64 FRAME_NS = 14285714;  // ~70 Hz
static bool auto_cyc = true, turbo;
static double cyc_cap = 30000, cyc_floor = 1000;
static bool pm_seen;

static void set_cyc(double c) {
    cycles = std::clamp(c, 50.0, 2000000.0);
    ns_per_ins = 1e6 / cycles;
    io_ns = u64(std::clamp(ns_per_ins * 4, 100.0, 1000.0));
}
void mach_set_cycles(const std::string& s) {
    std::string v = lower(s);
    if (v.starts_with("fixed")) v = v.substr(5);
    if (v.empty() || v.starts_with("auto")) { auto_cyc = true; return; }
    if (v.starts_with("max")) { auto_cyc = true; cyc_cap = 1e6; cyc_floor = 3000; pm_seen = true; return; }
    double c = atof(v.c_str());
    if (c > 0) { auto_cyc = false; set_cyc(c); }
}
void mach_turbo(bool on) { turbo = on || getenv("W98_DOSTURBO"); wall0 = now_us(); emu0 = now_ns; }
void mach_pm_seen() {
    if (pm_seen) return;
    pm_seen = true;
    if (auto_cyc) { cyc_cap = 400000; cyc_floor = 5000; if (cycles < 40000) set_cyc(40000); }
}
static u64 nested_us;
static void adjust(u64 wall) {
    u64 el = wall - adj_t;
    if (el < 500000) return;
    adj_t = wall;
    if (auto_cyc && busy_us > 50000 && busy_ins > 10000) {
        double rate = double(busy_ins) / (busy_us / 1000.0);  // instructions per host ms
        double load = double(busy_us) / el;
        double want = cycles;
        if (load > 0.85) want = std::min(cycles, rate * 0.8);
        else if (load < 0.6) want = std::max(cycles, std::min(rate * 0.7, cycles * 1.25));
        want = std::clamp(want, cyc_floor, std::max(cyc_floor, cyc_cap));
        set_cyc(cycles + (want - cycles) * 0.5);
    }
    busy_us = busy_ins = idle_ns = 0;
}
static void present() {
    for (auto& f : frame_fns) f();
    u64 g = g_frames;
    vga_frame();
    if (g_frames == g) g_frames++;
}
// Keep emulated time in step with the wall clock and let the runtime run.
static void pace() {
    u64 wall = now_us();
    s64 ahead = s64(now_ns - emu0) / 1000 - s64(wall - wall0);
    if (ahead < -100000) { wall0 = wall; emu0 = now_ns; ahead = 0; }
    if (!turbo && ahead > 1500) {
        sched_sleep(u32(std::min<s64>(ahead / 1000, 10)));
        last_yield = now_us();
    } else if (wall - last_yield > 2000) { rt_yield(); last_yield = now_us(); }
    adjust(wall);
}

static void deliver() {
    for (int k = 0; k < 2; k++) {
        int i = pic_next();
        if (i < 0) return;
        if (!cpu_irq(pic_vec(i))) return;
        pic_ack(i);
        C.halted = false;
        return;
    }
}

static u64 paced_at;
static void step() {
    if (now_ns >= next_ev) run_events();
    if (now_ns >= next_frame) {
        double hz = vga_refresh();
        FRAME_NS = u64(1e9 / (hz >= 50 && hz <= 100 ? hz : 70.0));
        next_frame += FRAME_NS;
        if (next_frame < now_ns) next_frame = now_ns + FRAME_NS;
        present();
    }
    if (now_ns - paced_at >= 1000000) { paced_at = now_ns; pace(); }
    deliver();
    u64 lim = std::min(next_ev, next_frame);
    if (C.halted) {
        u64 to = std::min(lim, now_ns + 1000000);
        if (to > now_ns) { idle_ns += to - now_ns; now_ns = to; }
        return;
    }
    u64 span = lim > now_ns ? lim - now_ns : 0;
    span = std::min<u64>(span, 200000);
    s64 n = std::max<s64>(1, s64(span / ns_per_ins));
    slice_start = now_ns; slice_extra = 0; in_slice = true;
    u64 t = auto_cyc ? now_us() : 0, nt = nested_us;
    s64 done = cpu_exec(n);
    in_slice = false;
    if (done < 0) done = 0;
    if (auto_cyc) { u64 d = now_us() - t, x = nested_us - nt; busy_us += d > x ? d - x : 0; busy_ins += done; }
    mach_icount += done;
    x86::g_icount += done;
    u64 adv = u64(done * ns_per_ins);
    if (adv > slice_extra) now_ns = slice_start + adv;
    else if (!done && !slice_extra) now_ns += 1000;
    if ((C.cr0 & 1) && !pm_seen) mach_pm_seen();
}
void mach_run(const std::function<bool()>& done) {
    bool was = in_slice; u64 ss = slice_start, se = slice_extra;
    if (was) { in_slice = false; }
    u64 t0 = now_ns, w0 = was ? now_us() : 0, n0 = nested_us;
    while (!done()) step();
    if (was) nested_us = n0 + (now_us() - w0);
    if (was) { in_slice = true; slice_start = ss; slice_extra = se + (now_ns - t0); }
}
void mach_run_until(const bool& done) { mach_run([&] { return done; }); }
u32 mach_lfb(u32 n) { return n <= cpu_ram_extra ? RAM_SIZE : 0; }
void emu_wait(std::function<bool()> pred) {
    if (pred()) return;
    u32 fl = C.fl; bool h = C.halted;
    // Park the CPU on a HLT loop so interrupts are taken and return here.
    static u32 park;
    if (!park) park = rom_code({0xfb, 0xf4, 0xeb, 0xfc});
    if (C.cr0 & 1) {  // protected mode: can't park in ROM safely
        u64 end = now_ns + 2000000000ull;
        while (!pred() && now_ns < end) { now_ns += 500000; if (now_ns >= next_ev) run_events(); if (now_ns >= next_frame) { next_frame = now_ns + FRAME_NS; present(); } pace(); }
        return;
    }
    DCpu save = C;
    cpu_set_real_seg(CS, 0xf000); C.eip = park & 0xffff; C.fl |= IF; C.fl &= ~TF; C.halted = true;
    mach_run([&] { return pred() && C.s[CS].sel == 0xf000 && C.eip >= (park & 0xffff) && C.eip < (park & 0xffff) + 4; });
    C = save; C.fl = fl; C.halted = h;
}

// ---------------- nested guest calls ----------------
static std::vector<bool> nest;
static u32 ret_stub;
static void nest_run() {
    nest.push_back(false);
    size_t k = nest.size() - 1;
    mach_run([k] { return bool(nest[k]); });
    nest.pop_back();
}
static void push16(u16 v) { C.w(ESP, C.sp() - 2); p16(C.at(SS, C.sp()), v); }
void call_far(u16 seg, u16 off) {
    DSeg cs = C.s[CS]; u32 eip = C.eip; bool h = C.halted;
    push16(0xf000); push16(ret_stub & 0xffff);
    cpu_set_real_seg(CS, seg); C.eip = off; C.halted = false;
    nest_run();
    C.s[CS] = cs; C.eip = eip; C.halted = h;
}
void call_int(u8 vec) {
    DSeg cs = C.s[CS]; u32 eip = C.eip; bool h = C.halted;
    if (C.cr0 & 1) { if (!int_call(vec)) logf("dos: call_int %02x in protected mode without handler", vec); return; }
    cpu_set_real_seg(CS, 0xf000); C.eip = ret_stub & 0xffff; C.halted = false;
    cpu_int(vec);
    nest_run();
    C.s[CS] = cs; C.eip = eip; C.halted = h;
}
void call_int_safe(u8 vec) { DCpu s = C; call_int(vec); C = s; }

void mach_dump(bool stats) {
    if (!RAM) return;
    if (!stats) if (const char* f = getenv("W98_DOSDUMP")) if (FILE* o = fopen(f, "wb")) { fwrite(RAM, 1, 0x100000, o); fclose(o); }
    if (stats) {
        std::vector<std::pair<u64, u32>> v;
        for (auto& [k, n] : icount_by) v.push_back({n, k});
        std::sort(v.rbegin(), v.rend());
        for (size_t i = 0; i < v.size() && i < 30; i++) fprintf(stderr, "%10llu int %02x ah=%02x\n", (unsigned long long)v[i].first, v[i].second >> 8, v[i].second & 255);
        return;
    }
    fprintf(stderr, "dos: %04x:%08x fl=%08x cr0=%08x%s %.0f cycles/ms, %.1f M insns, t=%.2fs\n", C.s[CS].sel, C.eip, C.fl, C.cr0, C.halted ? " HALT" : "",
            cycles, mach_icount / 1e6, now_ns / 1e9);
    fprintf(stderr, "  eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ebp=%08x esp=%08x\n  ds=%04x es=%04x ss=%04x fs=%04x gs=%04x\n",
            C.r[EAX], C.r[EBX], C.r[ECX], C.r[EDX], C.r[ESI], C.r[EDI], C.r[EBP], C.r[ESP], C.s[DS].sel, C.s[ES].sel, C.s[SS].sel, C.s[FS].sel, C.s[GS].sel);
    u32 a = C.at(CS, C.eip);
    if (a + 24 < RAM_SIZE) { fprintf(stderr, "  code:"); for (int i = 0; i < 24; i++) fprintf(stderr, " %02x", RAM[a + i]); fprintf(stderr, "\n"); }
    fprintf(stderr, "  recent:");
    for (u32 i = 0; i < 32; i++) { auto* r = recent[(recent_i + i) & 31]; if (r[0]) fprintf(stderr, " %02x/%04x", r[0], r[1]); }
    fprintf(stderr, "\n");
}

void mach_init() {
    int mb = std::clamp(g_game.num_opt("memsize", 16), 2, 512);
    RAM_SIZE = u32(mb) << 20;
    // Back RAM with the runtime's guest space so peek/poke and waitfor mem work; leave slack past the end.
    cpu_ram_extra = 8 << 20;  // VESA linear framebuffer
    u32 base = vm_alloc(0x40000000, RAM_SIZE + cpu_ram_extra + 0x100000);
    if (!base) base = vm_alloc(0, RAM_SIZE + cpu_ram_extra + 0x100000);
    RAM = MEM + base;
    logf("dos: %d MB RAM at guest %08x", mb, base);
    if (const char* t = getenv("W98_DOSTRACE")) {
        std::string s = t;
        if (s.size() >= 2 || s.find(',') != s.npos) {
            trace_all_vec = true; dos_trace = 1;
            for (auto& v : split_str(s, ',')) trace_vec[strtoul(v.c_str(), nullptr, 16) & 255] = true;
        } else dos_trace = atoi(t);
    }
    turbo = getenv("W98_DOSTURBO") != nullptr;
    int y = g_game.year;
    if (y && y < 1986) { cyc_cap = 600; cyc_floor = 300; }
    else if (y && y < 1989) { cyc_cap = 3000; cyc_floor = 1000; }
    else if (y && y < 1992) { cyc_cap = 8000; cyc_floor = 2000; }
    else if (y && y < 1994) { cyc_cap = 12000; cyc_floor = 3000; }
    else { cyc_cap = 60000; cyc_floor = 3000; }
    set_cyc(std::min(cyc_cap, 20000.0));
    mach_set_cycles(getenv("W98_CYCLES") ? getenv("W98_CYCLES") : g_game.get("cycles"));
    ioh.emplace_back();
    memset(RAM + 0xc0000, 0, 0x40000);
    cpu_reset();
    cpu_set_real_seg(SS, 0x9000); C.r[ESP] = 0xfff0;  // usable stack for init-time calls
    cpu_set_real_seg(CS, 0xf000);
    ret_stub = rom_alloc(8);
    s8w(cb_code(ret_stub, cb_new("return", [] { if (!nest.empty()) nest.back() = true; cpu_stop(); })), 0xeb);
    s8w(ret_stub + 5, 0xfa);
    // Default vectors: IRET at the classic address.
    s8w(0xfff53, 0xcf);
    for (int i = 0; i < 256; i++) { hooks[i].far = mkfar(0xf000, 0xff53); int_set(i, hooks[i].far); }
    hw_init();
    bios_init();
    wall0 = last_yield = adj_t = now_us(); emu0 = now_ns;
    next_frame = FRAME_NS;
}

}  // namespace dos

bool dos_main() {
    if (g_game.get("dos") != "1") return false;
    using namespace dos;
    auto* g = new Module;  // stand-in for runtime code that looks at g_exe
    g->path = "C:\\"; g->name = "dos"; g->base = vm_alloc(0, 0x10000); g->size = 0x1000; g->inited = true;
    g_exe = g;
    g_dump_hook = mach_dump;
    mach_init();
    input_init();
    vga_init();
    kbd_init();
    mouse_init();
    joy_init();
    snd_init();
    dos_init();
    xms_init();
    ems_init();
    dpmi_init();
    mscdex_init();
    wall0 = now_us(); emu0 = now_ns;
    dos_boot();
}

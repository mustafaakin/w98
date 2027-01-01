#include "core.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>

u8* MEM;
Config cfg;
bool g_verbose;
Thread* cur;
std::vector<Thread*> threads;
u32 g_ret_thunk;

static u64 t0;
static u64 raw_us() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000; }
static u64 paused_at, paused_total;
u64 now_us() { if (!t0) t0 = raw_us(); return (paused_at ? paused_at : raw_us()) - t0 - paused_total + 10000000; }
void clock_pause(bool p) {
    if (p && !paused_at) paused_at = raw_us();
    else if (!p && paused_at) { paused_total += raw_us() - paused_at; paused_at = 0; }
}

void logf(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[%7.3f %x] ", (now_us() - 10000000) / 1e6, cur ? cur->id : 0);
    vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap);
}

// ---------------- API table ----------------
struct Api { std::string dll, name; int nargs; ApiFn fn; u64 calls; bool frame, clock; };
u64 g_frames;
static std::vector<Api>& apis() { static std::vector<Api> v = [] { std::vector<Api> x; x.reserve(TRAP_COUNT); return x; }(); return v; }
static std::unordered_map<std::string, u32>& apimap() { static std::unordered_map<std::string, u32> m; return m; }
std::string lower(std::string s) { for (auto& c : s) c = tolower((u8)c); return s; }

struct TraceEnt { u32 idx, ret, a0, a1, a2, tid; };
static TraceEnt ring[64]; static u32 ringi;

u32 api_thunk(const char* name, int nargs, ApiFn fn) {
    auto& v = apis();
    if (v.size() >= TRAP_COUNT) fatal("too many thunks");
    v.push_back({"", name, nargs, fn, 0});
    return TRAP_BASE + 4 * (u32)(v.size() - 1);
}
void api_def(const char* dll, const char* name, int nargs, ApiFn fn) {
    u32 t = api_thunk(name, nargs, fn);
    apis().back().dll = dll;
    apis().back().frame = !strcmp(name, "_grBufferSwap@4");
    apis().back().clock = !strcmp(name, "timeGetTime") || !strcmp(name, "GetTickCount") || !strcmp(name, "QueryPerformanceCounter");
    apimap()[std::string(dll) + "!" + name] = t;
    apimap().emplace(std::string("*!") + name, t);
}
u32 api_find(const char* dll, const char* name) {
    auto& m = apimap();
    auto it = m.find(std::string(dll) + "!" + name);
    if (it != m.end()) return it->second;
    if (name[0] == '#') return 0;
    it = m.find(std::string("*!") + name);
    return it == m.end() ? 0 : it->second;
}
struct Spec { const char *dll, *name; int ord, nargs; };
static const Spec specs[] = {
#include "apispec.inc"
};
static const Spec* spec_find(const std::string& dll, const std::string& name) {
    static std::unordered_map<std::string, const Spec*> m;
    if (m.empty()) for (auto& s : specs) {
        m[std::string(s.dll) + "!" + s.name] = &s;
        if (s.ord) m[std::string(s.dll) + "!#" + std::to_string(s.ord)] = &s;
    }
    auto it = m.find(dll + "!" + name); return it == m.end() ? nullptr : it->second;
}
// Maps "#N" to the exported name when known.
std::string api_canon(const std::string& dll, const std::string& name) {
    if (name[0] != '#') return name;
    auto* s = spec_find(dll, name); return s ? s->name : name;
}
u32 api_missing(const std::string& dll, const std::string& name) {
    if (auto* s = spec_find(dll, name); s && cfg.lenient) {
        u32 t = api_thunk(name.c_str(), s->nargs, [](const Args&) -> u32 {
            static std::map<std::string, int> seen;
            if (seen[cur->in_api]++ == 0) logf("stub %s", cur->in_api);
            return 0;
        });
        apis().back().dll = dll; apimap()[dll + "!" + name] = t; return t;
    }
    u32 t = api_thunk(name.c_str(), 0, nullptr);
    apis().back().dll = dll;
    apimap()[dll + "!" + name] = t;
    return t;
}

void (*g_dump_hook)(bool stats);  // src/win16
void dump_state() {
    if (g_dump_hook) g_dump_hook(false);
    for (auto* t : threads) {
        if (t->done) continue;
        fprintf(stderr, "thread %x eip=%08x esp=%08x %s%s api=%s\n", t->id, t->cpu.eip, t->cpu.r[ESP],
                t->wait ? "WAIT " : "", t->suspended ? "SUSP " : "", t->in_api ? t->in_api : "-");
        auto* r = t->cpu.r;
        fprintf(stderr, "  eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x ebp=%08x\n  stack:", r[0], r[1], r[2], r[3], r[6], r[7], r[5]);
        if (r[ESP] >= t->gstack && r[ESP] < t->gstack + t->gstack_size) {
            int n = 0;
            for (u32 p = r[ESP]; p < t->gstack + t->gstack_size && n < 24; p += 4) {
                u32 v = r32(p);
                if (v > 0x10000 && mod_at(v)) { fprintf(stderr, " %08x", v); n++; }
            }
        }
        fprintf(stderr, "\n");
    }
    fprintf(stderr, "recent calls:\n");
    for (u32 i = 0; i < 40; i++) {
        auto& e = ring[(ringi - 40 + i) & 63];
        if (e.ret) fprintf(stderr, "  %x %s(%x, %x, %x) <- %08x\n", e.tid, apis()[e.idx].name.c_str(), e.a0, e.a1, e.a2, e.ret);
    }
}
void dump_stats() {
    if (g_dump_hook) g_dump_hook(true);
    std::vector<Api*> v; for (auto& a : apis()) if (a.calls) v.push_back(&a);
    std::sort(v.begin(), v.end(), [](Api* a, Api* b) { return a->calls > b->calls; });
    for (size_t i = 0; i < v.size() && i < 25; i++) fprintf(stderr, "%10llu %s\n", (unsigned long long)v[i]->calls, v[i]->name.c_str());
}
void (*g_exit_hook)(int);
std::string g_fatal_msg;
void fatal(const char* fmt, ...) {
    char msg[512]; va_list a2; va_start(a2, fmt); vsnprintf(msg, sizeof msg, fmt, a2); va_end(a2); g_fatal_msg = msg;
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "FATAL: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap);
    dump_state();
    if (g_exit_hook) g_exit_hook(2);
    _exit(2);
}

// ---------------- memory ----------------
static std::map<u32, u32> vm;  // base -> size
static u32 vm_next = 0x10000000;
void mem_init() {
    void* p = mmap(nullptr, (1ull << 32) + 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    // iOS may refuse a full 4 GiB reservation; everything we hand out lives below 2 GiB.
    if (p == MAP_FAILED) p = mmap(nullptr, (1ull << 31) + 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) fatal("mmap failed");
    MEM = (u8*)p;
    mprotect(MEM, 0x10000, PROT_NONE);
}
static bool vm_overlaps(u32 a, u32 n) {
    auto it = vm.upper_bound(a);
    if (it != vm.end() && it->first < a + n) return true;
    if (it != vm.begin()) { --it; if (it->first + it->second > a) return true; }
    return false;
}
u32 vm_alloc(u32 addr, u32 size) {
    size = (size + 0xffff) & ~0xffffu;
    if (!size) size = 0x10000;
    if (addr) {
        addr &= ~0xffffu;
        if (vm_overlaps(addr, size)) return 0;
    } else {
        addr = vm_next;
        while (vm_overlaps(addr, size)) addr += 0x10000;
        if (addr + size > 0x70000000) {
            addr = 0x10000000;
            while (vm_overlaps(addr, size)) addr += 0x10000;
            if (addr + size > 0x70000000) return 0;
        }
        vm_next = addr + size + 0x10000;
    }
    vm[addr] = size;
    return addr;
}
void vm_free(u32 addr) {
    auto it = vm.find(addr);
    if (it == vm.end()) return;
    cpu_invalidate(addr, it->second);
    mmap(MEM + addr, it->second, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE | MAP_FIXED, -1, 0);
    vm.erase(it);
}
void vm_ranges(std::vector<std::pair<u32, u32>>& out) { for (auto& [a, n] : vm) out.push_back({a, n}); }
bool vm_query(u32 addr, u32& base, u32& size) {
    auto it = vm.upper_bound(addr);
    if (it == vm.begin()) return false;
    --it;
    if (addr >= it->first + it->second) return false;
    base = it->first; size = it->second; return true;
}

// heap: 16-byte header [size][class][magic][0]
static std::vector<u32> freel[64];
static std::multimap<u32, u32> bigfree;
static u32 hp, hend;
static int hclass(u32 n, u32& sz) {
    if (n <= 512) { int c = (n + 15) / 16; if (!c) c = 1; sz = c * 16; return c; }
    int c = 33; sz = 1024;
    while (sz < n) { sz <<= 1; c++; }
    return c;
}
u32 galloc(u32 n) {
    if (n > 0x40000000) return 0;
    u32 p, sz; int c;
    if (n > (1 << 20)) {
        sz = (n + 16 + 0xffff) & ~0xffffu; c = 0;
        auto it = bigfree.lower_bound(sz);
        if (it != bigfree.end() && it->first <= sz * 2) { sz = it->first; p = it->second; bigfree.erase(it); }
        else { p = vm_alloc(0, sz); if (!p) return 0; }
    } else {
        c = hclass(n, sz);
        if (!freel[c].empty()) { p = freel[c].back(); freel[c].pop_back(); }
        else {
            if (hp + sz + 16 > hend) { hp = vm_alloc(0, 8 << 20); hend = hp + (8 << 20); }
            p = hp; hp += sz + 16;
        }
    }
    w32(p, n); w32(p + 4, c); w32(p + 8, 0x48454150); w32(p + 12, sz);
    memset(MEM + p + 16, 0, n);
    return p + 16;
}
static bool hvalid(u32 p) { return p >= 0x10000 && r32(p - 8) == 0x48454150; }
void gfree(u32 p) {
    if (!hvalid(p)) return;
    p -= 16; w32(p + 8, 0);
    u32 c = r32(p + 4);
    if (c) freel[c].push_back(p); else bigfree.insert({r32(p + 12), p});
}
u32 gsize(u32 p) { return hvalid(p) ? r32(p - 16) : 0; }
u32 grealloc(u32 p, u32 n) {
    if (!p) return galloc(n);
    if (!hvalid(p)) return 0;
    u32 old = gsize(p), c = r32(p - 12), cap = r32(p - 4) - (c ? 0 : 16);
    if (n <= cap) { if (n > old) memset(MEM + p + old, 0, n - old); w32(p - 16, n); return p; }
    u32 q = galloc(n); if (!q) return 0;
    memcpy(MEM + q, MEM + p, old); gfree(p); return q;
}
u32 gstrdup(const std::string& s) { u32 p = galloc(s.size() + 1); memcpy(MEM + p, s.c_str(), s.size() + 1); return p; }
void gstrcpy(u32 d, const std::string& s, u32 cap) {
    if (!d || !cap) return;
    u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0;
}

// ---------------- COM ----------------
u32 com_vtable(const char* iface, std::initializer_list<ComMethod> m) {
    u32 v = galloc(4 * m.size() + 64), i = 0;
    for (auto& e : m) {
        std::string n = std::string(iface) + "::" + e.name;
        ApiFn fn = e.fn;
        if (!fn) fn = [](const Args& a) -> u32 {
            static std::map<std::string, int> seen;
            if (seen[cur->in_api]++ == 0) logf("unimplemented %s", cur->in_api);
            return 0x80004001;
        };
        w32(v + 4 * i++, api_thunk(n.c_str(), e.nargs + 1, fn));
    }
    return v;
}
u32 com_new(u32 vtbl, u32 id) { u32 o = galloc(16); w32(o, vtbl); w32(o + 4, id); return o; }
std::string guid_str(u32 p) {
    char b[64];
    snprintf(b, sizeof b, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", r32(p), r16(p + 4), r16(p + 6),
             r8(p + 8), r8(p + 9), r8(p + 10), r8(p + 11), r8(p + 12), r8(p + 13), r8(p + 14), r8(p + 15));
    return b;
}

// ---------------- fibers ----------------
extern "C" void fiber_switch(void** save, void* load);
asm(R"(
.text
.p2align 2
.globl _fiber_switch
_fiber_switch:
    sub sp, sp, #160
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #160
    ret
)");
static void* sched_sp;
static void fiber_entry() { cur->body(); thread_exit(0); }

Thread* thread_new(std::function<void()> body, u32 stack) {
    auto* t = new Thread;
    t->id = 0x100 + 4 * threads.size();
    t->body = std::move(body);
    cpu_init(&t->cpu);
    stack = std::max<u32>(stack, 1 << 20);
    t->gstack_size = (stack + 0xffff) & ~0xffffu;
    t->gstack = vm_alloc(0, t->gstack_size);
    t->cpu.r[ESP] = t->gstack + t->gstack_size - 64;
    t->teb = galloc(0x1000);
    t->cpu.fsbase = t->teb;
    w32(t->teb, 0xffffffff); w32(t->teb + 4, t->gstack + t->gstack_size); w32(t->teb + 8, t->gstack);
    w32(t->teb + 0x18, t->teb); w32(t->teb + 0x20, 0x42); w32(t->teb + 0x24, t->id);
    size_t hs = 4 << 20;
    t->stack = mmap(nullptr, hs, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    u64* f = (u64*)((u8*)t->stack + hs - 256);
    memset(f, 0, 256);
    f[11] = (u64)fiber_entry;
    t->sp = f;
    tls_attach(t);
    threads.push_back(t);
    t->handle = thread_handle(t);
    return t;
}
void sched_yield() { fiber_switch(&cur->sp, sched_sp); }
void thread_exit(u32 code) { cur->done = true; cur->exit_code = code; sched_yield(); __builtin_unreachable(); }
bool sched_wait(std::function<bool()> pred, u32 ms) {
    if (pred()) return true;
    if (ms == 0) return false;
    cur->wait = std::move(pred);
    cur->deadline = ms == 0xffffffff ? ~0ull : now_us() + ms * 1000ull;
    cur->timed_out = false;
    sched_yield();
    return !cur->timed_out;
}
void sched_sleep(u32 ms) {
    if (!ms) { sched_yield(); return; }
    sched_wait([] { return false; }, ms);
}
u32 thread_create(u32 fn, u32 arg) {
    return thread_new([fn, arg] { thread_exit(guest_call(fn, {arg})); })->handle;
}
void thread_create_host(std::function<void()> b) { thread_new(std::move(b))->prio = 15; }
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> fn) { ticks.push_back(std::move(fn)); }
void set_last_error(u32 e) { if (cur) cur->last_error = e; }
Cpu* cur_cpu() { return &cur->cpu; }

// Priority-aware round robin, like a uniprocessor Win9x: a ready higher-priority thread runs
// until it blocks. Lower-priority threads still get an occasional slice so nothing starves.
static void tick_all() { pump_host(); for (auto& f : ticks) f(); ddraw_tick(); script_tick(); }
static bool ready(Thread* t, u64& wake) {
    if (t->done || t->suspended) return false;
    if (!t->wait) return true;
    cur = t;
    bool r = true;
    if (t->wait()) t->wait = nullptr;
    else if (now_us() >= t->deadline) { t->wait = nullptr; t->timed_out = true; }
    else { wake = std::min(wake, t->deadline); r = false; }
    cur = nullptr;
    return r;
}
void sched_loop() {
    u64 last = 0, boost = 0; size_t rr = 0;
    for (;;) {
        u64 n = now_us();
        if (n - last >= 1000) { last = n; tick_all(); }
        u64 wake = ~0ull;
        Thread* best = nullptr; size_t bi = 0, cnt = threads.size();
        bool any = n - boost > 20000;
        for (size_t k = 0; k < cnt; k++) {
            size_t i = (rr + k) % cnt; Thread* t = threads[i];
            if (!ready(t, wake)) continue;
            if (!best || (!any && t->prio > best->prio)) { best = t; bi = i; }
        }
        if (!best) {
            n = now_us();
            u64 d = wake > n ? std::min<u64>(wake - n, 1000) : 0;
            if (d > 50) usleep(d);
            continue;
        }
        if (any) boost = n;
        rr = bi + 1;
        cur = best;
        fiber_switch(&sched_sp, best->sp);
        cur = nullptr;
    }
}

// ---------------- execution ----------------
static u64 slice_end;
// Games idle by polling the clock in a tight loop. When that happens, nap instead of burning a core.
bool g_idle_nap = true;
void spin_check(u64 limit) {
    if (!g_idle_nap) return;
    Thread* t = cur; u64 n = now_us();
    int k = limit > 20000;
    if (n - t->spin_ic[k] > 4000) { t->spin_ic[k] = n; t->spins[k] = 0; }
    // Dozens of idle polls inside a few milliseconds means the game is waiting on the clock.
    if (++t->spins[k] > (k ? 8 : 400)) { sched_sleep(1); t->spins[k] = k ? 6 : 300; t->spin_ic[k] = now_us(); }
}
// True when eip is inside a tiny loop that only reads and compares memory, i.e. waits for another thread or a timer.
static bool is_poll_loop(u32 eip) {
    u32 b, s;
    if (!vm_query(eip, b, s) || eip + 32 > b + s) return false;
    u32 p = eip; bool mem = false;
    for (int i = 0; i < 5; i++) {
        u8 op = r8(p), m = r8(p + 1);
        if (op >= 0x70 && op <= 0x7f) return mem && p + 2 + (s8)m == eip;
        if (op == 0xa1 || op == 0xa0) { mem = true; p += 5; continue; }
        if (op == 0x3d || op == 0xa9) { p += 5; continue; }
        if (op == 0x3c || op == 0xa8) { p += 2; continue; }
        int imm = 0;
        switch (op) {
        case 0x8a: case 0x8b: case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x84: case 0x85: break;
        case 0x80: case 0x83: if ((m >> 3 & 7) != 7) return false; imm = 1; break;
        case 0x81: if ((m >> 3 & 7) != 7) return false; imm = 4; break;
        case 0xf6: if (m >> 3 & 7) return false; imm = 1; break;
        case 0xf7: if (m >> 3 & 7) return false; imm = 4; break;
        default: return false;
        }
        int mod = m >> 6, rm = m & 7, len = 2 + imm;
        if (mod != 3) {
            mem = true;
            if (rm == 4) { len++; if (!mod && (r8(p + 2) & 7) == 5) len += 4; }
            else if (!mod && rm == 5) len += 4;
            len += mod == 1 ? 1 : mod == 2 ? 4 : 0;
        }
        p += len;
        if (p - eip > 16) return false;
    }
    return false;
}
static u32 jitter = 12345;
bool g_api_redirect;  // set by an API that has already placed the CPU registers and eip (SEH)
void run_guest(u32 stop) {
    Cpu* c = &cur->cpu;
    u32 poll_eip = 0, poll_r[8];
    for (;;) {
        // Varying the slice keeps preemption from landing on the same instruction of a spin loop.
        jitter = jitter * 1664525 + 1013904223;
        int i = cpu_run(c, 200000 + (jitter >> 13));
        if (i == CPU_BUDGET) {
            if (g_idle_nap) {
                if (c->eip == poll_eip && !memcmp(poll_r, c->r, 32)) { sched_sleep(1); continue; }
                poll_eip = 0;
                if (is_poll_loop(c->eip)) { poll_eip = c->eip; memcpy(poll_r, c->r, 32); }
            }
            if (now_us() >= slice_end) { sched_yield(); slice_end = now_us() + 3000; }
            continue;
        }
        poll_eip = 0;
        if (c->eip == stop) return;
        if (i >= (int)apis().size()) fatal("bad trap %d", i);
        Api& a = apis()[i];
        u32 sp = c->r[ESP];
        Args args{c, sp + 4};
        ring[ringi++ & 63] = {(u32)i, r32(sp), args[0], args[1], args[2], cur->id};
        if (!a.fn) fatal("unimplemented import %s!%s", a.dll.c_str(), a.name.c_str());
        a.calls++;
        if (a.frame) g_frames++;
        const char* prev = cur->in_api;
        cur->in_api = a.name.c_str();
        ApiFn fn = a.fn; int n = a.nargs;
        if (cfg.trace) logf("%s(%x, %x, %x, %x) <- %08x", a.name.c_str(), args[0], args[1], args[2], args[3], r32(sp));
        u32 ret = r32(sp);
        u32 v = fn(args);
        cur->in_api = prev;
        if (cfg.trace) logf("  %s = %x", apis()[i].name.c_str(), v);
        if (apis()[i].clock) spin_check(20000);
        if (g_api_redirect) g_api_redirect = false;
        else {
        c->r[EAX] = v;
        c->eip = ret;
        c->r[ESP] = sp + 4 + (n > 0 ? 4 * n : 0);
        }
        if ((ringi & 255) == 0 && now_us() >= slice_end) { sched_yield(); slice_end = now_us() + 3000; }
    }
}
u32 guest_call(u32 fn, std::initializer_list<u32> args) {
    Cpu* c = &cur->cpu;
    u32 saved[8]; memcpy(saved, c->r, 32); u32 eip = c->eip;
    u32 sp = (c->r[ESP] - 64) & ~15u;
    const u32* p = args.end();
    while (p != args.begin()) { sp -= 4; w32(sp, *--p); }
    sp -= 4; w32(sp, g_ret_thunk);
    c->r[ESP] = sp; c->eip = fn;
    cur->depth++;
    run_guest(g_ret_thunk);
    cur->depth--;
    u32 v = c->r[EAX];
    memcpy(c->r, saved, 32); c->eip = eip;
    return v;
}

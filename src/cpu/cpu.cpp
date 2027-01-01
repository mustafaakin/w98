// Public CPU interface.
#include "internal.h"
#include <time.h>
#include <cstdlib>

namespace x86 {
u64 g_icount = 0;
bool g_jit = false;

u64 tsc_now() {
    static u64 base = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    static u64 last = 0;
    u64 t = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - base) / 2 + 500000000ull;  // 500 MHz
    if (t <= last) t = last + 1;
    last = t;
    return t;
}
}  // namespace x86

using namespace x86;

static bool g_ready = false, g_ref = false;

void cpu_global_init(bool use_jit) {
    if (g_jit) { jit_shutdown(); g_jit = false; }
    fast_reset();
    g_ready = true;
    port_reset();
    const char* e = getenv("W98_CPU");
    g_ref = e && !strcmp(e, "ref");
    if (use_jit && !g_ref) {
        g_jit = jit_init();
        if (!g_jit) { fast_reset(); logf("cpu: JIT unavailable, using interpreter"); }
    }
}

void cpu_init(Cpu* c) {
    memset(c, 0, sizeof *c);
    Priv* p = P(c);
    p->flags = 0x202;
    fpu_reset(p);
    p->fcw = 0x27F;
    // Windows 9x flat selectors.
    p->seg[0] = 0x013F; p->seg[1] = 0x0137; p->seg[2] = 0x013F; p->seg[3] = 0x013F;
    p->seg[4] = 0x0E3F; p->seg[5] = 0;
}

int cpu_run(Cpu* c, s64 budget) {
    if (!g_ready) cpu_global_init(false);
    if (g_jit) return jit_run(c, budget);
    return g_ref ? interp_run(c, budget) : fast_run(c, budget);
}

void cpu_invalidate(u32 addr, u32 len) { cache_invalidate(addr, len); }

u64 cpu_icount() { return g_icount; }

const char* cpu_backend() { return g_jit ? "jit-arm64" : g_ref ? "interp-ref" : "interp-threaded"; }

// W98_DOSFPS=1 logs how many distinct frames the game produced per second, next to the CPU rate.
#include "dos.h"
#include <cstdlib>

namespace dos {
extern u64 mach_icount;
void cpu_fast_stats();
void cpu_frame_stat(const u32* px, int n) {
    static const bool on = getenv("W98_DOSFPS") != nullptr;
    if (!on) return;
    static u64 last, t0, e0, i0; static int uniq, total;
    u64 h = 1469598103934665603ull;
    for (int i = 0; i < n; i += 7) h = (h ^ px[i]) * 1099511628211ull;
    total++; if (h != last) { uniq++; last = h; }
    u64 t = now_us();
    if (!t0) { t0 = t; e0 = emu_ns(); i0 = mach_icount; return; }
    if (t - t0 >= 2000000) {
        double s = (t - t0) / 1e6;
        logf("dosfps %.1f game fps of %.1f, %.0f MIPS, %.2fx realtime", uniq / s, total / s, (mach_icount - i0) / s / 1e6, (emu_ns() - e0) / 1e9 / s);
        if (getenv("W98_DOSFPS")[0] == '2') cpu_fast_stats();
        t0 = t; e0 = emu_ns(); i0 = mach_icount; uniq = total = 0;
    }
}
}

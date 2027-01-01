#include "audio.h"

using namespace aud;

namespace {
enum : u32 { TIMERR_NOCANDO = 97 };
constexpr u32 TMIN = 1, TMAX = 1000000;

struct Timer { u32 id, cb, user, flags; u64 period, next; };
std::map<u32, Timer> timers;
u32 next_id = 1;
bool running;

Timer* due(u64 t) {
    Timer* best = nullptr;
    for (auto& [id, tm] : timers) if (tm.next <= t && (!best || tm.next < best->next)) best = &tm;
    return best;
}

void fire(const Timer& tm) {
    if (tm.flags & 0x10) event_set(tm.cb);
    else if (tm.flags & 0x20) {
        bool ok;
        call_api("kernel32.dll", "PulseEvent", {tm.cb}, &ok);
        if (!ok) event_set(tm.cb);
    } else guest_call(tm.cb, {tm.id, 0, tm.user, 0, 0});
}

void loop() {
    for (;;) {
        sched_wait([] { return due(now_us()) != nullptr; }, 0xFFFFFFFF);
        int burst = 0;
        while (Timer* tm = due(now_us())) {
            Timer c = *tm;
            if (tm->flags & 1) {
                u64 t = now_us();
                // Catch up a bounded backlog; drop the rest.
                u64 maxlag = std::min<u64>(tm->period * 20, std::max<u64>(tm->period, 200000));
                if (t - tm->next > maxlag) tm->next = t - maxlag + tm->period;
                tm->next += tm->period;
            } else timers.erase(c.id);
            fire(c);
            if (++burst >= 32) { burst = 0; sched_yield(); }
        }
    }
}
}  // namespace

API("winmm.dll", timeGetTime, 0) { return now_ms(); }
API("winmm.dll", timeBeginPeriod, 1) { return a[0] >= TMIN && a[0] <= TMAX ? 0 : TIMERR_NOCANDO; }
API("winmm.dll", timeEndPeriod, 1) { return a[0] >= TMIN && a[0] <= TMAX ? 0 : TIMERR_NOCANDO; }
API("winmm.dll", timeGetDevCaps, 2) {
    if (!gok(a[0]) || a[1] < 8) return TIMERR_NOCANDO;
    w32(a[0], TMIN); w32(a[0] + 4, TMAX);
    return 0;
}
API("winmm.dll", timeGetSystemTime, 2) {
    if (!gok(a[0]) || a[1] < 8) return TIMERR_NOCANDO;
    w32(a[0], 1); w32(a[0] + 4, now_ms());
    return 0;
}
API("winmm.dll", timeSetEvent, 5) {
    u32 delay = a[0];
    if (delay > TMAX || !a[2]) return 0;
    if (!delay) delay = 1;
    u32 id = next_id++;
    if (next_id > 0xFFFF) next_id = 1;
    u64 per = delay * 1000ull;
    timers[id] = {id, a[2], a[3], a[4], per, now_us() + per};
    if (!running) { running = true; thread_create_host(loop); }
    return id;
}
API("winmm.dll", timeKillEvent, 1) { return timers.erase(a[0]) ? 0 : TIMERR_NOCANDO; }

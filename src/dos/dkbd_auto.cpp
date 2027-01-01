// doskeys=<when>:<key>,... answers startup prompts.
//   <when> is a delay in seconds after the previous key, "?" to wait until the game blocks for a key,
//   or "*" to wait until the game has been polling the keyboard for a second.
// dosboost=1 fast-forwards the intro until the first "?" or "*" key is due.
#include "dmach.h"

namespace dos {

static std::vector<std::pair<std::string, std::string>> autokeys;
static size_t autopos;
static bool autowait, blocked, polling;
static u64 poll_first, poll_last;

static void autonext();
static void autopress() {
    std::string k = autokeys[autopos++].second;
    KTRACE("doskeys: %s", k.c_str());
    w98_key(k, true);
    sched(100000000, [k] { w98_key(k, false); autonext(); });
}
static void autocheck() {
    if (!autowait) return;
    u16 k;
    u64 t = emu_ns();
    bool ready = blocked || (polling && poll_first && t - poll_last < 500000000 && poll_last - poll_first > 1000000000ull);
    if (ready && !kbd_peek(k)) { autowait = false; mach_turbo(false); sched(150000000, autopress); return; }
    sched(50000000, autocheck);
}
static void autonext() {
    if (autopos >= autokeys.size()) return;
    auto& d = autokeys[autopos].first;
    if (d == "?" || d == "*") { autowait = true; polling = d == "*"; poll_first = 0; sched(50000000, autocheck); }
    else sched(u64(atof(d.c_str()) * 1e9), autopress);
}
void kbd_auto_waiting(bool on) { blocked = on; }
void kbd_auto_poll() {
    if (!autowait || !polling) return;
    u64 t = emu_ns();
    if (!poll_first || t - poll_last > 500000000) poll_first = t + 1;
    poll_last = t;
}
void kbd_auto_init() {
    for (auto& e : split_str(g_game.get("doskeys"), ',')) {
        size_t c = e.find(':');
        if (c == e.npos) { logf("bad doskeys entry %s", e.c_str()); continue; }
        autokeys.push_back({e.substr(0, c), e.substr(c + 1)});
    }
    if (!autokeys.empty() && g_game.get("dosboost") == "1") mach_turbo(true);
    autonext();
}

}  // namespace dos

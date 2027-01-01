// Per-frame renderer counters, logged every few seconds with --gstat.
#pragma once
#include "rt.h"
#include <cstdio>
#include <string>

namespace gstat {
enum C { FLUSH, PASS, DRAW, VERT, STATE, READ, UP, UPPX, TEX, TEXPX, LOCK, LOCKW, CLEAR, RESOLVE, NC };
enum T { T_ENC, T_WAIT, T_READ, T_SYNC, T_TEX, T_PRES, T_GPU, T_DRAW, NT };
struct S { bool on = false; double c[NC] = {}, t[NT] = {}; int frames = 0; u64 t0 = 0; };
inline S g;
inline void add(C c, double n = 1) { if (g.on) g.c[c] += n; }
struct Scope {
    T t; u64 a;
    explicit Scope(T t) : t(t), a(g.on ? now_us() : 0) {}
    ~Scope() { if (g.on) g.t[t] += (now_us() - a) / 1000.0; }
};
inline void frame() {
    if (!g.on) return;
    u64 n = now_us();
    if (!g.t0) { g.t0 = n; return; }
    g.frames++;
    if (n - g.t0 < 3000000) return;
    static const char* cn[] = {"flush", "pass", "draw", "vert", "state", "read", "up", "uppx", "tex", "texpx", "lock", "lockw", "clear", "resolve"};
    static const char* tn[] = {"enc", "wait", "rd", "sync", "tex", "pres", "gpu"};
    std::string s; char b[64];
    snprintf(b, sizeof b, "gstat %.1f fps:", g.frames * 1e6 / (n - g.t0)); s = b;
    for (int i = 0; i < NC; i++) if (g.c[i]) { snprintf(b, sizeof b, " %s=%.1f", cn[i], g.c[i] / g.frames); s += b; }
    s += " | ms";
    for (int i = 0; i < NT; i++) if (g.t[i]) { snprintf(b, sizeof b, " %s=%.2f", tn[i], g.t[i] / g.frames); s += b; }
    logf("%s", s.c_str());
    g = S{}; g.on = true; g.t0 = n;
}
}  // namespace gstat

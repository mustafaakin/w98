// Standalone audio tests with stubbed runtime services and a virtual clock.
#include "rt.h"
#include "host.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); _exit(1); } } while (0)
#define NEAR(a, b, tol) do { double a_ = (a), b_ = (b); if (fabs(a_ - b_) > (tol)) { fprintf(stderr, "%s:%d: %s = %g, want %g\n", __FILE__, __LINE__, #a, a_, b_); _exit(1); } } while (0)

// ---------------- runtime stubs ----------------
u8* MEM;
Config cfg;
bool g_verbose;
PadState g_pad;
static std::atomic<u64> clock_us{10000000};
u64 now_us() { return clock_us; }
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
void fatal(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); _exit(2); }

static u32 heap = 0x100000;
static std::map<u32, u32> sizes;
u32 galloc(u32 n) { u32 p = heap; heap += (n + 15) & ~15u; sizes[p] = n; memset(MEM + p, 0, n); return p; }
void gfree(u32 p) { CHECK(!p || sizes.erase(p)); }
u32 gsize(u32 p) { return sizes[p]; }
u32 grealloc(u32 p, u32 n) { u32 q = galloc(n); memcpy(MEM + q, MEM + p, std::min(n, sizes[p])); gfree(p); return q; }
u32 gstrdup(const std::string& s) { u32 p = galloc(s.size() + 1); strcpy((char*)MEM + p, s.c_str()); return p; }
void gstrcpy(u32 d, const std::string& s, u32 cap) { if (d && cap) { u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0; } }

struct Api { ApiFn fn; int n; std::function<u32(std::vector<u32>)> host; };
static std::vector<Api>& apis() { static std::vector<Api> v; return v; }
static std::map<std::string, u32>& names() { static std::map<std::string, u32> m; return m; }
u32 api_thunk(const char*, int n, ApiFn fn) { apis().push_back({fn, n, nullptr}); return TRAP_BASE + 4 * (apis().size() - 1); }
void api_def(const char* dll, const char* name, int n, ApiFn fn) { CHECK(!names().count(std::string(dll) + "!" + name)); names()[std::string(dll) + "!" + name] = api_thunk(name, n, fn); }
u32 api_find(const char* dll, const char* name) { auto it = names().find(std::string(dll) + "!" + name); return it == names().end() ? 0 : it->second; }
static u32 callback(std::function<u32(std::vector<u32>)> f) { apis().push_back({nullptr, 0, f}); return TRAP_BASE + 4 * (apis().size() - 1); }

static bool in_tick;
static int depth;
static u32 invoke(u32 fn, std::vector<u32> args) {
    CHECK(fn >= TRAP_BASE && (fn - TRAP_BASE) / 4 < apis().size());
    Api a = apis()[(fn - TRAP_BASE) / 4];
    if (a.host) return a.host(args);
    CHECK(int(args.size()) == a.n);
    static u32 stack = galloc(0x10000);
    u32 sp = stack + 0x100 * depth++;
    memset(MEM + sp, 0, 0x100);
    memcpy(MEM + sp, args.data(), 4 * args.size());
    u32 r = a.fn(Args{nullptr, sp});
    depth--;
    return r;
}
u32 guest_call(u32 fn, std::initializer_list<u32> args) { CHECK(!in_tick); return invoke(fn, args); }
u32 com_vtable(const char* i, std::initializer_list<ComMethod> m) { u32 v = galloc(4 * m.size()), k = 0; for (auto& e : m) w32(v + 4 * k++, api_thunk(i, e.nargs + 1, e.fn)); return v; }
u32 com_new(u32 v, u32 id) { u32 o = galloc(16); w32(o, v); w32(o + 4, id); return o; }
std::string guid_str(u32) { return "guid"; }

// Cooperative fibers: one thread each, passing a baton.
struct Fiber { std::function<void()> body; std::function<bool()> wait; u64 deadline = 0; bool done = false; };
static std::vector<Fiber*> fibers;
static Fiber* curf;
static std::mutex bm; static std::condition_variable bc;
static Fiber* baton;
static void to_sched() { std::unique_lock l(bm); Fiber* me = baton; baton = nullptr; bc.notify_all(); bc.wait(l, [&] { return baton == me; }); }
static void resume(Fiber* f) {
    std::unique_lock l(bm); curf = baton = f; bc.notify_all();
    bc.wait(l, [] { return !baton; }); curf = nullptr;
}
void thread_create_host(std::function<void()> b) {
    Fiber* f = new Fiber; f->body = b; fibers.push_back(f);
    std::thread([f] { { std::unique_lock l(bm); bc.wait(l, [&] { return baton == f; }); } f->body(); f->done = true; to_sched(); }).detach();
}
static void step(u64 us);
void rt_yield() { if (curf) to_sched(); else step(1000); }
bool sched_wait(std::function<bool()> p, u32 ms) {
    u64 dl = ms == 0xFFFFFFFF ? ~0ull : now_us() + ms * 1000ull;
    if (!curf) { while (!p()) { if (now_us() >= dl) return false; step(1000); } return true; }
    if (p()) return true;
    curf->wait = p; curf->deadline = dl; to_sched();
    return p();
}
void sched_sleep(u32 ms) { sched_wait([] { return false; }, ms); }
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> f) { ticks.push_back(f); }
static void pump() {
    in_tick = true; for (auto& t : ticks) t(); in_tick = false;
    for (size_t i = 0; i < fibers.size(); i++) {
        Fiber* f = fibers[i];
        if (f->done) continue;
        if (f->wait) { if (!f->wait() && now_us() < f->deadline) continue; f->wait = nullptr; }
        resume(f);
    }
}
static void step(u64 us) { while (us) { u64 k = std::min<u64>(us, 1000); clock_us += k; us -= k; pump(); } }
static void ms(int n) { step(n * 1000ull); }

static std::set<u32> events;
void event_set(u32 h) { events.insert(h); }
struct Msg { u32 h, m, w, l; };
static std::vector<Msg> msgs;
void post_message(u32 h, u32 m, u32 w, u32 l) { msgs.push_back({h, m, w, l}); }
u32 main_hwnd() { return 0x100; }

static std::map<std::string, std::vector<u8>> fs;
struct VFile { std::vector<u8>* d; s64 pos; bool w; };
VFile* vfs_open(const std::string& p, bool w, bool c, bool t) {
    if (!fs.count(p) && !c) return nullptr;
    if (t) fs[p].clear();
    return new VFile{&fs[p], 0, w || c};
}
s64 vfs_read(VFile* f, void* b, u32 n) { s64 k = std::clamp<s64>(s64(f->d->size()) - f->pos, 0, n); if (k) memcpy(b, f->d->data() + f->pos, k); f->pos += k; return k; }
s64 vfs_write(VFile* f, const void* b, u32 n) { if (!f->w) return -1; if (f->pos + n > s64(f->d->size())) f->d->resize(f->pos + n); memcpy(f->d->data() + f->pos, b, n); f->pos += n; return n; }
s64 vfs_seek(VFile* f, s64 o, int w) { s64 n = w == 0 ? o : w == 1 ? f->pos + o : s64(f->d->size()) + o; if (n < 0) return -1; return f->pos = n; }
s64 vfs_size(VFile* f) { return f->d->size(); }
void vfs_close(VFile* f) { delete f; }
bool vfs_load(const std::string& p, std::vector<u8>& o) { if (!fs.count(p)) return false; o = fs[p]; return true; }
VFile* handle_file(u32) { return nullptr; }

// Disc: 1 data track, then audio tracks of 1s and 2s.
static const u32 trk[4] = {0, 100, 175, 325};
int cd_tracks() { return 3; }
bool cd_track(int n, u32& s, u32& l, bool& a) { if (n < 1 || n > 3) return false; s = trk[n - 1]; l = trk[n] - s; a = n > 1; return true; }
bool cd_read_audio(u32 lba, u32 n, void* o) {
    CHECK(lba >= 100 && lba + n <= 325);
    for (u32 i = 0; i < n * 1176; i++) ((s16*)o)[i] = 4000;
    return true;
}
static AudioCb host_cb;
void host_audio_start(AudioCb cb) { host_cb = cb; }

// ---------------- helpers ----------------
static u32 W(const char* n, std::vector<u32> a = {}) { u32 f = api_find("winmm.dll", n); CHECK(f); return invoke(f, a); }
static u32 D(const char* n, std::vector<u32> a) { u32 f = api_find("dsound.dll", n); CHECK(f); return invoke(f, a); }
static u32 M(u32 o, int i, std::vector<u32> a = {}) { a.insert(a.begin(), o); return invoke(r32(r32(o) + 4 * i), a); }
static u32 fcc(const char* s) { u32 v; memcpy(&v, s, 4); return v; }
static u32 F(float f) { u32 v; memcpy(&v, &f, 4); return v; }
static u32 S;
static u32 fmt(int rate, int ch, int bits) {
    u32 p = galloc(18); w16(p, 1); w16(p + 2, ch); w32(p + 4, rate); w32(p + 8, rate * ch * bits / 8); w16(p + 12, ch * bits / 8); w16(p + 14, bits); return p;
}
static std::vector<u8> make_wav(int rate, int frames, s16 v) {
    std::vector<u8> d(44 + frames * 2);
    auto p32 = [&](int o, u32 x) { memcpy(&d[o], &x, 4); };
    auto p16 = [&](int o, u16 x) { memcpy(&d[o], &x, 2); };
    p32(0, fcc("RIFF")); p32(4, d.size() - 8); p32(8, fcc("WAVE")); p32(12, fcc("fmt ")); p32(16, 16);
    p16(20, 1); p16(22, 1); p32(24, rate); p32(28, rate * 2); p16(32, 2); p16(34, 16);
    p32(36, fcc("data")); p32(40, frames * 2);
    for (int i = 0; i < frames; i++) p16(44 + 2 * i, v);
    return d;
}
// Most recent mixed frame.
static std::pair<int, int> level() {
    FILE* f = fopen(getenv("W98_WAV"), "rb"); CHECK(f);
    u32 h[11]; CHECK(fread(h, 4, 11, f) == 11);
    CHECK(h[0] == fcc("RIFF") && h[6] == 44100 && h[9] == fcc("data"));
    fseek(f, 0, SEEK_END); CHECK(ftell(f) == 44 + h[10]);
    s16 s[2]; fseek(f, -4, SEEK_END); CHECK(fread(s, 2, 2, f) == 2); fclose(f);
    return {s[0], s[1]};
}

// ---------------- DirectSound ----------------
enum { QI, ADDREF, RELEASE, CREATE = 3, DSCAPS, DUP, COOP };
enum { CAPS = 3, GETPOS, GETFMT, GETVOL, GETPAN, GETFREQ, STATUS, BINIT, LOCK, PLAY, SETPOS, SETFMT, SETVOL, SETPAN, SETFREQ, STOP, UNLOCK };

static u32 mkbuf(u32 ds, u32 flags, u32 bytes, u32 f) {
    u32 d = galloc(20); w32(d, 20); w32(d + 4, flags); w32(d + 8, bytes); w32(d + 16, f);
    CHECK(M(ds, CREATE, {d, S, 0}) == 0); return r32(S);
}
static u32 lockall(u32 b) { CHECK(M(b, LOCK, {0, 0, S, S + 4, S + 8, S + 12, 2}) == 0); u32 p = r32(S); M(b, UNLOCK, {p, r32(S + 4), 0, 0}); return p; }
static u32 pos(u32 b) { CHECK(M(b, GETPOS, {S, S + 4}) == 0); return r32(S); }
static u32 get1(u32 b, int m) { CHECK(M(b, m, {S}) == 0); return r32(S); }
static u32 qi(u32 o, u32 id) { u32 g = galloc(16); w32(g, id); return M(o, QI, {g, S}) ? 0 : r32(S); }

static void test_dsound() {
    int n = 0;
    CHECK(D("#2", {callback([&](std::vector<u32> a) { CHECK(a[3] == 77); n++; return 1u; }), 77}) == 0 && n >= 1);
    CHECK(api_find("dsound.dll", "DirectSoundCreate") && api_find("dsound.dll", "DirectSoundEnumerateA"));
    CHECK(D("#1", {0, S, 0}) == 0);
    u32 ds = r32(S);
    CHECK(M(ds, COOP, {0x100, 2}) == 0);
    u32 c = galloc(96); w32(c, 96); CHECK(M(ds, DSCAPS, {c}) == 0 && r32(c + 4));

    u32 prim = mkbuf(ds, 1 | 0x10, 0, 0);
    CHECK(M(prim, SETFMT, {fmt(44100, 2, 16)}) == 0);
    CHECK(M(prim, GETFMT, {S + 64, 18, S}) == 0 && r32(S + 68) == 44100);

    // 1 second of 22050 Hz mono.
    u32 b = mkbuf(ds, 0x1E0, 44100, fmt(22050, 1, 16));
    u32 data = lockall(b);
    for (int i = 0; i < 22050; i++) w16(data + 2 * i, 10000);
    CHECK(M(b, LOCK, {44000, 200, S, S + 4, S + 8, S + 12, 0}) == 0);
    CHECK(r32(S) == data + 44000 && r32(S + 4) == 100 && r32(S + 8) == data && r32(S + 12) == 100);

    u32 nt = qi(b, 0xB0210783); CHECK(nt);
    u32 np = galloc(16); w32(np, 4410); w32(np + 4, 11); w32(np + 8, 0xFFFFFFFF); w32(np + 12, 12);
    CHECK(M(nt, 3, {2, np}) == 0);

    CHECK(M(b, PLAY, {0, 0, 1}) == 0 && get1(b, STATUS) == 5);
    u32 last = 0;
    for (int i = 0; i < 90; i++) { ms(1); u32 p = pos(b); CHECK(p > last); last = p; }
    CHECK(!events.count(11));
    NEAR(r32(S + 4) - last, 0.015 * 44100, 0.005 * 44100);
    ms(20);
    CHECK(events.count(11));
    NEAR(pos(b), 0.110 * 44100, 4);
    NEAR(level().first, 10000, 2); NEAR(level().second, 10000, 2);

    M(b, SETVOL, {u32(-2000)}); ms(10); NEAR(level().first, 1000, 3);
    CHECK(s32(get1(b, GETVOL)) == -2000);
    M(b, SETVOL, {0}); M(b, SETPAN, {10000}); ms(10);
    CHECK(level().first == 0); NEAR(level().second, 10000, 2);
    M(b, SETPAN, {0});
    M(prim, SETVOL, {u32(-2000)}); ms(10); NEAR(level().first, 1000, 3);
    M(prim, SETVOL, {0});

    // Duplicate shares memory.
    CHECK(M(ds, DUP, {b, S}) == 0); u32 d = r32(S);
    CHECK(lockall(d) == data);
    M(d, PLAY, {0, 0, 0}); ms(10); NEAR(level().first, 20000, 3);
    CHECK(M(d, RELEASE) == 0); ms(10); NEAR(level().first, 10000, 2);

    // Double frequency, wrap around.
    M(b, SETFREQ, {44100});
    u32 p0 = pos(b); ms(100); NEAR(pos(b), p0 + 8820, 6);
    events.clear(); ms(500); CHECK(events.count(11));
    M(b, STOP); CHECK(events.count(12) && get1(b, STATUS) == 0);
    p0 = pos(b); ms(20); CHECK(pos(b) == p0 && level().first == 0);

    // One shot ends and rewinds.
    events.clear();
    CHECK(M(b, SETPOS, {44100 - 882}) == 0);
    M(b, PLAY, {0, 0, 0}); ms(30);
    CHECK(events.count(12) && get1(b, STATUS) == 0 && pos(b) == 0);
    CHECK(M(nt, RELEASE) == 0 && M(b, RELEASE) == 0);

    // 3D
    u32 b3 = mkbuf(ds, 0x10, 8000, fmt(8000, 1, 8));
    memset(MEM + lockall(b3), 0xC0, 8000);
    u32 i3 = qi(b3, 0x279AFA86), li = qi(prim, 0x279AFA84); CHECK(i3 && li);
    CHECK(M(i3, 19, {F(0), 0, F(1), 0}) == 0);
    M(b3, PLAY, {0, 0, 1}); ms(10);
    int near_ = level().first; NEAR(near_, 16384, 4);
    M(i3, 19, {0, 0, F(4), 0}); ms(10); NEAR(level().first, near_ / 4, 4);
    M(i3, 19, {F(1), 0, 0, 0}); ms(10); CHECK(level().second > level().first);
    CHECK(M(i3, 10, {S}) == 0 && rf(S) == 1);
    CHECK(M(li, 14, {F(1), 0, 0, 0}) == 0 && M(li, 17) == 0);
    M(i3, RELEASE); M(li, RELEASE); M(b3, RELEASE); M(prim, RELEASE);
    CHECK(M(ds, RELEASE) == 0);
    ms(5); CHECK(level().first == 0);
}

// ---------------- timers ----------------
static void test_timers() {
    CHECK(W("timeBeginPeriod", {1}) == 0);
    CHECK(W("timeGetDevCaps", {S, 8}) == 0 && r32(S) == 1);
    u32 t0 = W("timeGetTime");
    int n = 0; u32 id = 0;
    u32 cb = callback([&](std::vector<u32> a) { CHECK(a.size() == 5 && a[0] == id && !a[1] && a[2] == 99 && !a[3] && !a[4] && curf); n++; return 0u; });
    id = W("timeSetEvent", {10, 1, cb, 99, 1}); CHECK(id);
    ms(100); CHECK(n == 10 && W("timeGetTime") == t0 + 100);
    n = 0; clock_us += 50000; pump(); CHECK(n == 5);        // catch up
    n = 0; clock_us += 5000000; ms(1); CHECK(n > 0 && n <= 25);  // bounded
    CHECK(W("timeKillEvent", {id}) == 0 && W("timeKillEvent", {id}) != 0);
    n = 0; ms(50); CHECK(n == 0);
    id = W("timeSetEvent", {10, 1, cb, 99, 0}); ms(50); CHECK(n == 1);
    CHECK(W("timeSetEvent", {5, 1, 21, 0, 0x10}) && W("timeSetEvent", {5, 1, 22, 0, 0x20}));
    ms(10); CHECK(events.count(21) && events.count(22));
    CHECK(W("timeEndPeriod", {1}) == 0);
}

// ---------------- waveOut ----------------
static u32 whdr(u32 bytes) {
    u32 h = galloc(32), d = galloc(bytes);
    for (u32 i = 0; i < bytes; i += 2) w16(d + i, 8000);
    w32(h, d); w32(h + 4, bytes); return h;
}
static void test_wave() {
    u32 f = fmt(44100, 1, 16);
    CHECK(W("waveOutGetNumDevs") == 1);
    CHECK(W("waveOutGetDevCapsA", {0, S, 52}) == 0 && r16(S + 44) == 2);
    CHECK(W("waveOutOpen", {0, 0xFFFFFFFF, f, 0, 0, 1}) == 0);
    u32 bad = fmt(44100, 1, 16); w16(bad, 0x55);
    CHECK(W("waveOutOpen", {0, 0, bad, 0, 0, 1}) == 32);

    std::vector<std::vector<u32>> calls;
    u32 cb = callback([&](std::vector<u32> a) { calls.push_back(a); return 0u; });
    CHECK(W("waveOutOpen", {S, 0, f, cb, 55, 0x30000}) == 0);
    u32 h = r32(S);
    CHECK(calls.size() == 1 && calls[0][0] == h && calls[0][1] == 0x3BB && calls[0][2] == 55);
    CHECK(W("waveOutGetID", {h, S}) == 0 && r32(S) == 0);

    u32 a = whdr(8820), b = whdr(8820);  // 100 ms each
    CHECK(W("waveOutWrite", {h, a, 32}) == 34);
    CHECK(!W("waveOutPrepareHeader", {h, a, 32}) && !W("waveOutPrepareHeader", {h, b, 32}));
    CHECK(!W("waveOutWrite", {h, a, 32}) && !W("waveOutWrite", {h, b, 32}));
    CHECK(r32(a + 16) & 0x10);
    CHECK(W("waveOutClose", {h}) == 33 && W("waveOutUnprepareHeader", {h, a, 32}) == 33);
    ms(50);
    NEAR(level().first, 8000, 2);
    w32(S, 1); CHECK(!W("waveOutGetPosition", {h, S, 12})); NEAR(r32(S + 4), 50, 1);
    W("waveOutPause", {h}); ms(100);
    w32(S, 2); W("waveOutGetPosition", {h, S, 12}); NEAR(r32(S + 4), 2205, 2);
    CHECK(calls.size() == 1);
    W("waveOutRestart", {h});
    CHECK(!W("waveOutSetVolume", {h, 0x0000FFFF}) && !W("waveOutGetVolume", {0, S}) && r32(S) == 0xFFFF);
    ms(60);
    NEAR(level().first, 8000, 2); CHECK(level().second == 0);
    W("waveOutSetVolume", {h, 0xFFFFFFFF});
    CHECK(calls.size() == 2 && calls[1][1] == 0x3BD && calls[1][3] == a && (r32(a + 16) & 0x11) == 1);
    CHECK(!W("waveOutReset", {h}));
    CHECK(calls.size() == 3 && calls[2][3] == b && (r32(b + 16) & 1));
    w32(S, 4); W("waveOutGetPosition", {h, S, 12}); CHECK(r32(S + 4) == 0);

    // Looped header plays three times.
    w32(a + 16, r32(a + 16) | 0xC); w32(a + 20, 3);
    W("waveOutWrite", {h, a, 32});
    ms(250); CHECK(calls.size() == 3);
    ms(100); CHECK(calls.size() == 4);
    w32(a + 16, r32(a + 16) & ~0xC);
    CHECK(!W("waveOutUnprepareHeader", {h, a, 32}) && !W("waveOutClose", {h}));
    CHECK(calls.back()[1] == 0x3BC);

    // Window, event and thread callbacks.
    W("waveOutOpen", {S, 0, f, 0x200, 0, 0x10000}); h = r32(S);
    msgs.clear();
    W("waveOutPrepareHeader", {h, a, 32}); W("waveOutWrite", {h, a, 32}); ms(120);
    CHECK(msgs.size() == 1 && msgs[0].h == 0x200 && msgs[0].m == 0x3BD && msgs[0].w == h && msgs[0].l == a);
    W("waveOutClose", {h});
    W("waveOutOpen", {S, 0, f, 31, 0, 0x50000}); h = r32(S);
    CHECK(events.erase(31));
    W("waveOutWrite", {h, a, 32}); ms(120); CHECK(events.count(31));
    W("waveOutClose", {h});
    static int tmsg; api_def("user32.dll", "PostThreadMessageA", 4, [](const Args& x) -> u32 { CHECK(x[0] == 0x104); tmsg = x[1]; return 1; });
    W("waveOutOpen", {S, 0, f, 0x104, 0, 0x20000}); h = r32(S);
    CHECK(tmsg == 0x3BB);
    W("waveOutWrite", {h, a, 32}); ms(120); CHECK(tmsg == 0x3BD);
    W("waveOutClose", {h});

    // PlaySound
    fs["beep.wav"] = make_wav(22050, 2205, 6000);
    u32 name = gstrdup("beep.wav");
    CHECK(W("PlaySoundA", {name, 0, 0x20001}));
    ms(20); NEAR(level().first, 6000, 2);
    CHECK(W("PlaySoundA", {0, 0, 0})); ms(5); CHECK(level().first == 0);
    u64 t = now_us();
    CHECK(W("sndPlaySoundA", {name, 0})); CHECK(now_us() - t >= 99000);
    CHECK(!W("PlaySoundA", {gstrdup("nope.wav"), 0, 0x20003}));
}

// ---------------- mmio ----------------
static void test_mmio() {
    auto wav = make_wav(22050, 10000, 0);
    for (size_t i = 44; i < wav.size(); i++) wav[i] = u8(i * 7);
    fs["big.wav"] = wav;
    u32 h = W("mmioOpenA", {gstrdup("big.wav"), 0, 0x10000}); CHECK(h);
    u32 riff = galloc(20), ck = galloc(20), info = galloc(72), out = galloc(30000);
    w32(riff + 8, fcc("WAVE"));
    CHECK(!W("mmioDescend", {h, riff, 0, 0x20}));
    w32(ck, W("mmioStringToFOURCCA", {gstrdup("fmt "), 0}));
    CHECK(!W("mmioDescend", {h, ck, riff, 0x10}) && r32(ck + 4) == 16);
    CHECK(W("mmioRead", {h, out, 16}) == 16 && r32(out + 4) == 22050);
    CHECK(!W("mmioAscend", {h, ck, 0}));
    w32(ck, fcc("nope")); CHECK(W("mmioDescend", {h, ck, riff, 0x10}) == 265);
    w32(ck, fcc("data")); CHECK(!W("mmioDescend", {h, ck, riff, 0x10}));
    u32 n = r32(ck + 4); CHECK(n == 20000 && r32(ck + 12) == 44);
    // Direct buffer access, as in the DirectX SDK wave loader.
    CHECK(!W("mmioGetInfo", {h, info, 0}));
    for (u32 i = 0; i < n; i++) {
        if (r32(info + 28) == r32(info + 32)) { CHECK(!W("mmioAdvance", {h, info, 0})); CHECK(r32(info + 28) != r32(info + 32)); }
        u32 p = r32(info + 28); w8(out + i, r8(p)); w32(info + 28, p + 1);
    }
    CHECK(!memcmp(MEM + out, &wav[44], n));
    CHECK(!W("mmioSetInfo", {h, info, 0}));
    CHECK(W("mmioSeek", {h, 0, 1}) == wav.size());
    CHECK(W("mmioRead", {h, out, 10}) == 0);
    CHECK(W("mmioSeek", {h, 100, 0}) == 100 && W("mmioRead", {h, out, 12000}) == 12000 && !memcmp(MEM + out, &wav[100], 12000));
    CHECK(W("mmioSeek", {h, u32(-4), 2}) == wav.size() - 4);
    CHECK(!W("mmioClose", {h, 0}));

    // Memory file.
    u32 mem = galloc(wav.size()); memcpy(MEM + mem, wav.data(), wav.size());
    memset(MEM + info, 0, 72); w32(info + 4, fcc("MEM ")); w32(info + 20, wav.size()); w32(info + 24, mem);
    h = W("mmioOpenA", {0, info, 0}); CHECK(h);
    CHECK(!W("mmioDescend", {h, riff, 0, 0}) && r32(riff + 8) == fcc("WAVE"));
    w32(ck, fcc("data")); CHECK(!W("mmioDescend", {h, ck, riff, 0x10}));
    CHECK(!W("mmioGetInfo", {h, info, 0}) && r32(info + 28) == mem + 44 && r32(info + 32) == mem + wav.size());
    CHECK(W("mmioRead", {h, out, 30000}) == 20000);
    W("mmioClose", {h, 0});

    // Writing chunks.
    h = W("mmioOpenA", {gstrdup("new.wav"), 0, 0x11001}); CHECK(h);
    w32(riff + 8, fcc("WAVE")); CHECK(!W("mmioCreateChunk", {h, riff, 0x20}));
    w32(ck, fcc("data")); CHECK(!W("mmioCreateChunk", {h, ck, 0}));
    memcpy(MEM + out, "abc", 3); CHECK(W("mmioWrite", {h, out, 3}) == 3);
    CHECK(!W("mmioGetInfo", {h, info, 0}));
    u32 p = r32(info + 28); memcpy(MEM + p, "de", 2); w32(info + 28, p + 2); w32(info, r32(info) | 0x10000000);
    CHECK(!W("mmioSetInfo", {h, info, 0}) && !W("mmioFlush", {h, 0}));
    CHECK(!W("mmioAscend", {h, ck, 0}) && r32(ck + 4) == 5);
    CHECK(!W("mmioAscend", {h, riff, 0}) && r32(riff + 4) == 18);
    CHECK(!W("mmioClose", {h, 0}));
    auto& o = fs["new.wav"];
    CHECK(o.size() == 26 && o[4] == 18 && o[16] == 5 && !memcmp(&o[20], "abcde", 5));
    CHECK(!W("mmioOpenA", {gstrdup("missing"), 0, 0}));
}

// ---------------- MCI / joystick ----------------
static std::string mci(const char* s) { u32 r = W("mciSendStringA", {gstrdup(s), S + 256, 128, 0x300}); if (r) fprintf(stderr, "%s -> %u\n", s, r); CHECK(!r); return gstr(S + 256); }
static void test_mci() {
    u32 p = galloc(32);
    w32(p + 8, 516);
    CHECK(!W("mciSendCommandA", {0, 0x803, 0x3000, p}));
    u32 id = r32(p + 4);
    auto cmd = [&](u32 m, u32 fl, u32 x = 0, u32 y = 0, u32 z = 0) { w32(p, 0x300); w32(p + 4, x); w32(p + 8, y); w32(p + 12, z); return W("mciSendCommandA", {id, m, fl, p}); };
    auto st = [&](u32 item, u32 tr = 0) { CHECK(!cmd(0x814, 0x100 | (tr ? 0x10 : 0), 0, item, tr)); return r32(p + 4); };
    CHECK(st(3) == 3 && st(4) == 525 && st(6) == 2);
    CHECK(st(2, 2) == (3 << 8 | 25 << 16));  // 250 frames
    CHECK(!cmd(0x80D, 0x400, 10));
    CHECK(st(1, 3) == 2 << 8 && st(2, 3) == 3);
    msgs.clear();
    CHECK(!cmd(0x806, 0xD, 2, 3));
    ms(500); CHECK(st(4) == 526 && st(8) == 2); NEAR(level().first, 4000, 2);
    CHECK(!cmd(0x809, 0)); CHECK(st(4) == 529 && msgs.size() == 1 && msgs[0].w == 4);
    u32 at = st(2); ms(100); CHECK(st(2) == at);
    CHECK(!cmd(0x855, 0)); ms(100); CHECK(st(2) != at);
    msgs.clear();
    CHECK(!cmd(0x806, 0xD, 2, 3)); ms(1100);
    CHECK(msgs.size() == 1 && msgs[0].h == 0x300 && msgs[0].m == 0x3B9 && msgs[0].w == 1 && msgs[0].l == id);
    CHECK(st(4) == 525);
    CHECK(!cmd(0x80D, 0x400, 0));
    CHECK(st(2, 2) == 3333 && st(1, 2) == 1000);
    CHECK(!cmd(0x807, 8, 5000) && st(8) == 3);
    CHECK(!cmd(0x80B, 0x100, 0, 8) && r32(p + 4) == 1);
    CHECK(!cmd(0x80A, 0x100, S, 64) && r8(S));
    CHECK(!cmd(0x804, 0));

    CHECK(mci("open cdaudio alias cd") != "");
    mci("set cd time format tmsf");
    CHECK(mci("status cd number of tracks") == "3");
    CHECK(mci("status cd length track 3") == "00:02:00");
    CHECK(mci("status cd position track 3") == "03:00:00:00");
    CHECK(W("auxGetNumDevs") == 1 && !W("auxGetDevCapsA", {0, S, 48}) && r16(S + 40) == 1);
    CHECK(!W("auxSetVolume", {0, 0}) && !W("auxGetVolume", {0, S}) && r32(S) == 0);
    mci("play cd from 2 to 3 notify"); ms(50);
    CHECK(mci("status cd mode") == "playing" && level().first == 0);
    W("auxSetVolume", {0, 0xFFFFFFFF}); ms(5); NEAR(level().first, 4000, 2);
    mci("stop cd"); CHECK(mci("status cd mode") == "stopped");
    mci("close cd");
    CHECK(W("mciSendStringA", {gstrdup("open foo.mid"), 0, 0, 0}) != 0);
}

static void test_joy() {
    CHECK(W("joyGetNumDevs") >= 1 && W("joyGetPos", {0, S}) == 167);
    g_pad = {true, 1, -1, 5};
    CHECK(!W("joyGetDevCapsA", {0, galloc(404), 404}));
    CHECK(!W("joyGetPos", {0, S}) && r32(S) == 65535 && r32(S + 4) == 0 && r32(S + 12) == 5);
    w32(S, 52); w32(S + 4, 0xFF);
    CHECK(!W("joyGetPosEx", {0, S}) && r32(S + 8) == 65535 && r32(S + 32) == 5 && r32(S + 36) == 2);
    CHECK(W("joyGetPos", {1, S}) == 167);
}

// ---------------- real-thread mixer smoke test ----------------
static void test_threaded() {
    CHECK(host_cb);
    std::atomic<bool> run{true}; std::atomic<int> peak{0};
    std::thread th([&] { s16 b[1024]; while (run) { host_cb(b, 512); for (s16 v : b) if (v > peak) peak = v; usleep(2000); } });
    CHECK(D("DirectSoundCreate", {0, S, 0}) == 0);
    u32 ds = r32(S);
    for (int i = 0; i < 50; i++) {
        u32 b = mkbuf(ds, 0xE0, 8820, fmt(22050, 1, 16));
        u32 d = lockall(b); for (int k = 0; k < 4410; k++) w16(d + 2 * k, 5000);
        M(b, PLAY, {0, 0, 1});
        for (int k = 0; k < 5; k++) { ms(5); usleep(1000); M(b, SETFREQ, {u32(20000 + k * 1000)}); M(b, SETVOL, {u32(-k * 100)}); }
        M(b, STOP); M(b, RELEASE);
    }
    run = false; th.join();
    CHECK(peak > 0);
}

#include "test2.inc"

int main(int argc, char** argv) {
    MEM = (u8*)mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    CHECK(MEM != MAP_FAILED);
    mprotect(MEM, 0x10000, PROT_NONE);
    S = galloc(512);
    cfg.headless = argc > 1 && !strcmp(argv[1], "headless");
    init_audio();
    if (cfg.headless) {
        CHECK(!host_cb);
        test_dsound(); test_timers(); test_wave(); test_mmio(); test_mci(); test_joy();
        if (argc > 2) {  // optional GM.DLS
            FILE* f = fopen(argv[2], "rb"); CHECK(f);
            auto& d = fs["C:\\WINDOWS\\SYSTEM\\GM.DLS"];
            fseek(f, 0, SEEK_END); d.resize(ftell(f)); fseek(f, 0, SEEK_SET); CHECK(fread(d.data(), 1, d.size(), f) == d.size()); fclose(f);
        }
        test_midi(); test_mixer(); test_mcifile(); test_acm(); test_dsextra();
    } else test_threaded();
    fflush(stdout);
    _exit(0);
}

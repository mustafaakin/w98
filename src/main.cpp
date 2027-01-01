// Entry point, game table, host event pump and the scripted test/control channel.
#include "host/gstat.h"
#include "core.h"
#include "games.h"
#include "front.h"
#include "mouse.h"
#include "pack/pack.h"
#include <atomic>
#include <ctime>
#include <cmath>
#include <cctype>
#include <TargetConditionals.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <sstream>
#include <set>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <execinfo.h>

void mem_init();
void rec_init(const std::string& dir, bool deferred);  // src/rec.cpp
void rec_start(const std::string& name);
void rec_stop();
void dump_stats();
extern u64 g_frames;
extern bool g_pad_as_joystick;
bool padmap_update(const HostPad& p, bool force_keys);
void reg_override(const std::string& key, const std::string& name, const std::string& val, bool dword);

// ---------- keys ----------
struct KeyDef { int vk, dik, ch; };
static std::map<std::string, KeyDef> keytab;
static void init_keys() {
    auto row = [](const char* s, int dik) { for (; *s; s++, dik++) keytab[std::string(1, *s)] = {toupper(*s), dik, *s}; };
    row("1234567890", 2); row("qwertyuiop", 0x10); row("asdfghjkl", 0x1e); row("zxcvbnm", 0x2c);
    for (int i = 0; i < 12; i++) keytab["f" + std::to_string(i + 1)] = {0x70 + i, i < 10 ? 0x3b + i : 0x57 + i - 10, 0};
    std::pair<const char*, KeyDef> k[] = {
        {"esc", {0x1b, 1, 27}}, {"enter", {13, 0x1c, 13}}, {"space", {32, 0x39, 32}}, {"tab", {9, 0xf, 9}}, {"backspace", {8, 0xe, 8}},
        {"shift", {0x10, 0x2a, 0}}, {"ctrl", {0x11, 0x1d, 0}}, {"alt", {0x12, 0x38, 0}}, {"rshift", {0x10, 0x36, 0}}, {"rctrl", {0x11, 0x9d, 0}}, {"ralt", {0x12, 0xb8, 0}},
        {"up", {0x26, 0xc8, 0}}, {"down", {0x28, 0xd0, 0}}, {"left", {0x25, 0xcb, 0}}, {"right", {0x27, 0xcd, 0}},
        {"home", {0x24, 0xc7, 0}}, {"end", {0x23, 0xcf, 0}}, {"pgup", {0x21, 0xc9, 0}}, {"pgdn", {0x22, 0xd1, 0}},
        {"ins", {0x2d, 0xd2, 0}}, {"del", {0x2e, 0xd3, 0}}, {"[", {0xdb, 0x1a, '['}}, {"]", {0xdd, 0x1b, ']'}},
        {"-", {0xbd, 0xc, '-'}}, {"=", {0xbb, 0xd, '='}}, {",", {0xbc, 0x33, ','}}, {".", {0xbe, 0x34, '.'}}, {"/", {0xbf, 0x35, '/'}},
        {"comma", {0xbc, 0x33, ','}}, {"semicolon", {0xba, 0x27, ';'}}, {"quote", {0xde, 0x28, '\''}}, {"backslash", {0xdc, 0x2b, '\\'}},
        {"kp8", {0x68, 0x48, '8'}}, {"kp2", {0x62, 0x50, '2'}}, {"kp4", {0x64, 0x4b, '4'}}, {"kp6", {0x66, 0x4d, '6'}}, {"kp5", {0x65, 0x4c, '5'}}, {"kp0", {0x60, 0x52, '0'}},
        {"kp1", {0x61, 0x4f, '1'}}, {"kp3", {0x63, 0x51, '3'}}, {"kp7", {0x67, 0x47, '7'}}, {"kp9", {0x69, 0x49, '9'}},
        {"kpstar", {0x6a, 0x37, '*'}}, {"kpplus", {0x6b, 0x4e, '+'}}, {"kpminus", {0x6d, 0x4a, '-'}}, {"kpslash", {0x6f, 0xb5, '/'}},
    };
    for (auto& [n, d] : k) keytab[n] = d;
}
void w98_key(const std::string& n, bool down);
static bool key_blocked(int vk, bool down);
static void key(const std::string& n, bool down) {
    if (n.size() > 1 && n.find('+') != n.npos) {  // "left+c" presses several keys together
        auto ks = split_str(n, '+');
        if (!down) std::reverse(ks.begin(), ks.end());
        for (auto& k : ks) key(k, down);
        return;
    }
    auto it = keytab.find(lower(n));
    if (it == keytab.end()) { logf("unknown key %s", n.c_str()); return; }
    if (key_blocked(it->second.vk, down)) return;
    HostEvent e{HostEvent::Key}; e.vk = it->second.vk; e.dik = it->second.dik; e.ch = it->second.ch; e.down = down;
    user_event(e);
}
void w98_key(const std::string& n, bool down) { key(n, down); }
// alias=from:to,... makes a host key also press another one, e.g. for games that need a numeric keypad.
static std::map<int, KeyDef> aliases;  // by DirectInput scancode
// blockkeys=ctrl,shift+esc drops keys or combinations the game should never see.
static std::vector<std::vector<int>> blocked;
static bool key_blocked(int vk, bool down) {
    if (blocked.empty() || !down) return false;
    if (vk >= 0xa0 && vk <= 0xa5) vk = 0x10 + (vk - 0xa0) / 2;
    for (auto& b : blocked) {
        if (b.back() != vk) continue;
        bool all = true;
        for (size_t i = 0; i + 1 < b.size(); i++) all &= (g_keys[b[i]] & 0x80) != 0;
        if (all) return true;
    }
    return false;
}
static void init_aliases() {
    for (auto& p : split_str(lower(g_game.get("blockkeys")), ',')) {
        std::vector<int> b;
        for (auto& k : split_str(p, '+')) if (keytab.count(k)) b.push_back(keytab[k].vk); else { logf("bad blockkeys entry %s", p.c_str()); b.clear(); break; }
        if (!b.empty()) blocked.push_back(b);
    }
    for (auto& p : split_str(g_game.get("alias"), ',')) {
        auto f = split_str(lower(p), ':');
        if (f.size() != 2 || !keytab.count(f[0]) || !keytab.count(f[1])) { logf("bad alias %s", p.c_str()); continue; }
        aliases[keytab[f[0]].dik] = keytab[f[1]];
    }
}
extern bool g_mouse_abs_host;
void w98_host_event(const HostEvent& e) {
    if (e.type == HostEvent::Key && key_blocked(e.vk & 255, e.down)) return;
    mouse_host_event(e, g_mouse_abs_host && !e.relative);
    if (aliases.empty() || e.type != HostEvent::Key) return;
    auto it = aliases.find(e.dik);
    if (it == aliases.end()) return;
    HostEvent a = e; a.vk = it->second.vk; a.dik = it->second.dik; a.ch = 0;  // no extra character in text fields
    user_event(a);
}
extern bool g_mouse_abs_host;
static void mouse_to(float x, float y) {
    HostEvent e{HostEvent::MouseMove}; e.x = (x + .5f) / g_screen_w; e.y = (y + .5f) / g_screen_h; e.dx = x - g_mx; e.dy = y - g_my;
    if (mouse_script()) { mouse_host_event(e, true); return; }
    g_mouse_abs_host = true; user_event(e); g_mouse_abs_host = false;
}
static void touch_to(float x, float y) {  // normalized, through the cursor tracker
    HostEvent e{HostEvent::MouseMove}; e.x = x; e.y = y; e.dx = x * g_screen_w - g_mx; e.dy = y * g_screen_h - g_my;
    mouse_host_event(e, true);
}
static void mouse_btn(int b, bool down) { HostEvent e{HostEvent::MouseButton}; e.button = b; e.down = down; mouse_host_event(e, false); }

// ---------- script / control ----------
struct Cmd { u64 at; std::string s; };
static std::vector<Cmd> cmds;
static std::deque<std::string> live;
static u64 live_wait, t_start;
static int ctl = -1;
static std::string ctlbuf, shotdir;
static bool want_stats;
static double timeout_s;
static HostPad fakepad;
static u64 fps_f, fps_t, fps_i;

static void later(double ms, const std::string& s) { cmds.push_back({now_us() + (u64)(ms * 1000), s}); }
static void shot(std::string n) {
    std::vector<u32> px; int w, h;
    if (!host_capture(px, w, h)) { logf("shot %s: no frame", n.c_str()); return; }
    std::string p = n.find('/') != n.npos ? n : shotdir + "/" + n + ".png";
    save_png(p, px.data(), w, h);
    logf("shot %s %dx%d", p.c_str(), w, h);
}
// Waiting on game state keeps scripts in step on slower machines (see docs/DEV.md).
//   waitfile name [timeout] [key]     `name` starts a path component; taps `key` every 2 s meanwhile
//   waitfor [!]cond [args] [timeout=s] [soft]
//   repeat action until [!]cond [args] [every=s] [timeout=s] [soft]
extern std::set<std::string>* g_vfs_seen;
extern bool g_audio_meter;
extern double g_audio_rms;
extern int g_audio_peak;
static std::set<std::string> seen_files, logged_files;
extern std::string* g_out_tap;
static std::string out_tap; static size_t out_done;
static bool log_files, script_log;
static size_t files_n; static u64 files_t;
static double slow = 1;  // --slow F stretches waits, key holds and timeouts
static double exec(const std::string& line);

static void files_poll(u64 n) {
    if (seen_files.size() == files_n) return;
    files_n = seen_files.size(); files_t = n;
    if (log_files) for (auto& f : seen_files) if (logged_files.insert(f).second) logf("file %s", f.c_str());
}
static std::string fpath(std::string s) { s = lower(s); std::replace(s.begin(), s.end(), '/', '\\'); return s; }
static bool file_seen(const std::string& pat, bool anchored) {
    for (auto& f : seen_files)
        for (size_t i = f.find(pat); i != f.npos; i = f.find(pat, i + 1))
            if (!anchored || i == 0 || f[i - 1] == '\\' || pat[0] == '\\') return true;
    return false;
}

// Average colour of a rectangle of the captured frame.
static void sample(const std::vector<u32>& px, int W, int H, double x0, double y0, double x1, double y1, float* o, int k) {
    double r = 0, g = 0, b = 0;
    for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) {
        int x = std::clamp(int(x0 + (x1 - x0) * (i + .5) / k), 0, W - 1), y = std::clamp(int(y0 + (y1 - y0) * (j + .5) / k), 0, H - 1);
        u32 p = px[size_t(y) * W + x]; r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255;
    }
    o[0] = r / (k * k); o[1] = g / (k * k); o[2] = b / (k * k);
}
static std::vector<float> grid(const std::vector<u32>& px, int W, int H) {
    std::vector<float> g(16 * 12 * 3);
    for (int y = 0; y < 12; y++) for (int x = 0; x < 16; x++)
        sample(px, W, H, x * W / 16., y * H / 12., (x + 1) * W / 16., (y + 1) * H / 12., &g[(y * 16 + x) * 3], 4);
    return g;
}
static double gdiff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size() || a.empty()) return 255;
    double s = 0; for (size_t i = 0; i < a.size(); i++) s += fabs(a[i] - b[i]);
    return s / a.size();
}
static bool visible(const std::vector<u32>& px) {
    size_t step = std::max<size_t>(1, px.size() / 4099), lit = 0, all = 0;
    for (size_t i = 0; i < px.size(); i += step, all++) { u32 p = px[i]; if (std::max({p >> 16 & 255, p >> 8 & 255, p & 255}) > 40) lit++; }
    return lit * 100 > all;
}

static struct Wait {
    bool on = false, neg = false, soft = false, anchored = false, pixels = false;
    std::string text, cond, arg, act, bytes;
    double v[5] = {}; u32 rgb = 0;
    u64 t0 = 0, end = 0, poll = 0, next = 0, every = 2000000, f0 = 0, since = 0, rel = 0;
    std::vector<float> base;
} wt;

static bool wait_test(u64 n) {
    const std::string& c = wt.cond;
    if (c == "file") return file_seen(wt.arg, wt.anchored);
    if (c == "output") {
        if (out_tap.size() > (4 << 20)) { out_tap.erase(0, 2 << 20); out_done = 0; }
        size_t from = out_done > wt.arg.size() ? out_done - wt.arg.size() : 0;
        for (size_t i = out_done; i < out_tap.size(); i++) { char ch = out_tap[i]; out_tap[i] = ch == '_' ? ' ' : ch ? tolower((u8)ch) : ' '; }
        out_done = out_tap.size();
        return out_tap.find(wt.arg, from) != out_tap.npos;
    }
    if (c == "frames") return g_frames - wt.f0 >= u64(wt.v[0]);
    if (c == "idle") return n - std::max(wt.t0, files_t) >= u64(wt.v[0] * 1e6);
    if (c == "mode") return g_screen_w == int(wt.v[0]) && g_screen_h == int(wt.v[1]);
    if (c == "mouse") return !mouse_busy();
    if (c == "mem") {
        u32 p = strtoul(wt.arg.c_str(), nullptr, 16), b, s;
        return vm_query(p, b, s) && p + wt.bytes.size() <= b + s && !memcmp(gptr(p), wt.bytes.data(), wt.bytes.size());
    }
    std::vector<u32> px; int W, H;
    if (!host_capture(px, W, H) || px.empty()) return c == "black";
    if (c == "visible") return visible(px);
    if (c == "black") return !visible(px);
    if (c == "color") {
        double sx = double(W) / std::max(g_screen_w, 1), sy = double(H) / std::max(g_screen_h, 1);
        float o[3]; sample(px, W, H, wt.v[0] * sx, wt.v[1] * sy, (wt.v[0] + wt.v[2]) * sx, (wt.v[1] + wt.v[3]) * sy, o, 8);
        for (int i = 0; i < 3; i++) if (fabs(o[i] - float(wt.rgb >> (16 - 8 * i) & 255)) > wt.v[4]) return false;
        return true;
    }
    auto g = grid(px, W, H);
    if (wt.base.empty()) { wt.base = g; wt.since = n; return false; }
    double d = gdiff(wt.base, g);
    if (c == "change") return d > wt.v[0];
    if (d > 2) { wt.base = g; wt.since = n; return false; }  // still
    return n - wt.since >= u64(wt.v[0] * 1e6);
}

static bool wait_busy(u64 n) {
    if (!wt.on) return false;
    n = std::max(n, wt.t0);
    if (n < wt.poll) return true;
    wt.poll = n + (wt.pixels ? 150000 : 20000);
    if (wait_test(n) != wt.neg) {
        logf("%s: reached after %.1fs", wt.text.c_str(), (n - wt.t0) / 1e6);
        wt.on = false;
        if (wt.anchored) { live_wait = n + 300000; return true; }
        if (n < wt.rel) { live_wait = wt.rel; return true; }  // let the last tap finish
        return false;
    }
    if (n >= wt.end) { logf("%s: %s", wt.text.c_str(), wt.soft ? "gave up" : "timed out"); wt.on = false; return false; }
    if (!wt.act.empty() && n >= wt.next) { auto acts = split_str(wt.act, ','); double ms = exec(acts[0]);
        wt.rel = n + u64(ms * 1000);
        for (size_t i = 1; i < acts.size(); i++) { ms += 1000 * slow; later(ms, "_then " + acts[i]); ms += 400 * slow; } wt.next = n + std::max<u64>(wt.every, u64(ms * 1000)); }
    return true;
}

static void wait_start(const std::string& line) {
    std::istringstream in(line); std::vector<std::string> t; std::string s;
    while (in >> s) t.push_back(s);
    wt = Wait{};
    wt.text = line.substr(line.find_first_not_of(" \t"));
    while (!wt.text.empty() && isspace((u8)wt.text.back())) wt.text.pop_back();
    g_vfs_seen = &seen_files;
    u64 n = now_us(); double timeout = 60;
    std::vector<std::string> a;
    auto bad = [&] { logf("%s: bad command", wt.text.c_str()); };
    if (t[0] == "waitfile") {
        if (t.size() < 2) return bad();
        a = {"file", t[1]}; wt.anchored = true;
        if (t.size() > 2) timeout = atof(t[2].c_str());
        if (t.size() > 3) wt.act = "key " + t[3] + " 150";
    } else {
        size_t i = 1;
        if (t[0] == "repeat") {
            for (; i < t.size() && t[i] != "until"; i++) wt.act += (wt.act.empty() ? "" : " ") + t[i];
            if (i == t.size() || wt.act.empty()) return bad();
            i++;
            // `g,q` or `key g,key q` runs several actions 1 s apart.
            std::string all;
            for (auto& x : split_str(wt.act, ',')) all += (all.empty() ? "" : ",") + (keytab.count(lower(x.substr(0, x.find(' ')))) ? "key " + x : x);
            wt.act = all;
        }
        for (; i < t.size(); i++) {
            if (t[i].starts_with("timeout=")) timeout = atof(t[i].c_str() + 8);
            else if (t[i].starts_with("every=")) wt.every = u64(atof(t[i].c_str() + 6) * slow * 1e6);
            else if (t[i] == "soft") wt.soft = true;
            else a.push_back(t[i]);
        }
    }
    if (a.empty()) return bad();
    wt.cond = a[0];
    if (wt.cond[0] == '!') { wt.neg = true; wt.cond.erase(0, 1); }
    auto num = [&](size_t i, double d) { return i < a.size() ? atof(a[i].c_str()) : d; };
    const std::string& c = wt.cond;
    if (c == "file" && a.size() > 1) wt.arg = fpath(a[1]);
    else if (c == "output" && a.size() > 1) { g_out_tap = &out_tap; wt.arg = lower(a[1]); std::replace(wt.arg.begin(), wt.arg.end(), '_', ' '); out_done = 0; }
    else if (c == "frames") wt.v[0] = num(1, 10);
    else if (c == "idle") wt.v[0] = num(1, 2);
    else if (c == "mode" && a.size() > 1) { int w = 0, h = 0; sscanf(a[1].c_str(), "%dx%d", &w, &h); wt.v[0] = w; wt.v[1] = h; }
    else if (c == "mem" && a.size() > 2) {
        wt.arg = a[1];
        for (size_t i = 0; i + 1 < a[2].size(); i += 2) wt.bytes += char(strtoul(a[2].substr(i, 2).c_str(), nullptr, 16));
    }
    else if (c == "mouse") {}
    else if (c == "visible" || c == "black") wt.pixels = true;
    else if (c == "still") { wt.pixels = true; wt.v[0] = num(1, 1); }
    else if (c == "change") { wt.pixels = true; wt.v[0] = num(1, 10); }
    else if (c == "color" && a.size() > 5) {
        wt.pixels = true;
        for (int i = 0; i < 4; i++) wt.v[i] = num(i + 1, 0);
        wt.rgb = strtoul(a[5].c_str() + (a[5][0] == '#'), nullptr, 16); wt.v[4] = num(6, 32);
    }
    else return bad();
    wt.on = true; wt.t0 = wt.next = n; wt.f0 = g_frames;
    wt.end = n + u64(timeout * slow * 1e6);
    if (c == "change" || c == "still") wait_test(n);  // take the baseline before the first action
}
// returns how long the live queue should pause, in ms
static double exec(const std::string& line) {
    std::istringstream in(line); std::string c, a, b, d; in >> c >> a >> b >> d;
    double hold = (b.empty() ? 120 : atof(b.c_str())) * slow;
    if (c == "_then") { if (wt.on) exec(line.substr(6)); return 0; }
    if (script_log && !c.empty() && c != "up" && c != "mdown" && c != "mup") logf("script %s", line.c_str());
    if (c == "key") { key(a, true); later(hold, "up " + a); return hold + 80; }
    if (c == "down") key(a, true);
    else if (c == "up") key(a, false);
    else if (c == "move") mouse_to(atof(a.c_str()), atof(b.c_str()));
    else if (c == "rmove") {  // relative motion, unaffected by games that recenter the cursor
        HostEvent e{HostEvent::MouseMove}; e.dx = atof(a.c_str()); e.dy = atof(b.c_str());
        e.x = (std::clamp(g_mx + e.dx, 0.f, g_screen_w - 1.f) + .5f) / g_screen_w; e.y = (std::clamp(g_my + e.dy, 0.f, g_screen_h - 1.f) + .5f) / g_screen_h;
        user_event(e);
    }
    else if (c == "click" || c == "rclick") {
        mouse_to(atof(a.c_str()), atof(b.c_str()));
        std::string bt = c == "click" ? " 0" : " 1";
        double h = (d.empty() ? 120 : atof(d.c_str())) * slow;
        later(100 * slow, "mdown" + bt); later(100 * slow + h, "mup" + bt); return 180 * slow + h;
    }
    else if (c == "touch") touch_to(atof(a.c_str()), atof(b.c_str()));
    else if (c == "tap") {  // tap x y [ms] in guest pixels, as a touchscreen would
        touch_to((atof(a.c_str()) + .5) / g_screen_w, (atof(b.c_str()) + .5) / g_screen_h);
        double h = (d.empty() ? 120 : atof(d.c_str())) * slow;
        later(60, "mdown 0"); later(60 + h, "mup 0"); return 140 + h;
    }
    else if (c == "mouse") mouse_command(a);
    else if (c == "mdown") mouse_btn(atoi(a.c_str()), true);
    else if (c == "mup") mouse_btn(atoi(a.c_str()), false);
    else if (c == "type") { double t = 0; for (char ch : a) { std::string k(1, ch); later(t, "down " + k); later(t + 60 * slow, "up " + k); t += 140 * slow; } return t; }
    else if (c == "wait") return atof(a.c_str()) * slow * 1000;
    else if (c == "waitfile" || c == "waitfor" || c == "repeat") wait_start(line);
    else if (c == "forget") { seen_files.clear(); files_n = 0; out_tap.clear(); out_done = 0; }
    else if (c == "shot") shot(a);
    else if (c == "rec") { if (a == "start") rec_start(b); else if (a == "stop") rec_stop(); else logf("rec start [FILE] | rec stop"); }
    else if (c == "dump") dump_state();
    else if (c == "stats") dump_stats();
    else if (c == "trace") cfg.trace = a != "0";
    else if (c == "verbose") g_verbose = a != "0";
    else if (c == "peek") {
        u32 p = strtoul(a.c_str(), nullptr, 16); int n = b.empty() ? 16 : atoi(b.c_str());
        std::string o; char t[4]; for (int i = 0; i < n; i++) { snprintf(t, 4, "%02x", r8(p + i)); o += t; }
        logf("peek %08x: %s", p, o.c_str());
    }
    else if (c == "poke") { u32 p = strtoul(a.c_str(), nullptr, 16); for (size_t i = 0; i + 1 < b.size(); i += 2) w8(p++, strtoul(b.substr(i, 2).c_str(), nullptr, 16)); cpu_invalidate(p - b.size() / 2, b.size() / 2); }
    else if (c == "pad") { fakepad.on = true; fakepad.x = atof(a.c_str()); fakepad.y = atof(b.c_str()); fakepad.buttons = strtoul(d.c_str(), nullptr, 0); }
    else if (c == "fps") { u64 n = now_us(); logf("fps %.1f, %.0f MIPS", (g_frames - fps_f) * 1e6 / (n - fps_t), (cpu_icount() - fps_i) / (double)(n - fps_t)); fps_f = g_frames; fps_t = n; fps_i = cpu_icount(); }
    else if (c == "quit") quit(0);
    else if (!c.empty()) logf("unknown command %s", c.c_str());
    return 0;
}
static std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> v; std::string cur_;
    for (char ch : s) { if (ch == ';' || ch == '\n') { v.push_back(cur_); cur_.clear(); } else cur_ += ch; }
    v.push_back(cur_); return v;
}

// Breakpoints: patch a jmp to a trap over a function entry, log, then stop.
static std::vector<u32> bps;
static void set_bps() {
    for (u32 b : bps) {
        char n[32]; snprintf(n, sizeof n, "bp_%08x", b);
        u32 t = api_thunk(n, 0, [](const Args& a) -> u32 {
            u32 sp = a.sp - 4;
            fprintf(stderr, "BREAK %s ret=%08x args:", cur->in_api, r32(sp));
            for (int i = 0; i < 6; i++) {
                u32 v = a[i], bb, ss; fprintf(stderr, " %x", v);
                if (v > 0x10000 && vm_query(v, bb, ss) && isprint(r8(v)) && isprint(r8(v + 1)) && isprint(r8(v + 2))) fprintf(stderr, "(\"%.80s\")", gstr(v));
            }
            fprintf(stderr, "\n"); dump_state(); _exit(4);
        });
        w8(b, 0xe9); w32(b + 1, t - (b + 5)); cpu_invalidate(b, 5);
    }
}

// Small in-memory fixups for known executables; each checks the original bytes first.
static void patch(u32 at, std::initializer_list<u8> from, std::initializer_list<u8> to) {
    if (memcmp(gptr(at), from.begin(), from.size())) { logf("fixup at %08x skipped", at); return; }
    memcpy(gptr(at), to.begin(), to.size());
}
static void game_fixups() {
    // EA's stream reader tests a shared pointer and then loads it again; load it once.
    static const u8 race[] = {0x83, 0x78, 0x78, 0x00, 0x74, 0x13, 0x8b, 0x40, 0x78};
    static const u8 safe[] = {0x8b, 0x40, 0x78, 0x85, 0xc0, 0x74, 0x12, 0x90, 0x90};
    for (u8 *b = MEM + g_exe->base, *e = b + g_exe->size; (b = (u8*)memmem(b, e - b, race, 9)); b += 9) memcpy(b, safe, 9);
    for (auto& pt : g_game.patch) {
        auto f = split_str(pt, ':'); if (f.size() != 3) continue;
        auto hex = [](const std::string& h) { std::string o; for (size_t i = 0; i + 1 < h.size(); i += 2) o += char(strtoul(h.substr(i, 2).c_str(), nullptr, 16)); return o; };
        u32 at = strtoul(f[0].c_str(), nullptr, 16); std::string a = hex(f[1]), b = hex(f[2]);
        if (memcmp(gptr(at), a.data(), a.size())) logf("fixup at %08x skipped", at); else memcpy(gptr(at), b.data(), b.size());
    }
    if (cfg.id == "tarzan") {
        patch(0x489ab1, {0x74, 0x1a}, {0xeb, 0x1a});  // no "recovery mode" prompt after an unclean exit
        patch(0x48ff4f, {0x8b, 0x0d, 0x78, 0xa0, 0x52, 0x00}, {0xb9, u8(cfg.glide ? 1 : 5), 0, 0, 0, 0x90});  // start in Glide, or the software window
    }
}

void quit(int code) {
    rec_stop();
    double t = (now_us() - t_start) / 1e6;
    logf("exit %d after %.1fs, %.0f M guest instructions (%.0f MIPS avg)", code, t, cpu_icount() / 1e6, cpu_icount() / 1e6 / std::max(t, 0.001));
    if (g_audio_meter) {
        auto db = [](double v) { return v > 0 ? 20 * log10(v / 32768) : -99.; };
        logf("audio rms %.1f dB peak %.1f dB", db(g_audio_rms), db(g_audio_peak));
    }
    if (want_stats) { dump_state(); dump_stats(); }
    fflush(nullptr);
    if (g_exit_hook) g_exit_hook(code);
    _exit(code);
}

// "<seconds> <command>" runs at that time; a bare command runs in sequence with the others.
static void w98_script(const std::string& sc) {
    log_files = getenv("W98_FILES") != nullptr; script_log = log_files;
    if (sc.find("output ") != sc.npos) g_out_tap = &out_tap;
    if (log_files || sc.find("waitf") != sc.npos || sc.find("repeat") != sc.npos) g_vfs_seen = &seen_files;
    for (auto& s : split(sc)) {
        if (s.find_first_not_of(" \t\r") == s.npos || s[s.find_first_not_of(" \t")] == '#') continue;
        char* e; double t = strtod(s.c_str(), &e);
        if (e != s.c_str()) later(t * 1000, e); else live.push_back(s);
    }
}
void w98_command(const std::string& c) { for (auto& s : split(c)) live.push_back(s); }

void script_tick() {
    u64 n = now_us();
    if (timeout_s && (n - t_start) / 1e6 > timeout_s) { logf("timeout after %.0fs", timeout_s); quit(0); }
    for (size_t i = 0; i < cmds.size();) {
        if (cmds[i].at <= n) { std::string s = cmds[i].s; cmds.erase(cmds.begin() + i); exec(s); i = 0; } else i++;
    }
    if (ctl >= 0) {
        char b[1024]; ssize_t r;
        while ((r = read(ctl, b, sizeof b)) > 0) ctlbuf.append(b, r);
        size_t e;
        while ((e = ctlbuf.find('\n')) != ctlbuf.npos) { for (auto& s : split(ctlbuf.substr(0, e))) live.push_back(s); ctlbuf.erase(0, e + 1); }
    }
    if (g_vfs_seen) files_poll(n);
    while (n >= live_wait && !wait_busy(n) && !live.empty()) {
        std::string s = live.front(); live.pop_front();
        live_wait = n + (u64)(exec(s) * 1000);
    }
    static u64 last, li, lf;
    if (!cfg.headless && n - last > 1000000) {
        u64 ic = cpu_icount(); char b[128];
        snprintf(b, sizeof b, "%.0f fps · %s · %.0f MIPS", (g_frames - lf) * 1e6 / (n - last), cpu_backend(), (ic - li) / (double)(n - last));
        host_set_status(b); last = n; li = ic; lf = g_frames;
    }
}

// ---------- host pump ----------
static u32 pad_held;
static bool force_keys;
static void pad_keys(const HostPad& p) {
    if (g_game.pad.size() < 8) return;
    auto& m = g_game.pad;
    u32 s = p.buttons & 0x3fff;
    if (p.y < -0.5f) s |= 1 << 8; if (p.y > 0.5f) s |= 1 << 9;
    if (p.x < -0.5f) s |= 1 << 10; if (p.x > 0.5f) s |= 1 << 11;
    std::string map[14] = {m[0], m[1], m[2], m[3], m[4], m[5], "esc", "enter", "up", "down", "left", "right", m[6], m[7]};
    for (int i = 0; i < 14; i++) if (((s ^ pad_held) >> i & 1) && !map[i].empty()) key(map[i], s >> i & 1);
    pad_held = s;
}
static std::atomic<bool> g_paused, g_want_shot;
void w98_set_paused(bool p) { g_paused = p; }
void w98_screenshot() { g_want_shot = true; }
void pump_host() {
    if (g_paused) {
        clock_pause(true);
        while (g_paused) {
            std::vector<HostEvent> ev; host_poll(ev); for (auto& e : ev) if (e.type == HostEvent::Quit) quit(0);
            if (g_want_shot.exchange(false)) {  // screenshots from a pause menu
                char b[64]; time_t t = time(nullptr); strftime(b, sizeof b, "-%Y%m%d-%H%M%S", localtime(&t));
                shot(cfg.id + b);
            }
            usleep(20000);
        }
        clock_pause(false);
    }
    if (g_want_shot.exchange(false)) {
        if (cfg.headless) mkdir(shotdir.c_str(), 0755);
        char b[64]; time_t t = time(nullptr); strftime(b, sizeof b, "-%Y%m%d-%H%M%S", localtime(&t));
        shot(cfg.id + b);
    }
    static u64 last; u64 n = now_us();
    if (n - last < 4000) return;
    last = n;
    std::vector<HostEvent> ev; host_poll(ev);
    g_mouse_abs_host = true;
    for (auto& e : ev) w98_host_event(e);
    g_mouse_abs_host = false;
    mouse_tick();
    HostPad p = fakepad.on ? fakepad : host_pad();
    if (padmap_update(p, force_keys)) return;
    if (g_pad_as_joystick || (g_game.joystick && !force_keys)) {
        g_pad = {p.on, p.x, p.y, p.buttons};
        // Start doubles as Escape so menus can be opened from the pad.
        static bool esc; bool e = p.buttons & 0x80;
        if (e != esc) { esc = e; key("esc", e); }
    } else pad_keys(p);
}

static void on_crash(int sig, siginfo_t* si, void*) {
    signal(sig, SIG_DFL);
    u8* a = (u8*)si->si_addr;
    if (a >= MEM && a < MEM + (1ull << 32)) fprintf(stderr, "FATAL: guest fault at %08x\n", (u32)(a - MEM));
    else fprintf(stderr, "FATAL: host signal %d at %p\n", sig, a);
    void* bt[24]; int n = backtrace(bt, 24); backtrace_symbols_fd(bt, n, 2);
    dump_state();
    if (g_exit_hook) { g_fatal_msg = "The game crashed."; g_exit_hook(3); }
    _exit(3);
}
static void on_int(int) { dump_state(); _exit(130); }

static std::string find_root() {
    char b[4096], r[4096]; u32 n = sizeof b;
    if (const char* e = getenv("W98_ROOT"); e && *e) return e;
    _NSGetExecutablePath(b, &n); realpath(b, r);
    std::string p = r;
    for (int i = 0; i < 6; i++) {
        p = p.substr(0, p.rfind('/'));
        if (w98_is_root(p)) return p;
    }
    // An app bundle moved out of the tree remembers where it was built (tools/bundle.sh).
    std::ifstream f(std::string(r).substr(0, std::string(r).rfind('/')) + "/../Resources/root");
    if (std::getline(f, p) && !p.empty()) return p;
    return ".";
}
std::string w98_root() { return find_root(); }

int w98_main(int argc, char** argv) {
    std::string root = find_root(), script, ctlpath, id, gdir = root + "/games";
    bool list = false;
    std::string isodir = w98_discs(root);
    cfg.root = root + "/data"; shotdir = root + "/shots";
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto nx = [&]() -> std::string { if (i + 1 >= argc) { fprintf(stderr, "%s needs a value\n", a.c_str()); exit(1); } return argv[++i]; };
        if (a == "--headless") cfg.headless = true;
        else if (a == "--trace") cfg.trace = true;
        else if (a == "-v") g_verbose = true;
        else if (a == "--stats") want_stats = true;
        else if (a == "--nojit") cfg.jit = false;
        else if (a == "--soft") cfg.glide = false;
        else if (a == "--fullscreen") cfg.fullscreen = true;
        else if (a == "--joystick") g_pad_as_joystick = true;
        else if (a == "--padkeys") force_keys = true;
        else if (a == "--nonap") g_idle_nap = false;
        else if (a == "--fakepad") fakepad.on = true;
        else if (a == "--scale") cfg.scale = atoi(nx().c_str());
        else if (a == "--msaa") cfg.msaa = atoi(nx().c_str());
        else if (a == "--upscale") cfg.upscale = nx();
        else if (a == "--script") script = nx();
        else if (a == "--ctl") ctlpath = nx();
        else if (a == "--gstat") gstat::g.on = true;
        else if (a == "--meter") g_audio_meter = true;
        else if (a == "--slow") slow = std::clamp(atof(nx().c_str()), 0.1, 10.0);
        else if (a == "--timeout") timeout_s = atof(nx().c_str());
        else if (a == "--shots") shotdir = nx();
        else if (a == "--saves") cfg.savedir = nx();
        else if (a == "--data") cfg.root = nx();
        else if (a == "--discs") isodir = nx();
        else if (a == "--games") gdir = nx();
        else if (a == "--list") list = true;
        else if (a == "--lenient") cfg.lenient = true;
        else if (a == "--exe") cfg.exe = nx();
        else if (a == "--iso") cfg.iso = nx();
        else if (a == "--break") bps.push_back(strtoul(nx().c_str(), nullptr, 16));
        else if (a == "--args") cfg.args = nx();
        else if (a[0] != '-') id = a;
        else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (pack_is(id)) { pack_mount(id, root, shotdir); id = g_game.id; gdir.clear(); }
    auto all = games_load(gdir);
    for (auto& g : all) if (id == g.id) g_game = g;
    if (list || (g_game.id.empty() && cfg.exe.empty())) {
        if (!list) fprintf(stderr, "usage: w98 <game|file.w98> [--fullscreen] [--upscale off|sharp|auto|ai] [--scale N] [--msaa N] [--soft] [--nojit]\n\n");
        for (auto& g : all) fprintf(list ? stdout : stderr, "  %-12s %-34s %d  %-7s %s\n", g.id.c_str(), g.title.c_str(), g.year, g.gfx.c_str(), g.status.c_str());
        return list ? 0 : 1;
    }
    if (!g_game.id.empty()) {
        cfg.id = g_game.id; cfg.title = g_game.title;
        if (cfg.exe.empty()) cfg.exe = !cfg.glide && !g_game.alt.empty() ? g_game.alt : g_game.exe;
        if (cfg.iso.empty() && !g_game.disc.empty()) cfg.iso = w98_disc(isodir, g_game.disc);
        if (cfg.args.empty()) cfg.args = g_game.args;
        if (g_game.status != "playable") cfg.lenient = true;
    } else { cfg.id = "custom"; cfg.title = cfg.exe; }
    if (cfg.savedir.empty()) cfg.savedir = root + "/saves/" + cfg.id;
    mkdir(shotdir.c_str(), 0755);

    init_keys();
    init_aliases();
    mem_init();
    cpu_global_init(cfg.jit);
    struct sigaction sa{}; sa.sa_sigaction = on_crash; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    static char altstack[65536]; stack_t ss{}; ss.ss_sp = altstack; ss.ss_size = sizeof altstack; sigaltstack(&ss, nullptr);
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
    signal(SIGINT, on_int); signal(SIGTERM, on_int);
    g_ret_thunk = api_thunk("<return>", 0, [](const Args&) -> u32 { return 0; });

    if (cfg.glide) for (auto& r : g_game.reg) {
        auto f = split_str(r, '|'); if (f.size() != 3) continue;
        bool dw = f[2].starts_with("dword:");
        reg_override(f[0], f[1], dw ? f[2].substr(6) : f[2], dw);
    }

    host_init(cfg.title, cfg.headless);
    vfs_init();
    t_start = fps_t = now_us();
    if (!script.empty() && script[0] == '@') {
        std::ifstream f(script.substr(1)); std::stringstream ss; ss << f.rdbuf(); script = ss.str();
    }
    w98_script(script);
    rec_init(shotdir, script.find("rec start") != script.npos);
    if (!ctlpath.empty()) { mkfifo(ctlpath.c_str(), 0600); ctl = open(ctlpath.c_str(), O_RDWR | O_NONBLOCK); }
    logf("%s on %s", cfg.title.c_str(), cpu_backend());

    thread_new([] {
        vfs_chdir(cfg.exe.substr(0, cfg.exe.rfind('\\')));
        init_user(); init_ddraw(); init_dinput(); init_audio(); init_glide();
        init_kernel();
        bool dos_main(); dos_main();  // src/dos
        bool w16_main(); w16_main();  // src/win16: runs NE executables
        Module* m = mod_load(cfg.exe, true);
        if (!m) fatal("cannot load %s", cfg.exe.c_str());
        game_fixups();
        set_bps();
        Cpu* c = &cur->cpu;
        c->r[ESP] -= 4; w32(c->r[ESP], g_ret_thunk);
        c->eip = m->entry;
        run_guest(g_ret_thunk);
        quit(c->r[EAX]);
    }, 4 << 20);
    sched_loop();
    return 0;
}
#if !TARGET_OS_IPHONE
void mac_run_game(const std::vector<std::string>& argv);  // src/mac/launcher.mm
int main(int argc, char** argv) {
    g_ask_hook = [](const std::string& t, const std::string& m, u32 ty) { return host_ask(t, m, ty); };
    bool lib = argc > 1 && !strcmp(argv[1], "--library");
    if (argc == 1 || lib || (argc == 2 && !strncmp(argv[1], "-psn", 4))) {
        // Each game runs in a child process; the library comes back when it exits.
        for (std::vector<std::string> a; mac_launcher(find_root(), a); a.clear()) mac_run_game(a);
        return 0;
    }
    return w98_main(argc, argv);
}
#endif

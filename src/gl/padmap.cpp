// Context-aware gamepad mapping, selected per game with padmode= in games/<id>.ini.
//   padmode=hybrid  The pad is a DirectInput joystick. While the game polls it, the stick and triggers
//                   drive its axes and the buttons send the pad= keys. Otherwise the pad sends menu keys.
//   padmode=mouse   Like plain key mapping, but the d-pad moves the mouse pointer.
// padmenu=a,b,x,y,lb,rb,lt,rt overrides the menu keys of hybrid mode.
// padscene.N=file1|file2;a,b,x,y,lb,rb,lt,rt[;up,down,left,right] (padmode=mouse) switches mappings when the
// game opens a matching file. With directions given, the d-pad sends them; without, the stick moves the pointer too.
// Any mapping may use @click or @mouse2 for mouse buttons.
#include "core.h"
#include "games.h"
#include <algorithm>
#include <cmath>
#include <set>

extern bool g_pad_as_joystick;
extern void (*g_vfs_watch)(const std::string& path);
static u64 polled, since;
static int polls;
// Called by dinput.cpp whenever the guest reads the joystick.
void padmap_joy_polled() {
    u64 n = now_us();
    if (n - polled > 1500000) { since = n; polls = 0; }
    polled = n; polls++;
}

namespace {
enum Mode { OFF, HYBRID, MOUSE };
Mode mode;
std::vector<std::string> menu;
std::set<std::string> held;
u32 latched;       // buttons held across a mode switch, ignored until released
bool in_game;
u64 last;
float fx, fy;

const char* dirs[4] = {"up", "down", "left", "right"};
struct Scene { std::vector<std::string> files, map, dirs; };
std::vector<Scene> scenes;
int scene = -1, shown = -1;
void watch(const std::string& path) {
    std::string f = lower(path);
    for (size_t i = 0; i < scenes.size(); i++) for (auto& t : scenes[i].files) if (f.find(t) != f.npos) { scene = i; return; }
}

void send(const std::string& k, bool down) {
    if (k == "@click" || k == "@mouse2") {
        HostEvent e{HostEvent::MouseButton}; e.button = k == "@click" ? 0 : 1; e.down = down; user_event(e);
    } else w98_key(k, down);
}
void apply(const std::set<std::string>& want) {
    for (auto& k : held) if (!want.count(k)) send(k, false);
    for (auto& k : want) if (!held.count(k)) send(k, true);
    held = want;
}
u32 stick_dirs(const HostPad& p) {
    u32 s = 0;
    if (p.y < -0.5f) s |= 1 << 8; if (p.y > 0.5f) s |= 1 << 9;
    if (p.x < -0.5f) s |= 1 << 10; if (p.x > 0.5f) s |= 1 << 11;
    return s;
}
void buttons(const std::vector<std::string>& m, u32 s, std::set<std::string>& out, bool triggers = true) {
    static const int bit[8] = {0, 1, 2, 3, 4, 5, 12, 13};
    for (int i = 0; i < (triggers ? 8 : 6) && i < int(m.size()); i++) if ((s >> bit[i] & 1) && !m[i].empty()) out.insert(m[i]);
}
}  // namespace

void padmap_init() {
    std::string m = g_game.get("padmode");
    mode = m == "hybrid" ? HYBRID : m == "mouse" ? MOUSE : OFF;
    menu = split_str(g_game.get("padmenu", "enter,esc"), ',');
    if (mode == HYBRID) g_pad_as_joystick = true;
    if (mode == MOUSE) for (auto& [k, v] : g_game.opt) if (k.starts_with("padscene.")) {
        auto f = split_str(lower(v), ';');
        if (f.size() < 2) { logf("bad %s", k.c_str()); continue; }
        Scene s{split_str(f[0], '|'), split_str(f[1], ','), f.size() > 2 ? split_str(f[2], ',') : std::vector<std::string>()};
        for (auto& t : s.files) std::replace(t.begin(), t.end(), '/', '\\');
        scenes.push_back(s);
    }
    if (!scenes.empty()) g_vfs_watch = watch;
}

// Returns false when the default mapping in main.cpp should handle the pad.
bool padmap_update(const HostPad& p, bool force_keys) {
    if (mode == OFF) return false;
    if (force_keys) { if (mode == HYBRID) g_pad_as_joystick = false; mode = OFF; return false; }
    u64 now = now_us();
    float dt = std::min(0.05f, (now - last) / 1e6f); last = now;
    u32 b = p.buttons & 0x3fff;
    std::set<std::string> want;
    if (mode == HYBRID) {
        // A few reads at startup don't count; sustained polling does.
        bool g = polled && now - polled < 1500000 && polls > 10 && polled - since > 300000;
        if (g != in_game) { in_game = g; latched = b | stick_dirs(p); logf("padmap: %s", g ? "game" : "menu"); }
        latched &= b | stick_dirs(p);
        u32 s = b & ~latched, d = (b | stick_dirs(p)) & ~latched;
        g_pad = {p.on, 0, 0, 0};
        if (g) {
            g_pad.x = p.x; g_pad.y = p.y;
            g_pad.buttons = s & 0x3000;  // triggers act as pedals
            buttons(g_game.pad, s, want, false);
        } else buttons(menu, s, want);
        for (int i = 0; i < 4; i++) if ((g ? s : d) >> (8 + i) & 1) want.insert(dirs[i]);
        if (s & 0x80) want.insert("esc");
        if (s & 0x40) want.insert("enter");
    } else {
        if (scene != shown) { shown = scene; latched = b | stick_dirs(p); logf("padmap: scene %s", scenes[scene].files[0].c_str()); }
        latched &= b | stick_dirs(p); b &= ~latched;
        const Scene* sc = shown >= 0 ? &scenes[shown] : nullptr;
        buttons(sc ? sc->map : g_game.pad, b, want);
        u32 d = stick_dirs(p) & ~latched;
        bool keys = sc && sc->dirs.size() == 4;
        u32 mv = b | (sc && !keys ? d : 0);  // in a pointer scene the stick moves the pointer too
        if (!sc || keys) for (int i = 0; i < 4; i++) if (d >> (8 + i) & 1) { std::string k = keys ? sc->dirs[i] : dirs[i]; if (!k.empty()) want.insert(k); }
        if (keys) for (int i = 0; i < 4; i++) if ((b >> (8 + i) & 1) && !sc->dirs[i].empty()) want.insert(sc->dirs[i]);
        if (b & 0x40) want.insert("esc");
        if (b & 0x80) want.insert("enter");
        int mx = keys ? 0 : !!(mv & 0x800) - !!(mv & 0x400), my = keys ? 0 : !!(mv & 0x200) - !!(mv & 0x100);
        float sp = 0.5f * std::max(g_screen_w, 320) * dt;
        fx += mx * sp; fy += my * sp;
        int ix = int(fx), iy = int(fy);
        if (ix || iy) {
            fx -= ix; fy -= iy;
            HostEvent e{HostEvent::MouseMove};
            int x = std::clamp(g_mx + ix, 0, g_screen_w - 1), y = std::clamp(g_my + iy, 0, g_screen_h - 1);
            e.x = (x + .5f) / g_screen_w; e.y = (y + .5f) / g_screen_h; e.dx = ix; e.dy = iy;
            user_event(e);
        }
    }
    apply(want);
    return true;
}

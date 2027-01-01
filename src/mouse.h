// Absolute pointing for games that read relative mouse motion (src/mouse.cpp).
#pragma once
#include "host.h"

// What the frontend should offer.
enum MouseMode {
    MOUSE_NATIVE = 0,   // the game uses the system cursor; absolute input works as is
    MOUSE_PENDING = 1,  // relative game, cursor not located yet; absolute input is accepted
    MOUSE_LOCKED = 2,   // the game's cursor follows absolute input
    MOUSE_RELATIVE = 3, // relative game whose cursor could not be located
};

// Delivers a host event. `absolute`: e.x/e.y is where the pointer should be.
void mouse_host_event(const HostEvent& e, bool absolute);
void mouse_tick();
int mouse_mode();
bool mouse_script();               // scripted move/click go through the tracker
bool mouse_busy();                 // still steering the cursor or holding back clicks
void mouse_context(int ctx);       // 0 unknown, 1 menu, 2 gameplay
void mouse_command(const std::string& args);

// Hooks filled in by src/mouse.cpp, so the input modules stay independent of it.
struct MouseHooks {
    void (*di_poll)(u32 buf, u32 len) = nullptr;
    void (*get_pos)() = nullptr;
    void (*set_pos)(int x, int y) = nullptr;  // before g_mx/g_my change
    void (*dos_poll)(int kind) = nullptr;     // 0 position, 1 mickeys, 2 warp, 3 handler
    void (*relative)() = nullptr;             // relative motion from elsewhere
};
extern MouseHooks* g_mouse_hooks;

// Provided by the input modules.
struct MouseSource {
    void (*move)(int dx, int dy);
    bool (*pending)();
    bool (*active)();
    void (*ranges)(std::vector<std::pair<u32, u32>>& out);
};
extern MouseSource* g_dos_mouse;
bool dinput_mouse_polled(bool* exclusive);
void dinput_mouse_feed(int dx, int dy);
bool dinput_mouse_pending();
void vm_ranges(std::vector<std::pair<u32, u32>>& out);

// Native macOS host: window, Metal presentation, input, audio output. Implemented in src/host/.
#pragma once
#include "cpu.h"
#include <string>
#include <vector>

struct HostEvent {
    enum Type { Key, MouseMove, MouseButton, Wheel, Quit, Focus } type;
    int vk = 0, dik = 0;   // Windows virtual key and DirectInput scancode
    int ch = 0;            // character for WM_CHAR, 0 if none
    bool down = false, repeat = false;
    float x = 0, y = 0;    // normalized 0..1 inside the game image
    float dx = 0, dy = 0;  // relative motion in guest-ish pixels
    int button = 0;        // 0 left, 1 right, 2 middle
    bool relative = false; // only dx/dy are meaningful (captured or trackpad motion)
};
struct HostPad { bool on = false; float x = 0, y = 0; u32 buttons = 0; };  // bits: 0 A,1 B,2 X,3 Y,4 LB,5 RB,6 back,7 start,8 up,9 down,10 left,11 right,12 LT,13 RT

void host_init(const std::string& title, bool headless);
void host_poll(std::vector<HostEvent>& out);  // non-blocking
HostPad host_pad();
void host_show_cursor(bool show);
void host_warp_mouse(float nx, float ny);
void host_message(const std::string& title, const std::string& text);

// Present a 2D frame, 0xAARRGGBB (BGRA in memory).
void host_present(const u32* bgra, int w, int h);
// Read back the last presented frame at its internal render resolution.
bool host_capture(std::vector<u32>& bgra, int& w, int& h);
void host_set_status(const std::string& s);  // subtitle / HUD text

// Audio: callback fills interleaved stereo s16 at 44100 Hz, on the audio thread.
typedef void (*AudioCb)(s16* out, int frames);
void host_audio_start(AudioCb cb);

// Metal interop for the Glide backend (bridged Objective-C pointers).
void* host_mtl_device();
void* host_mtl_queue();
void host_present_texture(void* mtlTexture, float aspect);  // texture holds the finished frame
void host_display_size(int& w, int& h);                     // drawable size in pixels

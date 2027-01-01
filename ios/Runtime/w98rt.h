// C interface between the iPad app and one copy of the w98 runtime.
// The runtime keeps global state and runs once per loaded image, so the app embeds several
// identical copies (Frameworks/w98rt<N>.framework) and loads a fresh one for every session.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define W98RT_ABI 3
#define W98RT_SYMBOL "w98rt_api"

enum { W98RT_KEY, W98RT_MOVE, W98RT_BUTTON, W98RT_WHEEL, W98RT_RELEASE, W98RT_POINT, W98RT_CONTEXT };  // POINT: absolute move. CONTEXT: button = context, down = no eager search

typedef struct {
    int type;
    int vk, dik, ch;
    int down, repeat;
    int button;
    float x, y, dx, dy;
} W98Event;

typedef struct { int on; float x, y; uint32_t buttons; } W98Pad;

typedef struct {
    float aspect;
    int guest_w, guest_h;
    uint64_t frames;
    int cursor;       // guest wants a visible cursor
    int paused;       // guest is inside the pause loop
    int ai;           // AI upscaler available (-1 unknown)
    char upscale[16];
    char status[128];
    int scene;        // index of the last matched file trigger, -1 if none
    int scene_seq;    // increments on every trigger hit
    int mouse;        // MouseMode in src/mouse.h: 3 = needs relative motion
} W98State;

// Callbacks into the app. All are invoked on the runtime thread.
typedef struct {
    void* ctx;
    void* layer;  // CAMetalLayer*
    int (*ask)(void* ctx, const char* title, const char* text, unsigned type);
    void (*audio)(void* ctx, void (*cb)(int16_t* out, int frames));  // cb == NULL: stop, synchronous
    void (*warp)(void* ctx, float x, float y);
    const char* triggers;  // newline-separated lowercase substrings of guest paths; may be NULL
} W98Host;

typedef struct {
    int abi;
    // Blocks until the game ends. Returns the exit code; *fatal is "" for a normal exit.
    int (*run)(const W98Host* host, int argc, char** argv, const char** fatal);
    // Thread-safe.
    void (*event)(const W98Event* e);
    void (*key)(const char* name, int down);      // named key (w98_key)
    void (*pad)(const W98Pad* p);
    void (*pause)(int paused);
    void (*visible)(int visible);                 // 0 stops GPU presentation (background)
    void (*resize)(int w, int h);
    void (*upscale)(const char* mode);
    void (*screenshot)(void);
    void (*command)(const char* cmd);
    void (*quit)(void);
    void (*state)(W98State* out);
    int (*map_key)(int mac, int* vk, int* dik);
    // Returns the image to its freshly loaded state. 0 if that is not possible.
    int (*reset)(void);
} W98Api;

typedef const W98Api* (*W98ApiFn)(void);

#ifdef __cplusplus
}
#endif

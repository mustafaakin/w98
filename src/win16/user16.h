// Internal interfaces of the Win16 USER translation layer (src/win16/user16*).
#pragma once
#include "win16/w16.h"
#include "ui/uiint.h"
#include <cctype>
#include <strings.h>

namespace u16w {
using namespace ui;

// ---- Win32 calls ----
u32 api(const char* dll, const char* name, std::initializer_list<u32> a);
inline u32 ua(const char* n, std::initializer_list<u32> a = {}) { return api("user32.dll", n, a); }
inline u32 ga(const char* n, std::initializer_list<u32> a = {}) { return api("gdi32.dll", n, a); }
inline u32 ka(const char* n, std::initializer_list<u32> a = {}) { return api("kernel32.dll", n, a); }

// ---- handles ----
inline u16 to16(u32 h) { return h ? h16(h) : 0; }
inline u32 to32(u32 h) { h &= 0xffff; return h ? h32(h) : 0; }
inline u32 hwnd32(u32 h) { h &= 0xffff; return h == 0xffff ? 0xffff : to32(h); }
inline u32 after32(u32 h) { return to32(h); }
inline u16 after16(u32 h) { return to16(h); }
// 16-bit instance handles are stored unchanged in the 32-bit window.
inline u16 inst16(u32 h) { return h < 0x10000 ? (u16)h : to16(h); }
inline u32 inst32(u32 h) { return h & 0xffff; }
inline u32 idmenu32(u32 v, u32 style) { return (style & (WS_CHILD | WS_POPUP)) == WS_CHILD ? (v & 0xffff) : to32(v); }
inline u16 idmenu16(u32 v) { return v < 0x10000 ? (u16)v : to16(v); }

// ---- pointers and scalars ----
inline u32 sx(u32 v) { return (u32)(s32)(s16)v; }
inline u32 sxm1(u32 v) { return (v & 0xffff) == 0xffff ? 0xffffffff : v & 0xffff; }  // only -1 is negative
inline int rs(u32 p) { return (s16)r16(p); }
inline u32 cw32(u32 v) { return (v & 0xffff) == 0x8000 ? CW_USEDEFAULT : sx(v); }
inline u32 lin(u32 seg) { return seg >> 16 ? lin16(seg) : 0; }
inline u32 idres(u32 seg) { return seg >> 16 ? lin16(seg) : seg; }  // integer id or string
inline u32 gmlin(u32 h) { return h ? lin16(mkseg(h, 0)) : 0; }
inline u32 ret16(u32 v) { return v & 0xffff; }
inline u32 rets(u32 v) { return (u32)(s32)(s16)v; }

// n signed 16-bit ints <-> n 32-bit ints
inline void i2l(u32 d, u32 s, int n) { for (int i = 0; i < n; i++) w32(d + 4 * i, rs(s + 2 * i)); }
inline void l2i(u32 d, u32 s, int n) { for (int i = 0; i < n; i++) w16(d + 2 * i, r32(s + 4 * i)); }
inline Rc rc16(u32 p) { return p ? Rc{rs(p), rs(p + 2), rs(p + 4), rs(p + 6)} : Rc{}; }
inline void put16(u32 p, const Rc& r) { if (!p) return; w16(p, r.l); w16(p + 2, r.t); w16(p + 4, r.r); w16(p + 6, r.b); }

// A 32-bit copy of a RECT16/POINT16 that is written back when it goes out of scope.
struct X32 {
    u32 src, p = 0; int n; bool back;
    X32(u32 s, int cnt = 4, bool wb = true) : src(s), n(cnt), back(wb) {
        if (!s) return;
        p = galloc(4 * cnt + 8); i2l(p, s, cnt);
    }
    ~X32() { if (!p) return; if (back) l2i(src, p, n); gfree(p); }
    X32(const X32&) = delete;
    operator u32() const { return p; }
};

// Scratch memory addressable from 16-bit code, released at the end of the scope.
struct Frame {
    std::vector<Tmp16> blocks;
    std::vector<u32> bufs;
    Frame() {}
    Frame(const Frame&) = delete;
    ~Frame();
    Tmp16 alloc(u32 n);
    u32 str(u32 lin);            // copy a string (or pass an integer id through); returns segptr
    u32 copy(u32 lin, u32 n);    // copy bytes; returns segptr
    u32 buf(u32 n) { u32 p = galloc(n + 8); bufs.push_back(p); return p; }
};
u32 perm_str(const std::string& s);  // interned string in 16-bit memory

// ---- other 16-bit modules ----
u32 kern16(int ord, const char* sig, std::initializer_list<u32> a = {}, u16 ds = 0);
u16 task16(u32 tid);
u32 task32(u16 task);

// ---- window procedures ----
void init16();
u32 proc32(u32 p16, bool dlg = false);  // 32-bit callable for a 16-bit proc
u32 proc16(u32 p32);                    // 16-bit callable for a 32-bit proc
bool is16proc(u32 p32);
u32 call_wp(u32 p16, u32 h, u32 m, u32 wp, u32 lp);  // h is a 32-bit handle


// ---- messages ----
typedef std::function<u32(u32 h, u32 m, u32 wp, u32 lp)> Sink;
// Translate a 16-bit message and deliver it in 32-bit form. kind selects control-message mapping.
u32 to_32(u32 h, u32 m, u32 wp, u32 lp, Kind kind, const Sink& sink);
// Translate a 32-bit message and deliver it in 16-bit form (h passed to sink is still 32-bit).
u32 to_16(u32 h, u32 m, u32 wp, u32 lp, const Sink& sink);
u32 send16(u32 h, u32 m, u32 wp, u32 lp);
u32 post16(u32 h, u32 m, u32 wp, u32 lp);
u32 callproc16(u32 p16, u32 h, u32 m, u32 wp, u32 lp);
Kind kind_of(u32 h);
Kind kind_of_proc(u32 p32, u32 h);
void msg_to16(u32 d16, u32 s32);
void msg_to32(u32 d32, u32 s16);
u32 dispatch16(u32 m16);
u32 cs_to16(Frame& f, u32 h, u32 cs32);  // returns segptr of a CREATESTRUCT16
void cs_back(u32 cs32, u32 seg);
void cs_to32(Frame& f, u32 h, u32 cs16, u32 cs32);

// Creation in progress from 16-bit code, so the original pointers reach the window procedure.
struct Creating {
    u32 cls = 0, title = 0, cls16 = 0, title16 = 0, param = 0, param16 = 0;
    u32 h = 0; bool mdi = false;
};
extern std::vector<Creating*> creating;
// Dialog creation in progress.
struct DlgCtx {
    u32 menu = 0; u32 h = 0;
    std::map<u32, u32> data;  // 32-bit create param -> 16-bit segptr
};
extern std::vector<DlgCtx*> dlgctx;
void dlg_created(u32 h, u32 cs);

// ---- resources ----
u32 res(u16 inst, u32 type, u32 name, u32* size = nullptr);
u32 load_icon16(u16 inst, u32 name, bool cursor, int cx = 0, int cy = 0);
u32 load_bmp16(u16 inst, u32 name);
u32 load_menu16(u16 inst, u32 name);
std::string load_str16(u16 inst, u32 id, bool* found = nullptr);
u32 icon_from(u32 data, u32 n, bool cursor);

// ---- classes ----
struct Cls16 { u32 menu = 0; u16 inst = 0; };
Cls16* cls16(WClass* c);

// ---- hooks ----
bool cwp_active();
void cwp_hook16(u32 h, u32 m, u32 wp, u32 lp);

void forget_window(u32 h);
void reap();  // release 16-bit aliases of destroyed windows

// ---- generic forwarding ----
// map: one char per argument. h handle, w word, s signed, l long, P pointer, z string, r RECT16, i RECT16 (in),
// p POINT16, t POINT16 by value, n INT16 out.
// ret: h handle, w word, s signed word, l long.
struct Fwd { int ord; const char* name; const char* target; const char* map; char ret; };
void forward(const char* mod, const char* dll, const Fwd* t, size_t n);
#define FWD_TABLE(mod, dll, ...) \
    static const u16w::Fwd fwd_##mod[] = {__VA_ARGS__}; \
    static struct FwdReg_##mod { FwdReg_##mod() { u16w::forward(#mod, dll, fwd_##mod, std::size(fwd_##mod)); } } fwdreg_##mod;

}  // namespace u16w

#define U16(ord, name, sig) W16(USER, ord, name, sig)
#define H(i) u16w::to32(a[i])
#define I(i) ((u32)(s32)a.s(i))

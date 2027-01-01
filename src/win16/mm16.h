// Internals shared by the Win16 MMSYSTEM and MSVIDEO layers.
#pragma once
#include "gdi16.h"

namespace mm16 {
template <class... T> inline u32 M(const char* fn, T... v) { return x16::call("winmm.dll", fn, v...); }
enum : u32 { E_BADDEV = 2, E_HANDLE = 5, E_NODRIVER = 6, E_NOMEM = 7, E_UNSUP = 8, E_PARAM = 11 };
inline u32 dev(u32 v) { return x16::fwd_arg('d', v); }

// mm16_drv.cpp: 16-bit installable drivers.
u16 drv_open16(const std::string& name, const std::string& section, u32 param);
u32 drv_send16(u16 h, u32 msg, u32 a, u32 b);
u32 drv_close16(u16 h, u32 a, u32 b);
u16 drv_module16(u16 h);
bool drv_is16(u16 h);
u16 drv_open_fn16(u32 proc, u32 param);
u32 def_driver(u32 id, u32 h, u32 msg, u32 a, u32 b);
// mm16_video.cpp: MCI movies for 16-bit programs and the Gryphon ARBC codec.
void video_hook();
void video_opened(u32 id);          // bind the movie just opened to its MCI id
u32 video_palette(u32 id);
void video_show(u32 id);
void video_assert(u32 id, bool on);
u16 arbc_open(u32 handler);
bool arbc_is(u16 h);
u32 arbc_send(u16 h, u32 msg, u32 a, u32 b);
u32 arbc_close(u16 h);
}
#define MM16(ord, name, sig) W16(MMSYSTEM, ord, name, sig)

// Entry points gdi32 forwards to the OpenGL implementation.
#pragma once
#include "cpu.h"
u32 ogl_choose_pixel_format(u32 dc, u32 pfd);
u32 ogl_set_pixel_format(u32 dc, u32 fmt, u32 pfd);
u32 ogl_describe_pixel_format(u32 dc, u32 fmt, u32 size, u32 pfd);
u32 ogl_get_pixel_format(u32 dc);
u32 ogl_swap_buffers(u32 dc);

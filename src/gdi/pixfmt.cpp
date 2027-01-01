// OpenGL pixel format calls, forwarded to src/gl.
#include "gdi.h"
#include "gl/glhooks.h"
GAPI(ChoosePixelFormat, 2) { return ogl_choose_pixel_format(a[0], a[1]); }
GAPI(SetPixelFormat, 3) { return ogl_set_pixel_format(a[0], a[1], a[2]); }
GAPI(SwapBuffers, 1) { return ogl_swap_buffers(a[0]); }
GAPI(DescribePixelFormat, 4) { return ogl_describe_pixel_format(a[0], a[1], a[2], a[3]); }
GAPI(GetPixelFormat, 1) { return ogl_get_pixel_format(a[0]); }

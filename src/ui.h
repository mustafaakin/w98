// Contract between user32 (src/user.cpp, src/ui) and GDI (src/gdi).
#pragma once
#include "core.h"

// ---- provided by GDI ----
// DC for a window. (x,y) is the client origin on the shared desktop framebuffer; drawing is clipped to w x h.
u32 gdi_window_dc(u32 hwnd, int x, int y, int w, int h);
void gdi_window_release(u32 dc);
// Resize the desktop framebuffer used by GDI windows and present it if it changed.
void gdi_desktop(int w, int h);
void gdi_present();
bool gdi_desktop_active();
// Load a bitmap from a packed DIB in guest memory (RT_BITMAP) or a .bmp file. Returns HBITMAP or 0.
u32 gdi_load_dib(u32 dib);
u32 gdi_load_bmp(const std::string& winpath);
// Direct drawing helpers for controls. Colors are COLORREF (0x00BBGGRR).
void gdi_fill(u32 dc, int l, int t, int r, int b, u32 color);
void gdi_text(u32 dc, int x, int y, const std::string& s, u32 color, u32 font = 0);
void gdi_text_size(u32 dc, const std::string& s, int& w, int& h, u32 font = 0);
void gdi_blit_bitmap(u32 dc, int x, int y, u32 hbitmap);
bool gdi_bitmap_size(u32 hbitmap, int& w, int& h);
u32 gdi_brush_color(u32 hbrush);
u32 gdi_make_font(int height, bool bold, const std::string& face);

// ---- provided by user32 ----
// Client rectangle of a window in desktop coordinates.
bool user_client_rect(u32 hwnd, int& x, int& y, int& w, int& h);
u32 user_send(u32 hwnd, u32 msg, u32 wp, u32 lp);
// Outer window rectangle in desktop coordinates.
bool user_window_rect(u32 hwnd, int& x, int& y, int& w, int& h);
// True while user32 is showing a GDI desktop of windows and dialogs.
bool user_ui_active();
// True while a fullscreen presenter owns the screen and windows have no frame.
bool user_fullscreen();
// Optional: GDI drew on a window outside WM_PAINT, so overlapping children need repainting.
void user_painted(u32 hwnd);

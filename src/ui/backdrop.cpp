// Keeps the last DirectDraw frame behind dialogs shown over a fullscreen game.
#include "uiint.h"
#include "d3d/dd.h"

namespace ui {

bool draw_backdrop() {
    dd::Surf* s = dd::primary;
    if (!s || !s->mem || s->w <= 0 || s->h <= 0) return false;
    dd::cpu_read(s);
    Img im; im.w = s->w; im.h = s->h; im.px.resize(im.w * im.h);
    dd::decode(s, {0, 0, s->w, s->h}, im.px.data());
    for (u32& p : im.px) p |= 0xff000000;
    u32 dc = gdi_window_dc(DESKTOP, 0, 0, g_screen_w, g_screen_h);
    draw_img(dc, 0, 0, im, g_screen_w, g_screen_h);
    gdi_window_release(dc);
    return true;
}
void restore_backdrop() { if (dd::primary) dd::surf_touch_primary(dd::primary); }

}  // namespace ui

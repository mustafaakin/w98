// Detects whether another presenter owns the screen.
#include "gdi.h"
#include "games.h"
#include "glide/glide.h"
#include "d3d/dd.h"

bool gdi::glide_owns() { return gl::G.open && gl::G.active; }
int gdi::ddraw_owns() { return dd::primary ? 1 : 0; }

// Apply the per-game desktop depth before the guest can query it through user32.
static struct EarlyDepth {
    EarlyDepth() {
        on_tick([] {
            static bool done; if (done) return; done = true;
            if (g_game.num_opt("bpp", 0)) gdi::init();
        });
    }
} early_depth;

// Weak defaults so the tree links while DOS modules are incomplete.
#include "dos.h"
#define WEAK __attribute__((weak))
namespace dos {
WEAK u32 vga_rd(u32 a, int n) { return 0; }
WEAK void vga_wr(u32 a, u32 v, int n) {}
WEAK void vga_init() {}
WEAK void vga_frame() {}
WEAK void vga_int10() {}
WEAK void snd_init() {}
WEAK void snd_speaker(u8) {}
WEAK void kbd_init() {}
WEAK void mouse_init() {}
WEAK void xms_init() {}
WEAK void ems_init() {}
WEAK void dpmi_init() {}
WEAK void mscdex_init() {}
}
WEAK bool dos_main() { return false; }

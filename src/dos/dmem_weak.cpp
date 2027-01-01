// Weak defaults for the optional hooks used by dmem/dpmi/dcd.
#include "dos.h"
#define WEAK __attribute__((weak))
namespace dos {
WEAK void mach_run_until(const bool& done) {
    while (!done) {
        if (C.halted) { C.halted = false; }
        cpu_exec(20000);
    }
}
WEAK void cpu_mem_changed(u32, u32) {}
WEAK void cpu_prefetch(int) {}
WEAK u32 cpu_msw_or;
WEAK bool (*cpu_irq_hold)();
WEAK bool (*cpu_int_hook)(u8, int, u32, bool);
WEAK u32 ext_alloc(u32) { return 0; }
WEAK void ext_free(u32) {}
WEAK u32 ext_largest() { return 0; }
WEAK u32 dmem_device(const char*) { return 0; }
WEAK bool dmem_ioctl(u32, bool, u32, u16) { return true; }
WEAK bool dpmi_rm_farcall(u32) { return false; }
WEAK void dpmi_proc_exit(u16) {}
WEAK bool dpmi_active() { return false; }
WEAK int cd_drive() { return -1; }
WEAK void cd_audio_gain(float, float) {}
}

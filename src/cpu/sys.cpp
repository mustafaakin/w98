// Port I/O and guest exception delivery.
#include "internal.h"
#include <time.h>

bool (*cpu_exception_hook)(Cpu*, u32, u32) = nullptr;
u32 cpu_exception_info = 0;

namespace x86 {

bool (*port_hook)(u32, bool, u8&) = nullptr;

void raise_exc(Cpu* c, u32 eip, u32 code, const char* why, u32 info, u32 resume) {
    if (cpu_exception_hook) {
        u32 saved = c->eip;
        c->eip = resume ? resume : eip;
        cpu_exception_info = info;
        if (cpu_exception_hook(c, code, eip)) return;
        c->eip = saved;
    }
    bad_insn(c, eip, why);
}

namespace {

// ---- 8254 PIT ----
struct Chan {
    u32 reload = 65536;
    u8 mode = 3, access = 3;
    bool whi = false, rhi = false, latched = false, status_l = false, armed = true, stopped = false;
    u8 wlo = 0, status = 0;
    u16 latch = 0;
    u64 start = 0, held = 0;
};
Chan ch[3];
u8 port61 = 0;
u64 skew = 0;
u8 cmos_idx = 0;
u32 vga_n = 0;

u64 now_ns() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
// 1.193182 MHz. Each access advances the clock a little, like real ISA I/O, so that
// calibration loops never observe zero elapsed ticks.
u64 pit_now() {
    u64 ns = now_ns();
    return ns / 1000000000ull * 1193182 + ns % 1000000000ull * 1193182 / 1000000000ull + skew;
}
u64 elapsed(Chan& k) { return k.stopped ? k.held : pit_now() - k.start; }

u16 count_of(Chan& k) {
    u64 t = elapsed(k);
    switch (k.mode) {
    case 3: return (u16)((k.reload - (t * 2) % k.reload) & ~1u);
    case 2: return (u16)(k.reload - t % k.reload);
    default: return (u16)(k.reload - t);
    }
}
bool out_of(Chan& k) {
    if (!k.armed) return k.mode != 0;
    u64 t = elapsed(k);
    switch (k.mode) {
    case 0: case 1: return t >= k.reload;
    case 2: return t % k.reload != k.reload - 1;
    case 3: return t % k.reload < (k.reload + 1) / 2;
    default: return t != k.reload;
    }
}
void gate(Chan& k, bool on) {
    if (on && k.stopped) { k.start = pit_now() - k.held; k.stopped = false; }
    else if (!on && !k.stopped) { k.held = pit_now() - k.start; k.stopped = true; }
}
void latch(Chan& k) { if (!k.latched) { k.latch = count_of(k); k.latched = true; } }

void pit_ctl(u8 v) {
    int n = v >> 6;
    if (n == 3) {  // read-back
        for (int i = 0; i < 3; i++) if (v & (2 << i)) {
            Chan& k = ch[i];
            if (!(v & 0x20)) latch(k);
            if (!(v & 0x10) && !k.status_l) {
                k.status = (out_of(k) ? 0x80 : 0) | (k.armed ? 0 : 0x40) | k.access << 4 | k.mode << 1;
                k.status_l = true;
            }
        }
        return;
    }
    Chan& k = ch[n];
    int acc = (v >> 4) & 3;
    if (!acc) { latch(k); return; }
    k.access = acc;
    k.mode = (v >> 1) & 7;
    if (k.mode > 5) k.mode -= 4;
    k.whi = k.rhi = k.latched = k.status_l = k.armed = false;
}
void pit_load(int n, u32 v) {
    Chan& k = ch[n];
    k.reload = v ? v : 65536;
    k.start = pit_now(); k.held = 0; k.armed = true;
    k.stopped = n == 2 && !(port61 & 1);
}
void pit_write(int n, u8 v) {
    Chan& k = ch[n];
    switch (k.access) {
    case 1: pit_load(n, v); break;
    case 2: pit_load(n, v << 8); break;
    default:
        if (!k.whi) { k.wlo = v; k.whi = true; }
        else { k.whi = false; pit_load(n, k.wlo | v << 8); }
    }
}
u8 pit_read(int n) {
    Chan& k = ch[n];
    if (k.status_l) { k.status_l = false; return k.status; }
    u16 v = k.latched ? k.latch : count_of(k);
    switch (k.access) {
    case 1: k.latched = false; return (u8)v;
    case 2: k.latched = false; return v >> 8;
    default:
        if (!k.rhi) { k.rhi = true; return (u8)v; }
        k.rhi = false; k.latched = false; return v >> 8;
    }
}

// Some games busy-wait on the CMOS clock or on VGA retrace, so those must move.
u8 cmos_read() {
    auto bcd = [](int v) -> u8 { return (u8)((v / 10) << 4 | v % 10); };
    time_t t = time(nullptr); struct tm tm; localtime_r(&t, &tm);
    switch (cmos_idx & 0x7F) {
    case 0: return bcd(tm.tm_sec);
    case 2: return bcd(tm.tm_min);
    case 4: return bcd(tm.tm_hour);
    case 6: return tm.tm_wday + 1;
    case 7: return bcd(tm.tm_mday);
    case 8: return bcd(tm.tm_mon + 1);
    case 9: return bcd(tm.tm_year % 100);
    case 0x0A: return 0x26;
    case 0x0B: return 0x02;
    case 0x0C: return 0;
    case 0x0D: return 0x80;
    case 0x32: return bcd((tm.tm_year + 1900) / 100);
    }
    return 0xFF;
}
u8 vga_status() {
    u64 ns = now_ns();
    bool v = ns % 14285714 < 1200000;  // 70 Hz
    bool h = (vga_n++ & 4) != 0;
    return v ? 0x09 : h ? 0x01 : 0x00;
}

u8 in8(u32 port) {
    if (port_hook && port >= 0x100) { u8 v = 0xFF; if (port_hook(port, false, v)) return v; }
    switch (port) {
    case 0x40: case 0x41: case 0x42: skew += 8; return pit_read(port - 0x40);
    case 0x61: skew += 2; return port61 | ((pit_now() / 18) & 1 ? 0x10 : 0) | (out_of(ch[2]) ? 0x20 : 0);
    case 0x71: return cmos_read();
    case 0x3DA: case 0x3BA: return vga_status();
    }
    return 0xFF;
}
void out8(u32 port, u8 v) {
    if (port_hook && port >= 0x100 && port_hook(port, true, v)) return;
    switch (port) {
    case 0x40: case 0x41: case 0x42: pit_write(port - 0x40, v); break;
    case 0x43: pit_ctl(v); break;
    case 0x61: port61 = v & 0x0F; gate(ch[2], v & 1); break;
    case 0x70: cmos_idx = v; break;
    }
}
}  // namespace

u32 port_in(u32 port, int bytes) {
    u32 v = 0;
    for (int i = 0; i < bytes; i++) v |= (u32)in8((port + i) & 0xFFFF) << (8 * i);
    return v;
}
void port_out(u32 port, int bytes, u32 v) {
    for (int i = 0; i < bytes; i++) out8((port + i) & 0xFFFF, (u8)(v >> (8 * i)));
}
void port_reset() {
    for (auto& k : ch) k = Chan{};
    port61 = 0; skew = 0; cmos_idx = 0;
    ch[0].start = ch[1].start = pit_now();
    ch[2].stopped = true;
}

}  // namespace x86

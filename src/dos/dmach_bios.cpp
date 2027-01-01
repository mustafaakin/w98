// BIOS data area, ROM tables and the core BIOS services.
#include "dmach.h"

namespace dos {

static u32 wait_flag, wait_ev;

static void int08() {
    u32 t = m32(0x46c) + 1;
    if (t >= 0x1800b0) { t = 0; s8w(0x470, 1); }
    s32w(0x46c, t);
    if (u8 m = m8(0x440)) { s8w(0x440, m - 1); if (m == 1) s8w(0x43f, m8(0x43f) & 0xf0); }
}

// A synthetic fixed disk for programs that probe the BIOS.
static void sector(int lba, u8* b) {
    memset(b, 0, 512);
    if (lba == 0) {
        u8* e = b + 0x1be;
        e[0] = 0x80; e[1] = 1; e[2] = 1; e[4] = 6; e[5] = 15; e[6] = 0xff; e[7] = 0xff;
        u32 st = 63, n = 1024 * 16 * 63 - 63;
        memcpy(e + 8, &st, 4); memcpy(e + 12, &n, 4);
        b[510] = 0x55; b[511] = 0xaa;
    } else if (lba == 63) {
        static const u8 bs[] = {0xeb, 0x3c, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0', 0, 2, 32, 1, 0, 2, 0, 2, 0, 0, 0xf8, 0x80, 0, 63, 0, 16, 0, 63, 0, 0, 0, 0, 0, 0x0f, 0};
        memcpy(b, bs, sizeof bs);
        b[0x24] = 0x80; b[0x26] = 0x29; u32 s = 0x1234abcd; memcpy(b + 0x27, &s, 4);
        memcpy(b + 0x2b, "W98 DOS    FAT16   ", 19);
        b[510] = 0x55; b[511] = 0xaa;
    }
}
static void d13(u8 st) { AH(st); carry(st != 0); s8w(C.dl() & 0x80 ? 0x474 : 0x441, st); }
static void int13() {
    u8 fn = C.ah(), d = C.dl();
    bool hd = d == 0x80;
    switch (fn) {
    case 0x00: case 0x0d: d13(0); return;
    case 0x01: { u8 s = m8(d & 0x80 ? 0x474 : 0x441); d13(s); AL(s); return; }
    case 0x02: case 0x03: case 0x04: case 0x0a: case 0x0b: {
        if (!hd) { AL(0); d13(d & 0x80 ? 1 : 0x80); return; }
        int cyl = C.ch() | (C.cl() & 0xc0) << 2, sec = C.cl() & 63, n = C.al();
        if (!sec) { d13(4); return; }
        int lba = (cyl * 16 + C.dh()) * 63 + sec - 1;
        if (fn == 2 || fn == 0x0a) for (int i = 0; i < n; i++) { u8 b[512]; sector(lba + i, b); gwrite(C.at(ES, C.bx()) + i * 512, b, 512); }
        d13(0); return;
    }
    case 0x08:
        if (hd) { d13(0); AL(0); CX(0xfeff); DX(0x0f01); return; }
        if (d == 0) { d13(0); AL(0); BX(4); CX(0x4f12); DX(0x0101); setseg(ES, 0xf000); DI(0xefc7); return; }
        AX(0); BX(0); CX(0); DX(0); d13(1); return;
    case 0x10: case 0x11: case 0x0c: case 0x09: case 0x14: d13(hd ? 0 : 0x80); return;
    case 0x15:
        if (hd) { carry(false); AH(3); CX(0x000f); DX(0xbc00); return; }
        carry(false); AH(d == 0 ? 2 : 0); return;
    case 0x16: d13(d == 0 ? 6 : 0x80); return;
    case 0x41: d13(1); return;
    default: d13(1);
    }
}

static u32 ext_kb() { return (RAM_SIZE >> 10) - 1024; }
static void int15() {
    switch (C.ah()) {
    case 0x24:
        switch (C.al()) {
        case 0: a20_set(false); break;
        case 1: a20_set(true); break;
        case 2: AL(a20_get()); break;
        case 3: BX(3); break;
        default: AH(0x86); carry(true); return;
        }
        AH(0); carry(false); return;
    case 0x41: carry(false); return;
    case 0x4f: carry(true); return;
    case 0x80: case 0x81: case 0x82: case 0x85: case 0x90: case 0x91: AH(0); carry(false); return;
    case 0x83:
        if (C.al()) { sched_cancel(wait_ev); wait_ev = 0; s8w(0x4a0, 0); carry(false); return; }
        if (wait_ev) { carry(true); return; }
        wait_flag = C.at(ES, C.bx());
        s8w(0x4a0, 1);
        wait_ev = sched((u64(C.cx()) << 16 | C.dx()) * 1000, [] { wait_ev = 0; p8(wait_flag, g8(wait_flag) | 0x80); s8w(0x4a0, 0); });
        carry(false); return;
    case 0x84: joy_bios(); return;
    case 0x86: {
        u64 end = emu_ns() + (u64(C.cx()) << 16 | C.dx()) * 1000;
        emu_wait([end] { return emu_ns() >= end; });
        AH(0); carry(false); return;
    }
    case 0x87: {
        u32 g = C.at(ES, C.si()), n = C.cx() * 2u;
        auto base = [&](u32 o) { return g16(g + o + 2) | u32(g8(g + o + 4)) << 16 | u32(g8(g + o + 7)) << 24; };
        u32 s = base(0x10), d = base(0x18);
        if (u64(s) + n > RAM_SIZE || u64(d) + n > RAM_SIZE) { AH(2); carry(true); return; }
        memmove(RAM + d, RAM + s, n);
        AH(0); carry(false); C.flag(ZF, true); return;
    }
    case 0x88: AX(std::min<u32>(ext_kb(), 0xfc00)); carry(false); return;
    case 0xc0: setseg(ES, 0xf000); BX(0xe6f5); AH(0); carry(false); return;
    case 0xc1: carry(true); AH(0x86); return;
    case 0xe8:
        if (C.al() == 1) {
            u32 k = ext_kb();
            u32 lo = std::min<u32>(k, 0x3c00), hi = k > 0x3c00 ? (k - 0x3c00) / 64 : 0;
            AX(lo); CX(lo); BX(hi); DX(hi); carry(false); return;
        }
        if (C.al() == 0x20 && C.r[EDX] == 0x534d4150) {
            u32 f = C.at(ES, C.di()); int i = C.bx();
            u32 b = i ? 0x100000 : 0, l = i ? RAM_SIZE - 0x100000 : 0x9fc00;
            if (i > 1) { carry(true); return; }
            p32(f, b); p32(f + 4, 0); p32(f + 8, l); p32(f + 12, 0); p32(f + 16, 1);
            C.r[EAX] = 0x534d4150; C.r[EBX] = i ? 0 : 1; C.r[ECX] = 20; carry(false); return;
        }
        break;
    }
    AH(0x86); carry(true);
}

static void int1a() {
    int ms; time_t t = rtc_now(&ms); tm m; local_tm(&t, &m);
    auto set = [&] { m.tm_isdst = -1; rtc_set(mktime(&m)); };
    switch (C.ah()) {
    case 0: { u32 k = m32(0x46c); CX(k >> 16); DX(k); AL(m8(0x470)); s8w(0x470, 0); return; }
    case 1: s32w(0x46c, u32(C.cx()) << 16 | C.dx()); s8w(0x470, 0); return;
    case 2: CH(bcd(m.tm_hour)); CL(bcd(m.tm_min)); DH(bcd(m.tm_sec)); DL(0); carry(false); return;
    case 3: m.tm_hour = unbcd(C.ch()); m.tm_min = unbcd(C.cl()); m.tm_sec = unbcd(C.dh()); set(); carry(false); return;
    case 4: CH(bcd((m.tm_year + 1900) / 100)); CL(bcd(m.tm_year % 100)); DH(bcd(m.tm_mon + 1)); DL(bcd(m.tm_mday)); carry(false); return;
    case 5: m.tm_year = unbcd(C.ch()) * 100 + unbcd(C.cl()) - 1900; m.tm_mon = unbcd(C.dh()) - 1; m.tm_mday = unbcd(C.dl()); set(); carry(false); return;
    case 6: case 7: carry(false); return;
    }
    carry(true);
}

static void int70() {
    io_out(0x70, 0x0c, 1); io_in(0x71, 1);
    eoi(8);
    if (!int_is_default(0x4a)) call_int_safe(0x4a);
}

void bios_init() {
    // BIOS data area
    s16w(0x400, 0x3f8); s16w(0x408, 0x378);
    s16w(0x410, 0x0226 | 0x01);  // FPU, PS/2 mouse, 80x25 color, one floppy, one serial
    s16w(0x413, 640);
    s16w(0x41a, 0x1e); s16w(0x41c, 0x1e); s16w(0x480, 0x1e); s16w(0x482, 0x3e);
    s8w(0x449, 3); s16w(0x44a, 80); s16w(0x44c, 0x1000); s16w(0x460, 0x0607); s16w(0x463, 0x3d4); s8w(0x465, 0x29); s8w(0x466, 0x30);
    time_t t = rtc_now(); tm m; local_tm(&t, &m);
    s32w(0x46c, u32((m.tm_hour * 3600 + m.tm_min * 60 + m.tm_sec) * 1193182.0 / 65536.0));
    s8w(0x475, 1);
    memset(RAM + 0x478, 1, 8);
    s8w(0x484, 24); s16w(0x485, 16); s8w(0x487, 0x60); s8w(0x488, 0xf9); s8w(0x489, 0x51); s8w(0x48a, 0x08);
    s8w(0x496, 0x10);

    // ROM identity
    memcpy(RAM + 0xfe000, "W98 DOS BIOS", 12);
    memcpy(RAM + 0xffff5, "01/01/92", 8);
    s8w(0xffffe, 0xfc); s8w(0xfffff, 0x55);
    rom_put(0xfe6f5, {8, 0, 0xfc, 0x00, 0x01, 0x70, 0x40, 0, 0, 0});
    rom_put(0xfefc7, {0xaf, 0x02, 0x25, 0x02, 0x12, 0x1b, 0xff, 0x6c, 0xf6, 0x0f, 0x08});
    rom_put(0xfe401, {0x00, 0x04, 16, 0, 0, 0xff, 0xff, 0, 0x08, 0, 0, 0, 0x00, 0x04, 63, 0});
    int_set(0x1e, mkfar(0xf000, 0xefc7));
    int_set(0x41, mkfar(0xf000, 0xe401)); int_set(0x46, mkfar(0xf000, 0xe401));
    int_set(0x1d, mkfar(0xf000, 0xf0a4)); int_set(0x1f, 0);
    rom_put(0xffff0, {0xea, 0x5b, 0xe0, 0x00, 0xf0});

    auto quit_cb = cb_new("reboot", [] { logf("dos: reboot requested"); quit(0); });
    s8w(cb_code(0xfe05b, quit_cb), 0xcf);
    int_hook(0x19, "int19", [] { logf("dos: int 19h reboot"); quit(0); });
    int_hook(0x18, "int18", [] { fatal("dos: int 18h (no boot device)"); });

    // int 8: tick, user hook, EOI.
    u32 a = cb_code(0xffea5, cb_new("int08", [] { stat_int(8, 0); int08(); }));
    // Like the IBM BIOS, preserve AX, DX and DS around int 1Ch; BASIC runtimes rely on it.
    rom_put(a, {0x50, 0x52, 0x1e, 0xcd, 0x1c, 0xfa, 0xb0, 0x20, 0xe6, 0x20, 0x1f, 0x5a, 0x58, 0xcf});
    int_raw(8, mkfar(0xf000, 0xfea5), [] { int08(); eoi(0); });

    u32 e1 = rom_code({0x50, 0xb0, 0x20, 0xe6, 0x20, 0x58, 0xcf});
    u32 e2 = rom_code({0x50, 0xb0, 0x20, 0xe6, 0xa0, 0xe6, 0x20, 0x58, 0xcf});
    for (int v = 0x0a; v <= 0x0f; v++) int_raw(v, romfar(e1), [] { eoi(0); });
    for (int v = 0x71; v <= 0x77; v++) int_raw(v, romfar(e2), [] { eoi(8); });
    u32 e9 = rom_code({0x50, 0xb0, 0x20, 0xe6, 0xa0, 0x58, 0xcd, 0x0a, 0xcf});  // IRQ 9 -> int 0Ah
    int_raw(0x71, romfar(e9), [] { eoi(9); });
    int_hook(0x70, "int70", int70);
    int_hook(0x74, "int74", [] { eoi(12); });

    int_hook(0x00, "int00", [] {
        u32 sp = C.at(SS, C.sp());
        fatal("dos: divide error at %04x:%04x", m16(sp + 2), m16(sp));
    });
    int_hook_at(0x10, "int10", 0xff065, [] { vga_int10(); });
    int_hook_at(0x11, "int11", 0xff84d, [] { AX(m16(0x410)); });
    int_hook_at(0x12, "int12", 0xff841, [] { AX(m16(0x413)); });
    int_hook_at(0x13, "int13", 0xfe3fe, int13);
    int_hook_at(0x14, "int14", 0xfe739, [] { AH(0x80); });
    int_hook_at(0x15, "int15", 0xff859, int15);
    int_hook_at(0x17, "int17", 0xfefd2, [] { AH(0x01); });
    int_hook_at(0x1a, "int1a", 0xffe6e, int1a);
    int_set(0x05, mkfar(0xf000, 0xff54)); s8w(0xfff54, 0xcf);
    int_set(0x02, mkfar(0xf000, 0xe2c3)); s8w(0xfe2c3, 0xcf);
}

}  // namespace dos

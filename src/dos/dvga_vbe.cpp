// VESA BIOS extensions 2.0.
#include "dvga.h"
#include <cstdlib>

namespace dos { u32 ext_alloc_top(u32); }

namespace dos::vga {

static const VbeMode vmodes[] = {
    {0x100, 640, 400, 8}, {0x101, 640, 480, 8}, {0x102, 800, 600, 4}, {0x103, 800, 600, 8},
    {0x105, 1024, 768, 8}, {0x107, 1280, 1024, 8},
    {0x10d, 320, 200, 15}, {0x10e, 320, 200, 16}, {0x10f, 320, 200, 32},
    {0x110, 640, 480, 15}, {0x111, 640, 480, 16}, {0x112, 640, 480, 32},
    {0x113, 800, 600, 15}, {0x114, 800, 600, 16}, {0x115, 800, 600, 32},
    {0x116, 1024, 768, 15}, {0x117, 1024, 768, 16}, {0x118, 1024, 768, 32},
    {0x119, 1280, 1024, 15}, {0x11a, 1280, 1024, 16}, {0x11b, 1280, 1024, 32},
    {0x150, 320, 200, 8}, {0x151, 320, 240, 8}, {0x152, 320, 400, 8}, {0x153, 320, 480, 8},
    {0x154, 400, 300, 8}, {0x155, 512, 384, 8},
    {0x160, 320, 240, 15}, {0x161, 320, 240, 16}, {0x162, 320, 240, 32},
    {0x163, 640, 400, 15}, {0x164, 640, 400, 16}, {0x165, 640, 400, 32},
    {0x166, 512, 384, 15}, {0x167, 512, 384, 16}, {0x168, 512, 384, 32},
    {0x170, 640, 480, 24}, {0x171, 800, 600, 24}, {0x172, 320, 200, 24},
};

static u8* hostmem;
static bool memtried;
static u8 dpms;

static int bpp_bytes(int bpp) { return (bpp + 7) / 8; }
static u32 mode_pitch(const VbeMode& m) { return m.bpp == 4 ? m.w / 8 : m.w * bpp_bytes(m.bpp); }
static const VbeMode* find(int id) {
    for (auto& m : vmodes) if (m.id == id) return &m;
    return nullptr;
}
static bool fits(const VbeMode& m) { return m.bpp == 4 || mode_pitch(m) * m.h <= svsize; }

// Backing store for SVGA modes. It lives in guest RAM so the linear framebuffer is plain memory.
void vbe_mem() {
    if (memtried) return;
    memtried = true;
    const u32 MB = 1 << 20;
    u32 want = 8 * MB;
    u32 base = mach_lfb(want);
    if (!base) {
        u32 avail = ext_largest();
        want = avail >= 24 * MB ? 4 * MB : avail >= 6 * MB ? 2 * MB : 0;
        if (want) base = ext_alloc_top(want);
    }
    if (base) { svphys = base; svsize = want; svmem = P(base); }
    else { svphys = 0; svsize = 4 * MB; hostmem = (u8*)calloc(1, svsize); svmem = hostmem; }
    if (trace_level() || g_verbose) logf("vga: %u MB SVGA memory at %08x", svsize >> 20, svphys);
}

void vbe_bank(u32 b) {
    u32 n = svsize >> 16;
    if (b < n) V.sv.bank = b << 16;
}
void vbe_start(u32 off) {
    if (off >= svsize) return;
    V.sv.start = off;
    V.sv.sy = off / V.sv.pitch;
    V.sv.sx = (off % V.sv.pitch) / V.sv.bytespp;
    V.dirty = true;
}

static u32 ext_lo;
static void ext_out(u16 p, u32 v, int n) {
    if (!V.sv.on) return;
    switch (p - PORT_EXT) {
    case 0: vbe_bank(v & 0xffff); break;
    case 2: if (n == 4) vbe_start(v); else ext_lo = v & 0xffff; break;
    case 4: vbe_start(ext_lo | (v & 0xffff) << 16); break;
    case 6: dac_set(v >> 24, v >> 16, v >> 8, v); break;
    }
}

// Position-independent 32-bit stubs for VBE function 0Ah. They only touch I/O ports, so clients may copy them.
static u32 pm_len;
static void build_pmif() {
    std::vector<u8> c(8);
    auto b = [&](std::initializer_list<u8> l) { c.insert(c.end(), l); };
    auto mark = [&](int i) { c[i * 2] = c.size(); c[i * 2 + 1] = c.size() >> 8; };
    auto movdx = [&](u16 p) { b({0x66, 0xba, u8(p), u8(p >> 8)}); };
    // set window: BX = window, DX = bank
    mark(0);
    b({0x50, 0x52});                 // push eax; push edx
    b({0x89, 0xd0});                 // mov eax, edx
    movdx(PORT_EXT);
    b({0x66, 0xef});                 // out dx, ax
    b({0x5a, 0x58, 0xc3});
    // set display start: DX:CX = start in dwords (CX is the low half)
    mark(1);
    b({0x50, 0x52});
    b({0x0f, 0xb7, 0xc2});           // movzx eax, dx
    b({0xc1, 0xe0, 0x10});           // shl eax, 16
    b({0x66, 0x89, 0xc8});           // mov ax, cx
    b({0xc1, 0xe0, 0x02});           // shl eax, 2
    movdx(PORT_EXT + 2);
    b({0xef});                       // out dx, eax
    b({0x5a, 0x58, 0xc3});
    // set palette: CX = count, DX = first, ES:EDI = table
    mark(2);
    b({0x50, 0x51, 0x52, 0x56, 0x57});
    b({0x0f, 0xb7, 0xc9});           // movzx ecx, cx
    b({0x0f, 0xb7, 0xf2});           // movzx esi, dx
    movdx(PORT_EXT + 6);
    b({0xe3, 23});                   // jecxz end
    b({0x26, 0x8b, 0x07});           // mov eax, es:[edi]
    b({0x25, 0xff, 0xff, 0xff, 0x00});  // and eax, 0xffffff
    b({0xc1, 0xc6, 0x18});           // rol esi, 24
    b({0x09, 0xf0});                 // or eax, esi
    b({0xc1, 0xce, 0x18});           // ror esi, 24
    b({0xef, 0x46});                 // out dx, eax; inc esi
    b({0x83, 0xc7, 0x04});           // add edi, 4
    b({0xe2, u8(256 - 23)});         // loop over the 23-byte body
    b({0x5f, 0x5e, 0x5a, 0x59, 0x58, 0xc3});
    mark(3);
    for (u16 port : {u16(PORT_EXT), u16(PORT_EXT + 2), u16(PORT_EXT + 6), u16(0x3da)}) b({u8(port), u8(port >> 8)});
    b({0xff, 0xff});
    b({0xff, 0xff});                 // no memory ranges
    pm_len = c.size();
    memcpy(P(ROM_PMIF), c.data(), c.size());
}

void vbe_init() {
    free(hostmem); hostmem = nullptr;
    svmem = nullptr; svsize = svphys = 0; memtried = false; dpms = 0;
    memset(P(ROM_WINFUNC), 0, 0x500);
    u16 id = cb_new("vbe window", [] { C.w(EAX, 0x4f05); vbe_call(); });
    u32 e = cb_code(ROM_WINFUNC, id);
    s8w(e, 0xcb);
    build_pmif();
    io_reg(PORT_EXT, 10, [](u16, int) -> u32 { return 0; }, ext_out);
    const char* s[] = {"w98 SVGA VBE 2.0", "w98", "w98 SVGA", "1.0"};
    for (int i = 0; i < 4; i++) strcpy((char*)P(ROM_STR + i * 32), s[i]);
}

void vbe_off() {
    V.sv = Svga{};
}

bool vbe_set(int id, u16 flags) {
    bool clear = !(flags & 0x8000);
    if (id < 0x100) return set_mode(id & 0x7f, clear);
    const VbeMode* m = find(id);
    if (!m) return false;
    if (m->bpp == 4) {
        if (flags & 0x4000) return false;
        set_mode(0x6a, clear);
        V.sv.mode = id; V.sv.flags = flags & 0xc000;
        return true;
    }
    vbe_mem();
    if (!fits(*m)) return false;
    if (flags & 0x4000 && !svphys) return false;
    set_mode(0x13, false);
    Svga& s = V.sv;
    s = Svga{};
    s.on = true; s.linear = flags & 0x4000; s.mode = id; s.flags = flags & 0xc000;
    s.w = m->w; s.h = m->h; s.bpp = m->bpp; s.bytespp = bpp_bytes(m->bpp); s.pitch = mode_pitch(*m);
    if (clear) memset(svmem, 0, svsize);
    V.kind = K_SVGA;
    int ch = m->h >= 480 ? 16 : 8;
    s8w(0x449, 0x20 + (m - vmodes));
    s16w(0x44a, m->w / 8);
    s8w(0x484, m->h / ch - 1);
    s16w(0x485, ch);
    s32w(0x43 * 4, farptr(ch == 16 ? ROM_F16 : ROM_F8));
    update_access();
    update_geo();
    announce();
    if (trace_level() || g_verbose) logf("vga: VBE mode %03x %dx%dx%d %s", id, m->w, m->h, m->bpp, s.linear ? "linear" : "banked");
    return true;
}

static void w16_(u8* b, int o, u16 v) { memcpy(b + o, &v, 2); }
static void w32_(u8* b, int o, u32 v) { memcpy(b + o, &v, 4); }

static void info() {
    u32 a = gptr_(ES, EDI);
    bool v2 = g32(a) == 0x32454256;  // "VBE2"
    vbe_mem();
    u8 b[512] = {};
    memcpy(b, "VESA", 4);
    w16_(b, 4, 0x0200);
    w32_(b, 6, farptr(ROM_STR));
    w32_(b, 10, 1);  // 8-bit DAC
    u32 l = ROM_MODES;
    for (auto& m : vmodes) if (fits(m)) { s16w(l, m.id); l += 2; }
    s16w(l, 0xffff);
    w32_(b, 14, farptr(ROM_MODES));
    w16_(b, 18, svsize >> 16);
    w16_(b, 20, 0x0100);
    w32_(b, 22, farptr(ROM_STR + 32));
    w32_(b, 26, farptr(ROM_STR + 64));
    w32_(b, 30, farptr(ROM_STR + 96));
    gwrite(a, b, v2 ? 512 : 256);
}

static bool mode_info(int id) {
    const VbeMode* m = find(id & 0x1ff);
    if (!m) return false;
    vbe_mem();
    if (!fits(*m)) return false;
    u8 b[256] = {};
    bool pl = m->bpp == 4;
    u16 attr = 0x1b | (m->bpp == 8 || pl ? 4 : 0);
    if (!pl && svphys) attr |= 0x80;
    w16_(b, 0, attr);
    b[2] = 7;
    w16_(b, 4, 64); w16_(b, 6, 64); w16_(b, 8, 0xa000);
    w32_(b, 12, farptr(ROM_WINFUNC));
    u32 pitch = mode_pitch(*m);
    w16_(b, 16, pitch); w16_(b, 18, m->w); w16_(b, 20, m->h);
    b[22] = 8; b[23] = m->h >= 480 ? 16 : 8;
    b[24] = pl ? 4 : 1;
    b[25] = m->bpp;
    b[26] = 1;
    b[27] = pl ? 3 : m->bpp == 8 ? 4 : 6;
    u32 pages = pl ? 1 : svsize / (pitch * m->h);
    b[29] = std::min<u32>(pages, 64) - 1;
    b[30] = 1;
    static const u8 f15[8] = {5, 10, 5, 5, 5, 0, 1, 15}, f16[8] = {5, 11, 6, 5, 5, 0, 0, 0},
                    f24[8] = {8, 16, 8, 8, 8, 0, 0, 0}, f32[8] = {8, 16, 8, 8, 8, 0, 8, 24};
    const u8* f = m->bpp == 15 ? f15 : m->bpp == 16 ? f16 : m->bpp == 24 ? f24 : m->bpp == 32 ? f32 : nullptr;
    if (f) memcpy(b + 31, f, 8);
    if (!pl) w32_(b, 40, svphys);
    gwrite(gptr_(ES, EDI), b, 256);
    return true;
}

void vbe_call() {
    Svga& s = V.sv;
    int r = 0;
    switch (C.al()) {
    case 0x00: info(); break;
    case 0x01: if (!mode_info(C.cx())) r = 1; break;
    case 0x02: if (!vbe_set(C.bx() & 0x1ff, C.bx() & 0xc000)) { r = 1; logf("vga: VBE mode %04x unavailable", C.bx()); } break;
    case 0x03: C.w(EBX, s.mode ? s.mode | s.flags : m8(0x449)); break;
    case 0x04: {
        int what = C.cx() & 15;
        if (C.dl() > 2 || (C.cx() & ~15)) { r = 1; break; }
        int n = state_xfer(C.dl(), what, gptr_(ES, EBX));
        if (C.dl() == 0) C.w(EBX, (n + 63) / 64);
        break;
    }
    case 0x05:
        if (C.bh() > 1 || C.bl() > 1) { r = 1; break; }
        if (!s.on) { if (s.mode == 0x102) { if (C.bh()) C.w(EDX, 0); } else r = 3; break; }
        if (C.bh()) C.w(EDX, s.bank >> 16);
        else if (C.dx() < (svsize >> 16)) vbe_bank(C.dx());
        else r = 1;
        break;
    case 0x06: {
        if (!s.on) {
            if (s.mode != 0x102) { r = 1; break; }
            if (C.bl() == 0) V.cr[0x13] = (C.cx() + 15) / 16;
            else if (C.bl() == 2) V.cr[0x13] = (C.cx() + 1) / 2;
            update_geo();
            u32 p = V.cr[0x13] * 2;
            if (!p) { r = 1; break; }
            C.w(EBX, p); C.w(ECX, p * 8); C.w(EDX, std::min<u32>(0x10000 / p, 0xffff));
            break;
        }
        u32 p = s.pitch;
        switch (C.bl()) {
        case 0: p = u32(C.cx()) * s.bytespp; break;
        case 1: break;
        case 2: p = C.cx(); break;
        case 3: p = 8192; break;
        default: r = 1;
        }
        if (r) break;
        if (p < u32(s.w * s.bytespp) || p > 8192) { r = 2; break; }
        if (C.bl() != 3) { s.pitch = p; V.dirty = true; }
        C.w(EBX, p); C.w(ECX, p / s.bytespp); C.w(EDX, std::min<u32>(svsize / p, 0xffff));
        break;
    }
    case 0x07: {
        if (!s.on) {
            if (s.mode != 0x102 || !V.cr[0x13]) { r = 1; break; }
            u32 p = V.cr[0x13] * 2;
            if (C.bl() == 1) { u32 st = (V.cr[0x0c] << 8) | V.cr[0x0d]; C.w(EDX, st / p); C.w(ECX, (st % p) * 8 + (V.ac[0x13] & 7)); C.h(EBX, 0); }
            else { set_start(C.dx() * p + C.cx() / 8); V.ac[0x13] = V.pan = C.cx() & 7; }
            break;
        }
        switch (C.bl()) {
        case 0x80: wait_vretrace(); [[fallthrough]];
        case 0x00: {
            u32 off = C.dx() * s.pitch + C.cx() * s.bytespp;
            if (off >= svsize) { r = 1; break; }
            vbe_start(off);
            break;
        }
        case 0x01: C.w(ECX, s.sx); C.w(EDX, s.sy); C.h(EBX, 0); break;
        default: r = 1;
        }
        break;
    }
    case 0x08:
        if (s.on && s.bpp != 8) { r = 3; break; }
        if (C.bl() == 0) {
            u8 nb = C.bh() >= 8 ? 8 : 6;
            if (nb != V.dacbits) {
                for (auto& c : V.dac) for (u8& v : c) v = nb == 8 ? (v << 2) | (v >> 4) : v >> 2;
                V.dacbits = nb; V.paldirty = V.dirty = true;
            }
        } else if (C.bl() != 1) { r = 1; break; }
        C.h(EBX, V.dacbits);
        break;
    case 0x09: {
        if (s.on && s.bpp != 8) { r = 3; break; }
        u32 a = gptr_(ES, EDI);
        int n = C.cx(), first = C.dx();
        if (first + n > 256) { r = 1; break; }
        switch (C.bl()) {
        case 0x80: wait_vretrace(); [[fallthrough]];
        case 0x00:
            for (int i = 0; i < n; i++) { u32 v = g32(a + i * 4); dac_set(first + i, v >> 16, v >> 8, v); }
            break;
        case 0x01:
            for (int i = 0; i < n; i++) { u8* c = V.dac[first + i]; g32w(a + i * 4, c[2] | c[1] << 8 | c[0] << 16); }
            break;
        default: r = 1;
        }
        break;
    }
    case 0x0a:
        if (C.bl() != 0 || ((C.cr0 & 1) && !(C.fl & 0x20000))) { r = 1; break; }
        gset_es(0xc000); C.w(EDI, ROM_PMIF - ROM_BASE); C.w(ECX, pm_len);
        break;
    case 0x10:
        switch (C.bl()) {
        case 0: C.w(EBX, 0x0710); C.w(EDI, 0); gset_es(0); break;
        case 1: dpms = C.bh(); break;
        case 2: C.h(EBX, dpms); break;
        default: r = 1;
        }
        break;
    default: r = 1;
    }
    C.w(EAX, 0x4f | r << 8);
}

}  // namespace dos::vga

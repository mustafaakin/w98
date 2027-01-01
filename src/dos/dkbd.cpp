// 8042 keyboard controller, int 9 and int 16, and host input routing.
#include "dmach.h"

extern void (*g_input_hook)(const HostEvent&);

namespace dos {

// ---------------- controller ----------------
static std::deque<u8> kq;
static u8 obuf, cmdbyte = 0x45, ccmd, kcmd;
static bool full, wrote_cmd, kdisabled, scanning = true;
static u32 kev;
static u64 last_byte;

static void kfill() {
    kev = 0;
    if (full || kq.empty()) return;
    obuf = kq.front(); kq.pop_front();
    full = true; last_byte = emu_ns();
    if (cmdbyte & 1) irq_raise(1);
}
static void klater(u64 ns = 300000) { if (!kev && !full && !kq.empty()) kev = sched(ns, kfill); }
static void kput(u8 b) { if (kq.size() < 256) kq.push_back(b); klater(full ? 300000 : 100000); }
static void kreply(u8 b) { kq.push_front(b); if (!full) { sched_cancel(kev); kfill(); } }

static u8 k_in(u16 p) {
    if (p == 0x64) return (full ? 1 : 0) | 0x14 | (wrote_cmd ? 8 : 0);
    if (full) { full = false; irq_lower(1); klater(obuf == 0xe0 || obuf == 0xe1 ? 200000 : 1000000); }
    return obuf;
}
static void k_out(u16 p, u8 v) {
    if (p == 0x64) {
        wrote_cmd = true; ccmd = 0;
        switch (v) {
        case 0x20: kreply(cmdbyte); break;
        case 0x60: case 0xd1: case 0xd2: case 0xd3: case 0xd4: ccmd = v; break;
        case 0xa7: cmdbyte |= 0x20; break;
        case 0xa8: cmdbyte &= ~0x20; break;
        case 0xa9: case 0xab: kreply(0); break;
        case 0xaa: kreply(0x55); break;
        case 0xad: cmdbyte |= 0x10; kdisabled = true; break;
        case 0xae: cmdbyte &= ~0x10; kdisabled = false; break;
        case 0xc0: kreply(0xbf); break;
        case 0xd0: kreply(0xcd | (a20_get() ? 2 : 0)); break;
        case 0xdd: a20_set(false); break;
        case 0xdf: a20_set(true); break;
        case 0xfe: logf("dos: CPU reset via keyboard controller"); quit(0);
        }
        return;
    }
    wrote_cmd = false;
    if (ccmd) {
        u8 c = ccmd; ccmd = 0;
        switch (c) {
        case 0x60: cmdbyte = v; kdisabled = v & 0x10; break;
        case 0xd1: a20_set(v & 2); if (!(v & 1)) { logf("dos: CPU reset"); quit(0); } break;
        case 0xd2: kreply(v); break;
        case 0xd4: kreply(0xfa); break;
        }
        return;
    }
    if (kcmd) { kcmd = 0; kreply(0xfa); return; }
    switch (v) {
    case 0xed: case 0xf3: case 0xf0: kcmd = v; kreply(0xfa); break;
    case 0xee: kreply(0xee); break;
    case 0xf2: kq.push_front(0x83); kq.push_front(0xab); kreply(0xfa); break;
    case 0xf4: scanning = true; kreply(0xfa); break;
    case 0xf5: scanning = false; kreply(0xfa); break;
    case 0xff: kq.clear(); scanning = true; kq.push_back(0xaa); kreply(0xfa); break;
    default: kreply(0xfa);
    }
}

// ---------------- host side ----------------
static bool held[256];
static int rep_key; static u64 rep_at; static u32 rep_ev;
static u64 rep_delay = 500000000, rep_rate = 92000000;

static void send(int dik, bool down) {
    if (!scanning) return;
    u8 sc = dik & 0x7f;
    if (dik == 0xc5) { if (down) for (u8 b : {0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5}) kput(b); return; }
    if (dik & 0x80) kput(0xe0);
    kput(sc | (down ? 0 : 0x80));
}
static void rep_tick() {
    rep_ev = 0;
    if (!rep_key || !held[rep_key]) return;
    if (kq.size() < 8) send(rep_key, true);
    rep_ev = sched(rep_rate, rep_tick);
}
static bool is_mod(int d) { int s = d & 0x7f; return s == 0x1d || s == 0x2a || s == 0x36 || s == 0x38 || s == 0x3a || s == 0x45 || s == 0x46; }
void kbd_event(const HostEvent& e) {
    int d = e.dik & 255;
    if (!d) return;
    if (d == 0x8d) d = 0x0d;
    if (d == 0xdb || d == 0xdc || d == 0xdd) return;
    if (e.down) {
        if (held[d]) return;  // typematic repeat is generated here
        held[d] = true;
        send(d, true);
        if (!is_mod(d) && d != 0xc5) { rep_key = d; sched_cancel(rep_ev); rep_ev = sched(rep_delay, rep_tick); }
    } else {
        if (!held[d]) return;
        held[d] = false;
        send(d, false);
        if (rep_key == d) { rep_key = 0; sched_cancel(rep_ev); rep_ev = 0; }
    }
}
void kbd_release_all() { for (int i = 1; i < 256; i++) if (held[i]) { HostEvent e{HostEvent::Key}; e.dik = i; kbd_event(e); } }

// ---------------- BIOS buffer ----------------
static u16 bstart() { u16 s = m16(0x480); return s ? s : 0x1e; }
static u16 bend() { u16 s = m16(0x482); return s > bstart() ? s : 0x3e; }
static u16 bnext(u16 o) { o += 2; return o >= bend() || o < bstart() ? bstart() : o; }
void kbd_push(u16 k) {
    u16 t = m16(0x41c), n = bnext(t);
    if (n == m16(0x41a)) return;
    s16w(0x400 + t, k); s16w(0x41c, n);
}
static bool bpop(u16& k, bool take) {
    u16 h = m16(0x41a);
    if (h == m16(0x41c)) return false;
    k = m16(0x400 + h);
    if (take) s16w(0x41a, bnext(h));
    return true;
}
void kbd_flush() { s16w(0x41a, m16(0x41c)); }
// Translate an enhanced code for the old interface; false if it has none.
static bool legacy(u16& k) {
    u8 s = k >> 8, a = k;
    if (s == 0xe0) { k = a == '/' ? 0x352f : 0x1c00 | a; return true; }
    if (a == 0xe0 && s) { k &= 0xff00; return true; }
    if (s > 0x84 || (a == 0xf0 && s)) return false;
    return true;
}
bool kbd_peek(u16& k, bool ext) {
    while (bpop(k, false)) {
        if (ext) { if ((k & 0xff) == 0xf0 && k >> 8) k &= 0xff00; return true; }
        if (legacy(k)) return true;
        bpop(k, true);
    }
    return false;
}
u16 kbd_get(bool ext) {
    u16 k, raw;
    while (!kbd_peek(k, ext)) {
        if (C.cr0 & 1) return 0x011b;
        kbd_auto_waiting(true);
        emu_wait([&] { u16 t; return bpop(t, false); });
        kbd_auto_waiting(false);
    }
    bpop(raw, true);
    return k;
}

// ---------------- int 9 ----------------
static const char K_LO[] = "\0\x1b" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char K_HI[] = "\0\x1b" "!@#$%^&*()_+\b\0QWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static const char K_PAD[] = "789-456+1230.";

static void mod(u16 a, u8 bit, bool on) { s8w(a, on ? m8(a) | bit : m8(a) & ~bit); }

static void int09() {
    u8 sc = k_in(0x60);
    stat_int(9, 0);
    if (dos_trace && trace_on(9, sc)) logf("int 09 scancode %02x", sc);
    if (!int_is_default(0x15)) {
        DCpu s = C; AX(0x4f00 | sc); carry(true);
        call_int(0x15);
        bool keep = C.fl & CF; sc = C.al();
        C = s;
        if (!keep) { eoi(1); return; }
    }
    eoi(1);
    u8 f3 = m8(0x496);
    if (sc == 0xe0) { s8w(0x496, f3 | 2); return; }
    if (sc == 0xe1) { s8w(0x496, f3 | 1); return; }
    if (f3 & 1) { if (sc == 0xc5) s8w(0x496, f3 & ~1); return; }
    bool ext = f3 & 2, up = sc & 0x80;
    s8w(0x496, f3 & ~2);
    sc &= 0x7f;
    bool sh = m8(0x417) & 3, ct = m8(0x417) & 4, al = m8(0x417) & 8;
    switch (sc) {
    case 0x2a: case 0x36: if (!ext) mod(0x417, sc == 0x2a ? 2 : 1, !up); return;
    case 0x1d: mod(ext ? 0x496 : 0x418, ext ? 4 : 1, !up); mod(0x417, 4, (m8(0x418) & 1) || (m8(0x496) & 4)); return;
    case 0x38: mod(ext ? 0x496 : 0x418, ext ? 8 : 2, !up); mod(0x417, 8, (m8(0x418) & 2) || (m8(0x496) & 8)); return;
    }
    if (up) {
        if (sc == 0x3a) mod(0x418, 0x40, false);
        if (sc == 0x45) mod(0x418, 0x20, false);
        if (sc == 0x46) mod(0x418, 0x10, false);
        if (sc == 0x52) mod(0x418, 0x80, false);
        return;
    }
    auto tog = [&](u8 b) { if (!(m8(0x418) & b)) { s8w(0x417, m8(0x417) ^ b); mod(0x418, b, true); } };
    auto put = [&](u8 s, u8 a) { kbd_push(s << 8 | a); };
    switch (sc) {
    case 0x3a: tog(0x40); return;
    case 0x45: tog(0x20); return;
    case 0x46:
        if (ct) { kbd_flush(); s8w(0x471, 0x80); call_int_safe(0x1b); put(0, 0); return; }
        tog(0x10); return;
    case 0x37: if (ext) { if (!ct && !al) call_int_safe(5); } else put(al ? 0x37 : ct ? 0x96 : 0x37, al || ct ? 0 : '*'); return;
    case 0x57: case 0x58: put((sc - 0x57) + (al ? 0x8b : ct ? 0x89 : sh ? 0x87 : 0x85), 0); return;
    }
    if (sc >= 0x3b && sc <= 0x44) { put(sc - 0x3b + (al ? 0x68 : ct ? 0x5e : sh ? 0x54 : 0x3b), 0); return; }
    if (ext && sc == 0x1c) { if (al) put(0xa6, 0); else put(0xe0, ct ? 10 : 13); return; }
    if (ext && sc == 0x35) { if (al) put(0xa4, 0); else if (ct) put(0x95, 0); else put(0xe0, '/'); return; }
    if (sc >= 0x47 && sc <= 0x53) {
        int i = sc - 0x47;
        static const u8 ctl[13] = {0x77, 0x8d, 0x84, 0x8e, 0x73, 0x8f, 0x74, 0x90, 0x75, 0x91, 0x76, 0x92, 0x93};
        if (sc == 0x4a || sc == 0x4e) { if (al) put(sc, 0); else if (ct) put(ctl[i], 0); else put(sc, K_PAD[i]); return; }
        if (ext) {
            if (sc == 0x52 && !ct && !al) tog(0x80);
            if (al) put(sc + 0x50, 0); else put(ct ? ctl[i] : sc, 0xe0);
            return;
        }
        if (al) { put(sc, 0); return; }
        if (ct) { put(ctl[i], 0); return; }
        bool num = bool(m8(0x417) & 0x20) != sh;
        if (num) { put(sc, K_PAD[i]); return; }
        if (sc == 0x52) tog(0x80);
        put(sc, sc == 0x4c ? 0xf0 : 0);
        return;
    }
    if (sc == 0x56) { put(sc, sh ? '|' : '\\'); return; }
    if (sc > 0x39) return;
    char lo = K_LO[sc], hi = K_HI[sc];
    bool alpha = lo >= 'a' && lo <= 'z';
    if (al) {
        if (sc >= 2 && sc <= 0x0d) put(sc + 0x76, 0);
        else if (sc == 0x39) put(sc, ' ');
        else if (sc == 1) put(1, 0xf0);
        else if (sc == 0x0e) put(0x0e, 0);
        else if (sc == 0x0f) put(0xa5, 0);
        else put(sc, alpha ? 0 : 0xf0);
        return;
    }
    if (ct) {
        if (alpha) { put(sc, lo & 0x1f); return; }
        switch (sc) {
        case 1: put(sc, 27); break;
        case 3: put(3, 0); break;
        case 7: put(sc, 0x1e); break;
        case 0x0c: put(sc, 0x1f); break;
        case 0x0e: put(sc, 0x7f); break;
        case 0x0f: put(0x94, 0); break;
        case 0x1a: put(sc, 0x1b); break;
        case 0x1b: put(sc, 0x1d); break;
        case 0x1c: put(sc, 10); break;
        case 0x2b: put(sc, 0x1c); break;
        case 0x39: put(sc, ' '); break;
        }
        return;
    }
    if (sc == 0x0f) { put(sc, sh ? 0 : 9); return; }
    bool up_ = sh;
    if (alpha && (m8(0x417) & 0x40)) up_ = !up_;
    char c = up_ ? hi : lo;
    if (c) put(sc, c);
}

static void int16() {
    u16 k; u8 fn = C.ah();
    switch (fn) {
    case 0x00: case 0x10: AX(kbd_get(fn == 0x10)); return;
    case 0x01: case 0x11:
        if (kbd_peek(k, fn == 0x11)) { AX(k); C.flag(ZF, false); } else { C.flag(ZF, true); kbd_auto_poll(); }
        return;
    case 0x02: AL(m8(0x417)); return;
    case 0x12: {
        AL(m8(0x417));
        u8 a = m8(0x418), b = m8(0x496);
        AH((a & 0x73) | (b & 0x0c) | (a & 4 ? 0x80 : 0));
        return;
    }
    case 0x03:
        if (C.al() == 5) { rep_delay = (u64(C.bh() & 3) + 1) * 250000000; rep_rate = u64(1e9 / (30.0 / (1 << ((C.bl() >> 3) & 3)) * 8 / (8 + (C.bl() & 7)))); }
        return;
    case 0x05: { bool f = bnext(m16(0x41c)) == m16(0x41a); if (!f) kbd_push(C.cx()); AL(f); return; }
    case 0x09: AL(0x20); return;
    case 0x0a: BX(0x83ab); return;
    case 0x55: if (C.al() == 0xfe) AX(0); return;  // TSR "give up time slice"
    case 0x92: AH(0x80); return;
    case 0xa2: return;
    }
    if (fn >= 0x6f && fn <= 0x7f) return;  // assorted TSR probes
    KTRACE("int16: unhandled %02x", fn);
}

void kbd_init() {
    io_reg8(0x60, 1, k_in, k_out);
    io_reg8(0x64, 1, k_in, k_out);
    s8w(cb_code(0xfe987, cb_new("int09", int09)), 0xcf);
    int_raw(9, mkfar(0xf000, 0xe987), int09);
    int_hook_at(0x16, "int16", 0xfe82e, int16);
    s8w(0x417, 0x00);
    kbd_auto_init();
}

// ---------------- routing ----------------
static void route(const HostEvent& e) {
    switch (e.type) {
    case HostEvent::Key: {
        int vk = e.vk & 255;
        g_keys[vk] = e.down ? 0x80 : 0;
        if (vk >= 0xa0 && vk <= 0xa5) g_keys[0x10 + (vk - 0xa0) / 2] = g_keys[vk & ~1] | g_keys[vk | 1];
        g_dik[e.dik & 255] = e.down ? 0x80 : 0;
        kbd_event(e);
        break;
    }
    case HostEvent::MouseMove: case HostEvent::MouseButton: case HostEvent::Wheel: mouse_event(e); break;
    case HostEvent::Quit: quit(0);
    case HostEvent::Focus:
        if (!e.down) { kbd_release_all(); mouse_release_all(); memset(g_keys, 0, 256); memset(g_dik, 0, 256); }
        break;
    }
}
void input_init() { g_input_hook = route; }

}  // namespace dos

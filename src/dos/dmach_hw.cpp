// PIC, PIT, CMOS/RTC, port 0x61, A20 and the 8237 DMA controllers.
#include "dmach.h"
#include <cmath>

namespace dos {

// ---------------- PIC ----------------
struct Pic { u8 irr, imr, isr, base; int icw; bool need4, aeoi, rd_isr, special, poll; };
static Pic pic[2];

static int pic_pick(Pic& p) {
    u8 r = p.irr & ~p.imr;
    if (!r) return -1;
    int i = __builtin_ctz(r);
    if (!p.special && p.isr && __builtin_ctz(p.isr) <= i) return -1;
    return i;
}
int pic_next() {
    if (!(pic[0].irr | pic[1].irr)) return -1;
    int s = pic_pick(pic[1]);
    if (s >= 0) pic[0].irr |= 4; else pic[0].irr &= ~4;
    int m = pic_pick(pic[0]);
    if (m < 0) return -1;
    return m == 2 ? 8 + s : m;
}
u8 pic_vec(int i) { return pic[i >> 3].base + (i & 7); }
void pic_ack(int i) {
    Pic& p = pic[i >> 3];
    p.irr &= ~(1 << (i & 7));
    if (!p.aeoi) p.isr |= 1 << (i & 7);
    if (i >= 8) { pic[0].irr &= ~4; if (!pic[0].aeoi) pic[0].isr |= 4; }
}
static void pic_kick() { if (pic_next() >= 0) cpu_stop(); }
void irq_raise(int n) {
    if (n == 2) n = 9;
    if (n < 0 || n > 15) return;
    pic[n >> 3].irr |= 1 << (n & 7);
    pic_kick();
}
void irq_lower(int n) { if (n == 2) n = 9; if (n >= 0 && n < 16) pic[n >> 3].irr &= ~(1 << (n & 7)); }
void irq_mask(int n, bool m) {
    if (n < 0 || n > 15) return;
    Pic& p = pic[n >> 3];
    if (m) p.imr |= 1 << (n & 7); else { p.imr &= ~(1 << (n & 7)); if (n >= 8) pic[0].imr &= ~4; pic_kick(); }
}
bool irq_masked(int n) { return pic[n >> 3].imr >> (n & 7) & 1; }
bool irq_pending(int n) { return n >= 0 && n < 16 && (pic[n >> 3].irr >> (n & 7) & 1); }
static void pic_eoi(Pic& p) { if (p.isr) p.isr &= p.isr - 1; }
void eoi(int i) { if (i >= 8) pic_eoi(pic[1]); pic_eoi(pic[0]); }

static void pic_cmd(Pic& p, u8 v) {
    if (v & 0x10) {
        p.imr = 0; p.isr = 0; p.irr = 0; p.icw = 2; p.need4 = v & 1; p.aeoi = false; p.rd_isr = false; p.special = false;
        return;
    }
    if (v & 0x08) {
        if (v & 2) p.rd_isr = v & 1;
        if (v & 4) p.poll = true;
        if (v & 0x40) p.special = v & 0x20;
        return;
    }
    switch (v >> 5) {
    case 1: case 5: pic_eoi(p); break;
    case 3: case 7: p.isr &= ~(1 << (v & 7)); break;
    }
    pic_kick();
}
static void pic_data(Pic& p, u8 v) {
    switch (p.icw) {
    case 2: p.base = v & 0xf8; p.icw = 3; return;
    case 3: p.icw = p.need4 ? 4 : 0; return;
    case 4: p.aeoi = v & 2; p.icw = 0; return;
    }
    p.imr = v;
    pic_kick();
}
static u8 pic_read(Pic& p, bool data) {
    if (data) return p.imr;
    if (p.poll) {
        p.poll = false;
        int i = pic_pick(p);
        if (i < 0) return 0;
        p.irr &= ~(1 << i); if (!p.aeoi) p.isr |= 1 << i;
        return 0x80 | i;
    }
    return p.rd_isr ? p.isr : p.irr;
}

// ---------------- PIT ----------------
static const double PIT_HZ = 1193182.0;
struct Pit {
    u32 reload = 0x10000, next = 0x10000;
    int mode = 3, rw = 3;
    bool bcdm = false, whi = false, rhi = false, gate = true, running = false, waiting = false, nullc = false;
    u8 wlo = 0;
    bool latched = false, slatched = false; u16 latch = 0; u8 status = 0;
    u64 start = 0;      // tick at which counting (re)started
    u64 frozen = 0;     // elapsed ticks while gated off
};
static Pit pit[3];
static u32 pit_ev;
static u64 pit_due;

static u64 ticks() { u64 n = emu_ns(); return n / 1000000000ull * 1193182ull + (n % 1000000000ull) * 1193182ull / 1000000000ull; }
static u64 ticks_ns(u64 t) { return u64(double(t) * (1e9 / PIT_HZ)) + 1; }
static u64 elapsed(Pit& p) { return p.running ? ticks() - p.start : p.frozen; }
static u16 tobcd(u32 v) { v %= 10000; return (v / 1000) << 12 | (v / 100 % 10) << 8 | (v / 10 % 10) << 4 | v % 10; }
static u32 frombcd(u32 v) { return (v >> 12 & 15) * 1000 + (v >> 8 & 15) * 100 + (v >> 4 & 15) * 10 + (v & 15); }

static u16 pit_count(Pit& p) {
    u64 e = elapsed(p); u32 r = p.reload, c;
    switch (p.mode) {
    case 2: c = r - u32(e % r); break;
    case 3: {
        u32 ph = u32(e % r), half = (r + 1) / 2;
        u32 k = ph < half ? ph : ph - half;
        c = (r & ~1u) - 2 * k;
        if (!c && (r & 1)) c = r;
        break;
    }
    default: c = u32(r - e); if (p.bcdm) c = u32((s64(r) - s64(e % 10000) + 10000) % 10000);
    }
    return p.bcdm ? tobcd(c) : u16(c);
}
u8 pit_out(int ch) {
    Pit& p = pit[ch % 3];
    u64 e = elapsed(p); u32 r = p.reload;
    switch (p.mode) {
    case 0: return !p.waiting && e >= r;
    case 1: return p.waiting || e >= r;
    case 2: return !p.running || (e % r) != r - 1;
    case 3: return !p.running || (e % r) < (r + 1) / 2;
    default: return p.waiting || e != r;
    }
}
double pit_freq(int ch) { return PIT_HZ / pit[ch % 3].reload; }

static void pit_fire();
static void pit_arm() {
    sched_cancel(pit_ev); pit_ev = 0;
    Pit& p = pit[0];
    if (!p.running) return;
    u64 t = ticks();
    if (p.mode == 2 || p.mode == 3) {
        u64 e = t - p.start;
        pit_due = p.start + (e / p.reload + 1) * p.reload;
    } else {
        pit_due = p.start + p.reload;
        if (pit_due < t) return;
    }
    pit_ev = sched(ticks_ns(pit_due - t), pit_fire);
}
static void pit_fire() {
    Pit& p = pit[0];
    pit_ev = 0;
    irq_raise(0);
    if (p.mode != 2 && p.mode != 3) return;
    u64 t = ticks();
    if (p.next != p.reload) { p.reload = p.next; p.start = pit_due; p.nullc = false; }
    u32 per = std::max<u32>(p.reload, 60);  // keep absurd rates from starving the host
    pit_due += per;
    if (pit_due + u64(per) * 4 < t) pit_due = t + per;
    pit_ev = sched(pit_due > t ? ticks_ns(pit_due - t) : 1000, pit_fire);
}
static void pit_load(int ch, u32 v) {
    Pit& p = pit[ch];
    if (p.bcdm) { v = frombcd(v); if (!v) v = 10000; } else if (!v) v = 0x10000;
    if (p.mode == 2 && v < 2) v = 2;
    p.next = v;
    bool periodic = p.mode == 2 || p.mode == 3;
    if (periodic && p.running && ch == 0) { p.nullc = true; return; }  // takes effect at the next period
    p.reload = v; p.nullc = false;
    if (p.mode == 1 || p.mode == 5) { if (!p.running) { p.waiting = true; p.frozen = 0; } }
    else {
        p.waiting = false; p.frozen = 0;
        p.running = p.gate; p.start = ticks();
    }
    if (ch == 0) pit_arm();
    if (ch == 2) snd_speaker(port61());
}
void pit_gate2(bool on) {
    Pit& p = pit[2];
    if (on == p.gate) return;
    p.gate = on;
    if (on) {
        if (p.mode == 1 || p.mode == 5 || p.mode == 2 || p.mode == 3) { p.frozen = 0; p.waiting = false; }
        if (!p.waiting) { p.start = ticks() - p.frozen; p.running = true; }
    } else {
        if (p.mode == 1 || p.mode == 5) return;
        p.frozen = elapsed(p); p.running = false;
    }
}
static void pit_latch(Pit& p) { if (!p.latched) { p.latch = pit_count(p); p.latched = true; p.rhi = false; } }
static void pit_ctrl(u8 v) {
    int ch = v >> 6;
    if (ch == 3) {
        for (int i = 0; i < 3; i++) if (v & (2 << i)) {
            Pit& p = pit[i];
            if (!(v & 0x20)) pit_latch(p);
            if (!(v & 0x10) && !p.slatched) { p.status = pit_out(i) << 7 | p.nullc << 6 | p.rw << 4 | p.mode << 1 | p.bcdm; p.slatched = true; }
        }
        return;
    }
    Pit& p = pit[ch];
    int rw = v >> 4 & 3;
    if (!rw) { pit_latch(p); return; }
    p.rw = rw; p.mode = v >> 1 & 7; if (p.mode > 5) p.mode -= 4;
    p.bcdm = v & 1; p.whi = p.rhi = false; p.latched = p.slatched = false;
    p.running = false; p.waiting = true; p.nullc = true; p.frozen = 0;
    if (ch == 0) { sched_cancel(pit_ev); pit_ev = 0; }
    if (ch == 2) snd_speaker(port61());
}
static void pit_write(int ch, u8 v) {
    Pit& p = pit[ch];
    if (p.rw == 1) pit_load(ch, v);
    else if (p.rw == 2) pit_load(ch, v << 8);
    else if (!p.whi) {
        p.wlo = v; p.whi = true;
        if (p.mode == 0) { p.running = false; p.waiting = true; p.frozen = 0; if (!ch) { sched_cancel(pit_ev); pit_ev = 0; } }
    } else { p.whi = false; pit_load(ch, p.wlo | v << 8); }
}
static u8 pit_read(int ch) {
    Pit& p = pit[ch];
    if (p.slatched) { p.slatched = false; return p.status; }
    u16 c = p.latched ? p.latch : pit_count(p);
    if (p.rw == 1) { p.latched = false; return c; }
    if (p.rw == 2) { p.latched = false; return c >> 8; }
    if (!p.rhi) { p.rhi = true; return c; }
    p.rhi = false; p.latched = false; return c >> 8;
}

// ---------------- port 61, A20 ----------------
static u8 p61;
static bool a20 = true;
u8 port61() { return p61; }
bool a20_get() { return a20; }
void a20_set(bool on) { a20 = on; }

// ---------------- CMOS / RTC ----------------
static u8 cmos[128], cidx;
static time_t rtc_base; static s64 rtc_off;
static u32 rtc_ev;
time_t rtc_now(int* ms) {
    u64 n = emu_ns();
    if (ms) *ms = int(n / 1000000 % 1000);
    return rtc_base + rtc_off + time_t(n / 1000000000ull);
}
void rtc_set(time_t t) { rtc_off = t - rtc_base - time_t(emu_ns() / 1000000000ull); }
static u8 enc(int v) { return cmos[0xb] & 4 ? v : bcd(v); }
static int dec(u8 v) { return cmos[0xb] & 4 ? v : unbcd(v); }
static void rtc_tick() {
    rtc_ev = 0;
    int rate = cmos[0xa] & 15;
    if (!(cmos[0xb] & 0x40) || !rate) return;
    if (rate < 3) rate += 7;
    cmos[0xc] |= 0xc0;
    irq_raise(8);
    rtc_ev = sched(1000000000ull >> (rate - 1), rtc_tick);
}
static void rtc_arm() {
    sched_cancel(rtc_ev); rtc_ev = 0;
    int rate = cmos[0xa] & 15;
    if ((cmos[0xb] & 0x40) && rate) { if (rate < 3) rate += 7; rtc_ev = sched(1000000000ull >> (rate - 1), rtc_tick); }
}
static u8 cmos_read() {
    time_t t = rtc_now(); tm m; local_tm(&t, &m);
    switch (cidx) {
    case 0: return enc(m.tm_sec);
    case 2: return enc(m.tm_min);
    case 4: if (cmos[0xb] & 2) return enc(m.tm_hour); else return enc((m.tm_hour + 11) % 12 + 1) | (m.tm_hour >= 12 ? 0x80 : 0);
    case 6: return enc(m.tm_wday + 1);
    case 7: return enc(m.tm_mday);
    case 8: return enc(m.tm_mon + 1);
    case 9: return enc(m.tm_year % 100);
    case 0x32: return enc((m.tm_year + 1900) / 100);
    case 0xa: return (cmos[0xa] & 0x7f) | (emu_ns() % 1000000000ull > 998000000ull ? 0x80 : 0);
    case 0xc: { u8 v = cmos[0xc]; cmos[0xc] = 0; return v; }
    case 0xd: return 0x80;
    }
    return cmos[cidx];
}
static void cmos_write(u8 v) {
    if (cidx <= 9 || cidx == 0x32) {
        time_t t = rtc_now(); tm m; local_tm(&t, &m);
        switch (cidx) {
        case 0: m.tm_sec = dec(v); break;
        case 2: m.tm_min = dec(v); break;
        case 4: m.tm_hour = cmos[0xb] & 2 ? dec(v) : dec(v & 0x7f) % 12 + (v & 0x80 ? 12 : 0); break;
        case 7: m.tm_mday = dec(v); break;
        case 8: m.tm_mon = dec(v) - 1; break;
        case 9: m.tm_year = m.tm_year / 100 * 100 + dec(v); break;
        case 0x32: m.tm_year = (dec(v) - 19) * 100 + m.tm_year % 100; break;
        default: cmos[cidx] = v; return;
        }
        m.tm_isdst = -1;
        rtc_set(mktime(&m));
        return;
    }
    if (cidx == 0xc || cidx == 0xd) return;
    cmos[cidx] = v;
    if (cidx == 0xa || cidx == 0xb) rtc_arm();
}

// ---------------- DMA ----------------
struct DmaX { u16 addr, cnt, baddr, bcnt; u8 page; std::function<void()> cb; };
static Dma dmas[8];
static DmaX dx[8];
static bool dff[2];
static u8 dcmd[2], dreq[2], dtc[2];
static const int page_ch[16] = {-1, 2, 3, 1, -1, -1, -1, 0, -1, 6, 7, 5, -1, -1, -1, 4};
static u8 pages[16];

static void dsync(int ch) {
    DmaX& x = dx[ch]; Dma& d = dmas[ch];
    if (ch < 4) {
        d.addr = u32(x.page) << 16 | x.addr; d.base = u32(x.page) << 16 | x.baddr;
        d.count = x.cnt + 1u; d.basecount = x.bcnt + 1u;
    } else {
        u32 pg = u32(x.page & 0xfe) << 16;
        d.addr = pg | u32(x.addr) << 1; d.base = pg | u32(x.baddr) << 1;
        d.count = (x.cnt + 1u) * 2; d.basecount = (x.bcnt + 1u) * 2;
    }
}
static void dnotify(int ch) { dsync(ch); if (dx[ch].cb) dx[ch].cb(); }
Dma& dma(int ch) { return dmas[ch & 7]; }
void dma_on_change(int ch, std::function<void()> fn) { dx[ch & 7].cb = std::move(fn); }
static u32 dxfer(int ch, u8* buf, u32 bytes, bool todev) {
    ch &= 7;
    Dma& d = dmas[ch]; DmaX& x = dx[ch];
    if (d.masked || (dcmd[ch >> 2] & 4)) return 0;
    u32 w = ch < 4 ? 1 : 2, n = 0;
    int dir = d.mode & 0x20 ? -1 : 1;
    while (n + w <= bytes) {
        u32 a = ch < 4 ? (u32(x.page) << 16 | x.addr) : (u32(x.page & 0xfe) << 16 | u32(x.addr) << 1);
        if (a + w <= RAM_SIZE) { if (todev) memcpy(buf + n, RAM + a, w); else memcpy(RAM + a, buf + n, w); }
        else if (todev) memset(buf + n, 0, w);
        n += w;
        x.addr += dir;
        if (x.cnt-- == 0) {
            d.tc = true; dtc[ch >> 2] |= 1 << (ch & 3);
            if (d.mode & 0x10) { x.addr = x.baddr; x.cnt = x.bcnt; }
            else d.masked = true;
            break;  // stop at terminal count so the caller sees each block end
        }
    }
    dsync(ch);
    return n;
}
u32 dma_read(int ch, u8* out, u32 bytes) { return dxfer(ch, out, bytes, true); }
u32 dma_write(int ch, const u8* in, u32 bytes) { return dxfer(ch, const_cast<u8*>(in), bytes, false); }

static u8 dma_in(int c, int r) {
    if (r < 8) {
        DmaX& x = dx[c * 4 + (r >> 1)];
        u16 v = r & 1 ? x.cnt : x.addr;
        bool hi = dff[c]; dff[c] = !hi;
        return hi ? v >> 8 : v;
    }
    if (r == 8) { u8 v = dtc[c] | dreq[c] << 4; dtc[c] = 0; return v; }
    if (r == 15) { u8 v = 0xf0; for (int i = 0; i < 4; i++) if (dmas[c * 4 + i].masked) v |= 1 << i; return v; }
    return 0xff;
}
static void dma_out(int c, int r, u8 v) {
    int ch = c * 4 + (v & 3);
    if (r < 8) {
        ch = c * 4 + (r >> 1);
        DmaX& x = dx[ch];
        u16& b = r & 1 ? x.bcnt : x.baddr;
        b = dff[c] ? (b & 0xff) | v << 8 : (b & 0xff00) | v;
        (r & 1 ? x.cnt : x.addr) = b;
        dff[c] = !dff[c];
        dmas[ch].tc = false;
        if (!dff[c]) dnotify(ch); else dsync(ch);
        return;
    }
    switch (r) {
    case 8: dcmd[c] = v; break;
    case 9: if (v & 4) dreq[c] |= 1 << (v & 3); else dreq[c] &= ~(1 << (v & 3)); break;
    case 10: dmas[ch].masked = v & 4; dnotify(ch); break;
    case 11: dmas[ch].mode = v; dnotify(ch); break;
    case 12: dff[c] = false; break;
    case 13: dff[c] = false; dcmd[c] = dreq[c] = dtc[c] = 0; for (int i = 0; i < 4; i++) { dmas[c * 4 + i].masked = true; dnotify(c * 4 + i); } break;
    case 14: for (int i = 0; i < 4; i++) { dmas[c * 4 + i].masked = false; dnotify(c * 4 + i); } break;
    case 15: for (int i = 0; i < 4; i++) { dmas[c * 4 + i].masked = v >> i & 1; dnotify(c * 4 + i); } break;
    }
}

void hw_init() {
    pic[0] = {}; pic[1] = {};
    pic[0].base = 0x08; pic[1].base = 0x70;
    pic[0].imr = 0xb8; pic[1].imr = 0x8f;
    io_reg8(0x20, 2, [](u16 p) { return pic_read(pic[0], p & 1); }, [](u16 p, u8 v) { if (p & 1) pic_data(pic[0], v); else pic_cmd(pic[0], v); });
    io_reg8(0xa0, 2, [](u16 p) { return pic_read(pic[1], p & 1); }, [](u16 p, u8 v) { if (p & 1) pic_data(pic[1], v); else pic_cmd(pic[1], v); });

    for (auto& p : pit) p = Pit{};
    pit[0].running = true; pit[0].start = ticks();
    pit[1].mode = 2; pit[1].rw = 1; pit[1].reload = pit[1].next = 18; pit[1].running = true;
    pit[2].gate = false;
    pit_arm();
    io_reg8(0x40, 4, [](u16 p) -> u8 { return (p & 3) == 3 ? 0xff : pit_read(p & 3); },
            [](u16 p, u8 v) { if ((p & 3) == 3) pit_ctrl(v); else pit_write(p & 3, v); });

    io_reg8(0x61, 1, [](u16) -> u8 { return (p61 & 0x0f) | ((emu_ns() / 15085) & 1) << 4 | pit_out(2) << 5; },
            [](u16, u8 v) { p61 = v; pit_gate2(v & 1); snd_speaker(v); });
    io_reg8(0x92, 1, [](u16) -> u8 { return a20 ? 2 : 0; }, [](u16, u8 v) { a20_set(v & 2); });
    io_reg8(0x80, 1, [](u16) -> u8 { return pages[0]; }, [](u16, u8 v) { pages[0] = v; });
    io_reg8(0xed, 1, [](u16) -> u8 { return 0xff; }, [](u16, u8) {});
    io_reg8(0xf0, 2, [](u16) -> u8 { return 0xff; }, [](u16, u8) {});

    memset(cmos, 0, sizeof cmos);
    rtc_base = time(nullptr); rtc_off = 0;
    cmos[0xa] = 0x26; cmos[0xb] = 0x02;
    cmos[0x10] = 0x40; cmos[0x12] = 0xf0; cmos[0x14] = 0x0f;
    cmos[0x15] = 0x80; cmos[0x16] = 0x02;
    u32 ext = std::min<u32>((RAM_SIZE >> 10) - 1024, 0xfc00);
    cmos[0x17] = cmos[0x30] = ext; cmos[0x18] = cmos[0x31] = ext >> 8;
    if (RAM_SIZE > (16u << 20)) { u32 hi = (RAM_SIZE - (16u << 20)) >> 16; cmos[0x34] = hi; cmos[0x35] = hi >> 8; }
    u32 sum = 0; for (int i = 0x10; i < 0x2e; i++) sum += cmos[i];
    cmos[0x2e] = sum >> 8; cmos[0x2f] = sum;
    io_reg8(0x70, 2, [](u16 p) -> u8 { return p & 1 ? cmos_read() : 0xff; }, [](u16 p, u8 v) { if (p & 1) cmos_write(v); else cidx = v & 0x7f; });

    for (int i = 0; i < 8; i++) { dmas[i] = {}; dx[i] = {}; dmas[i].masked = i != 4; dmas[i].mode = i & 3; dsync(i); }
    dmas[4].mode = 0xc0;
    io_reg8(0x00, 16, [](u16 p) { return dma_in(0, p & 15); }, [](u16 p, u8 v) { dma_out(0, p & 15, v); });
    io_reg8(0xc0, 32, [](u16 p) { return dma_in(1, (p - 0xc0) >> 1); }, [](u16 p, u8 v) { dma_out(1, (p - 0xc0) >> 1, v); });
    io_reg8(0x81, 15, [](u16 p) -> u8 { return pages[p & 15]; }, [](u16 p, u8 v) {
        pages[p & 15] = v;
        int ch = page_ch[p & 15];
        if (ch >= 0) { dx[ch].page = v; dnotify(ch); }
    });
}

}  // namespace dos

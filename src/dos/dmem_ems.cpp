// LIM EMS 4.0 driver (int 67h) with a four-page frame.
#include "dmem.h"
#include <array>
#include <cstdlib>

namespace dos {
void int_raw(u8 vec, u32 far, std::function<void()> fn);

namespace {

constexpr u32 PG = 0x4000;
constexpr int NH = 255;
constexpr u16 FRAME = DMEM_EMS_FRAME >> 4;

struct Map { u16 h = 0xffff, pg = 0xffff; bool operator==(const Map& o) const { return h == o.h && pg == o.pg; } };
typedef std::array<Map, 4> Ctx;

struct Handle {
    bool used = false;
    std::vector<u16> pages;  // indices into the backing store
    u8 name[8] = {};
    bool saved = false;
    Ctx ctx;
    u16 owner = 0;
};
Handle hs[NH];
std::vector<u8> store;
std::vector<u16> freepg;
u32 total;
Ctx cur;
u32 alt_save;
u32 call_ret;
struct CallCtx { u16 h; bool seg; std::vector<std::pair<u16, u16>> old; };
std::vector<CallCtx> calls;

u8* back(u16 h, u16 pg) { return store.data() + size_t(hs[h].pages[pg]) * PG; }
u8* slot(int i) { return P(DMEM_EMS_FRAME + i * PG); }

// Write the frame back so the backing store is coherent.
void flush() {
    for (int i = 0; i < 4; i++) if (cur[i].h != 0xffff) memcpy(back(cur[i].h, cur[i].pg), slot(i), PG);
}
void set_slot(int i, Map m) {
    if (cur[i] == m) return;
    if (cur[i].h != 0xffff) memcpy(back(cur[i].h, cur[i].pg), slot(i), PG);
    cur[i] = m;
    if (m.h != 0xffff) {
        for (int k = 0; k < 4; k++) if (k != i && cur[k] == m) memcpy(back(m.h, m.pg), slot(k), PG);
        memcpy(slot(i), back(m.h, m.pg), PG);
    } else memset(slot(i), 0xff, PG);
    cpu_mem_changed(DMEM_EMS_FRAME + i * PG, PG);
}
bool valid(u16 h) { return h < NH && hs[h].used; }
void set_ctx(const Ctx& c) {
    for (int i = 0; i < 4; i++) {
        Map m = c[i];
        if (m.h != 0xffff && (!valid(m.h) || m.pg >= hs[m.h].pages.size())) m = {};
        set_slot(i, m);
    }
}
void drop_pages(u16 h, u16 from) {
    for (int i = 0; i < 4; i++) if (cur[i].h == h && cur[i].pg >= from) set_slot(i, {});
}

u8 check_map(u16 h, u16 phys, u16 pg) {
    if (phys > 3) return 0x8b;
    if (pg != 0xffff && pg >= hs[h].pages.size()) return 0x8a;
    return 0;
}
void do_map(u16 h, u16 phys, u16 pg) { set_slot(phys, pg == 0xffff ? Map{} : Map{h, pg}); }
int seg_slot(u16 seg) { return seg >= FRAME && seg < FRAME + 0x1000 && !(seg & 0x3ff) ? (seg - FRAME) >> 10 : -1; }
u16 phys_of(u16 v, bool seg) { if (!seg) return v; int s = seg_slot(v); return s < 0 ? 0xffff : s; }

typedef std::vector<std::pair<u16, u16>> MapList;  // logical, physical
MapList read_list(u32 a, int n, bool seg) {
    MapList l;
    for (int i = 0; i < n; i++) l.push_back({m16(a + i * 4), phys_of(m16(a + i * 4 + 2), seg)});
    return l;
}
u8 map_list(u16 h, const MapList& l) {
    for (auto& [pg, ph] : l) if (u8 e = check_map(h, ph, pg)) return e;
    for (auto& [pg, ph] : l) do_map(h, ph, pg);
    return 0;
}

void save_ctx(u32 a) { for (int i = 0; i < 4; i++) { s16w(a + i * 4, cur[i].h); s16w(a + i * 4 + 2, cur[i].pg); } }
u8 load_ctx(u32 a) {
    Ctx c;
    for (int i = 0; i < 4; i++) {
        c[i] = {m16(a + i * 4), m16(a + i * 4 + 2)};
        if (c[i].h != 0xffff && (!valid(c[i].h) || c[i].pg >= hs[c[i].h].pages.size())) return 0xa3;
        if (c[i].h == 0xffff) c[i].pg = 0xffff;
    }
    set_ctx(c); return 0;
}

void grow(Handle& h, u32 n) {
    while (h.pages.size() < n) { u16 p = freepg.back(); freepg.pop_back(); memset(store.data() + size_t(p) * PG, 0, PG); h.pages.push_back(p); }
}
void shrink(u16 id, u32 n) {
    Handle& h = hs[id];
    if (n >= h.pages.size()) return;
    drop_pages(id, n);
    while (h.pages.size() > n) { freepg.push_back(h.pages.back()); h.pages.pop_back(); }
}
void release(u16 id) { shrink(id, 0); hs[id] = {}; }

u8 alloc(u16 n, bool zero_ok) {
    if (!n && !zero_ok) return 0x89;
    if (n > total) return 0x87;
    if (n > freepg.size()) return 0x88;
    int id = 1; while (id < NH && hs[id].used) id++;
    if (id == NH) return 0x85;
    hs[id] = {}; hs[id].used = true; hs[id].owner = dos_psp();
    grow(hs[id], n);
    C.w(EDX, id); return 0;
}
bool named(const u8* n) { for (int i = 0; i < 8; i++) if (n[i]) return true; return false; }
int by_name(const u8* n) {
    for (int i = 0; i < NH; i++) if (hs[i].used && !memcmp(hs[i].name, n, 8)) return i;
    return -1;
}

struct Region { bool ems; u16 h; u32 off; };
u8 region(u32 d, u32 len, Region& r) {
    u8 t = m8(d); u16 h = m16(d + 1), o = m16(d + 3), s = m16(d + 5);
    if (t > 1) return 0x98;
    r.ems = t; r.h = h;
    if (!t) {
        r.off = lin(s, o); r.h = 0;
        return r.off + len > 0x100000 ? 0xa2 : 0;
    }
    if (!valid(h)) return 0x83;
    if (s >= hs[h].pages.size()) return 0x8a;
    if (o >= PG) return 0x95;
    r.off = s * PG + o;
    return u64(r.off) + len > hs[h].pages.size() * PG ? 0x93 : 0;
}
void xfer(const Region& r, u8* b, u32 len, bool wr) {
    if (!r.ems) { if (wr) phys_write(r.off, b, len); else phys_read(r.off, b, len); return; }
    for (u32 o = r.off; len;) {
        u32 k = std::min(len, PG - o % PG); u8* p = back(r.h, o / PG) + o % PG;
        if (wr) memcpy(p, b, k); else memcpy(b, p, k);
        b += k; o += k; len -= k;
    }
}
u8 move(u32 d, bool xchg) {
    u32 len = m32(d);
    if (len > 0x100000) return 0x96;
    if (!len) return 0;
    Region s, t; u8 e;
    if ((e = region(d + 4, len, s)) || (e = region(d + 11, len, t))) return e;
    u8 res = 0;
    if (s.ems == t.ems && s.h == t.h && s.off < t.off + len && t.off < s.off + len) {
        if (xchg) return 0x97;
        res = 0x92;
    }
    flush();
    std::vector<u8> a(len);
    xfer(s, a.data(), len, false);
    if (xchg) { std::vector<u8> b(len); xfer(t, b.data(), len, false); xfer(s, b.data(), len, true); }
    xfer(t, a.data(), len, true);
    for (int i = 0; i < 4; i++) if (cur[i].h != 0xffff) { memcpy(slot(i), back(cur[i].h, cur[i].pg), PG); cpu_mem_changed(DMEM_EMS_FRAME + i * PG, PG); }
    return res;
}

void rpush(u16 v) { C.w(ESP, C.sp() - 2); s16w(C.at(SS, C.sp()), v); }
u16 rpop() { u16 v = m16(C.at(SS, C.sp())); C.w(ESP, C.sp() + 2); return v; }

u8 ems() {
    u8 fn = C.ah(), al = C.al(); u16 h = C.dx();
    u32 si = C.at(DS, C.si()), di = C.at(ES, C.di());
    auto need = [&] { return valid(h); };
    switch (fn) {
    case 0x40: return 0;
    case 0x41: C.w(EBX, FRAME); return 0;
    case 0x42: C.w(EBX, freepg.size()); C.w(EDX, total); return 0;
    case 0x43: return alloc(C.bx(), false);
    case 0x44: {
        if (al > 3) return 0x8b;
        if (!need()) return 0x83;
        if (u8 e = check_map(h, al, C.bx())) return e;
        do_map(h, al, C.bx()); return 0;
    }
    case 0x45:
        if (!need()) return 0x83;
        if (hs[h].saved) return 0x86;
        if (!h) shrink(0, 0); else release(h);
        return 0;
    case 0x46: C.l(EAX, 0x40); return 0;
    case 0x47:
        if (!need()) return 0x83;
        if (hs[h].saved) return 0x8d;
        hs[h].saved = true; hs[h].ctx = cur; return 0;
    case 0x48:
        if (!need()) return 0x83;
        if (!hs[h].saved) return 0x8e;
        hs[h].saved = false; set_ctx(hs[h].ctx); return 0;
    case 0x4b: { int n = 0; for (auto& x : hs) n += x.used; C.w(EBX, n); return 0; }
    case 0x4c: if (!need()) return 0x83; C.w(EBX, hs[h].pages.size()); return 0;
    case 0x4d: {
        int n = 0;
        for (int i = 0; i < NH; i++) if (hs[i].used) { s16w(di, i); s16w(di + 2, hs[i].pages.size()); di += 4; n++; }
        C.w(EBX, n); return 0;
    }
    case 0x4e:
        switch (al) {
        case 0: save_ctx(di); return 0;
        case 1: return load_ctx(si);
        case 2: save_ctx(di); return load_ctx(si);
        case 3: C.l(EAX, 16); return 0;
        }
        return 0x8f;
    case 0x4f:
        switch (al) {
        case 0: {
            u16 n = m16(si); if (n > 4) return 0x8b;
            int sl[4];
            for (int i = 0; i < n; i++) if ((sl[i] = seg_slot(m16(si + 2 + i * 2))) < 0) return 0x8b;
            s16w(di, n);
            for (int i = 0; i < n; i++) { u32 o = di + 2 + i * 6; s16w(o, sl[i]); s16w(o + 2, cur[sl[i]].h); s16w(o + 4, cur[sl[i]].pg); }
            return 0;
        }
        case 1: {
            u16 n = m16(si); if (n > 4) return 0xa3;
            Ctx c = cur;
            for (int i = 0; i < n; i++) {
                u32 o = si + 2 + i * 6; u16 s = m16(o); Map m{m16(o + 2), m16(o + 4)};
                if (s > 3 || (m.h != 0xffff && (!valid(m.h) || m.pg >= hs[m.h].pages.size()))) return 0xa3;
                c[s] = m.h == 0xffff ? Map{} : m;
            }
            set_ctx(c); return 0;
        }
        case 2: if (C.bx() > 4) return 0x8b; C.l(EAX, 2 + C.bx() * 6); return 0;
        }
        return 0x8f;
    case 0x50:
        if (al > 1) return 0x8f;
        if (!need()) return 0x83;
        if (C.cx() > 4) return 0x8b;
        return map_list(h, read_list(si, C.cx(), al));
    case 0x51: {
        if (!need()) return 0x83;
        u32 n = C.bx(), have = hs[h].pages.size(); u8 e = 0;
        if (n > total) e = 0x87;
        else if (n > have + freepg.size()) e = 0x88;
        else if (n > have) grow(hs[h], n);
        else shrink(h, n);
        C.w(EBX, hs[h].pages.size()); return e;
    }
    case 0x52:
        switch (al) {
        case 0: if (!need()) return 0x83; C.l(EAX, 0); return 0;
        case 1: if (!need()) return 0x83; return C.bl() == 0 ? 0 : C.bl() == 1 ? 0x91 : 0x90;
        case 2: C.l(EAX, 0); return 0;
        }
        return 0x8f;
    case 0x53:
        if (al > 1) return 0x8f;
        if (!need()) return 0x83;
        if (!al) { phys_write(di, hs[h].name, 8); return 0; }
        { u8 n[8]; phys_read(si, n, 8);
          if (named(n)) { int o = by_name(n); if (o >= 0 && o != h) return 0xa1; }
          memcpy(hs[h].name, n, 8); }
        return 0;
    case 0x54:
        switch (al) {
        case 0: {
            int n = 0;
            for (int i = 0; i < NH; i++) if (hs[i].used) { s16w(di, i); memcpy(P(di + 2), hs[i].name, 8); di += 10; n++; }
            C.l(EAX, n); return 0;
        }
        case 1: {
            u8 n[8]; phys_read(si, n, 8);
            if (!named(n)) return 0xa1;
            int i = by_name(n); if (i < 0) return 0xa0;
            C.w(EDX, i); return 0;
        }
        case 2: C.w(EBX, NH); return 0;
        }
        return 0x8f;
    case 0x55: {
        if (al > 1) return 0x8f;
        if (!need()) return 0x83;
        u32 tgt = m32(si);
        if (u8 e = map_list(h, read_list(farlin(m32(si + 5)), m8(si + 4), al))) return e;
        s32w(C.at(SS, C.sp()), tgt); return 0;
    }
    case 0x56: {
        if (al == 2) { C.w(EBX, 4); return 0; }
        if (al > 2) return 0x8f;
        if (!need()) return 0x83;
        u32 tgt = m32(si);
        MapList nw = read_list(farlin(m32(si + 5)), m8(si + 4), al), old = read_list(farlin(m32(si + 10)), m8(si + 9), al);
        for (auto& [pg, ph] : old) if (u8 e = check_map(h, ph, pg)) return e;
        if (u8 e = map_list(h, nw)) return e;
        calls.push_back({h, al != 0, old});
        u16 ip = rpop(), cs = rpop(), fl = rpop();
        rpush(cs); rpush(ip); rpush(call_ret >> 16); rpush(call_ret);
        C.fl = fl; cpu_set_real_seg(CS, tgt >> 16); C.eip = tgt & 0xffff;
        return 0;
    }
    case 0x57:
        if (al > 1) return 0x8f;
        return move(si, al);
    case 0x58:
        if (al > 1) return 0x8f;
        if (!al) for (int i = 0; i < 4; i++) { s16w(di + i * 4, FRAME + i * 0x400); s16w(di + i * 4 + 2, i); }
        C.w(ECX, 4); return 0;
    case 0x59:
        if (al == 0) { u16 v[5] = {0x400, 0, 16, 0, 0}; phys_write(di, v, 10); return 0; }
        if (al == 1) { C.w(EBX, freepg.size()); C.w(EDX, total); return 0; }
        return 0x8f;
    case 0x5a:
        if (al > 1) return 0x8f;
        return alloc(C.bx(), true);
    case 0x5b:
        switch (al) {
        case 0:
            C.l(EBX, 0); cpu_set_real_seg(ES, alt_save >> 16); C.w(EDI, alt_save);
            if (alt_save) save_ctx(farlin(alt_save));
            return 0;
        case 1:
            if (C.bl()) return 0x9c;
            alt_save = farp(C.s[ES].sel, C.di());
            return alt_save ? load_ctx(di) : 0;
        case 2: C.w(EDX, 16); return 0;
        case 3: case 5: C.l(EBX, 0); return 0;
        case 4: case 6: case 7: case 8: return C.bl() ? 0x9c : 0;
        }
        return 0x8f;
    case 0x5c: return 0;
    case 0x5d:
        if (al > 2) return 0x8f;
        C.w(EBX, 0x1234); C.w(ECX, 0x5678); return 0;
    }
    return 0x84;
}

void int67() {
    u16 ax = C.ax(), bx = C.bx(), dx = C.dx();
    u8 r = ems();
    C.h(EAX, r);
    if (dmem_trace) logf("ems %04x bx=%04x dx=%04x -> %02x bx=%04x dx=%04x", ax, bx, dx, r, C.bx(), C.dx());
    else if (r && r != 0x92 && r != 0x84 && dos_trace) logf("ems %04x bx=%04x dx=%04x error %02x", ax, bx, dx, r);
}

}  // namespace

void ems_init() {
    dmem_setup();
    std::string opt = g_game.get("ems", "1");
    if (opt == "0" || opt == "off") return;
    int mb = atoi(opt.c_str());
    if (mb <= 1) mb = std::clamp<int>(RAM_SIZE >> 20, 1, 32);
    total = std::min(mb, 32) * 64;
    store.assign(size_t(total) * PG, 0);
    for (int i = total; i-- > 0;) freepg.push_back(i);
    hs[0].used = true;
    memset(P(DMEM_EMS_FRAME), 0xff, 4 * PG);

    // The vector's segment must carry the device name at offset 0Ah.
    u32 dev = dos_device_add("EMMXXXX0", 0xc000);
    u16 seg = dmem_low(0x40); u32 b = u32(seg) << 4;
    s32w(b, dev ? m32(dev) : 0xffffffff); s16w(b + 4, 0xc000); s16w(b + 6, 0x20); s16w(b + 8, 0x20);
    memcpy(P(b + 10), "EMMXXXX0", 8);
    s8w(b + 0x20, 0xcb);
    s8w(cb_code(b + 0x28, cb_new("int67", int67)), 0xcf);
    u32 e = cb_code(b + 0x30, cb_new("ems call return", [] {
        if (calls.empty()) return;
        auto c = calls.back(); calls.pop_back();
        if (valid(c.h)) map_list(c.h, c.old);
    }));
    s8w(e, 0xcb);
    call_ret = farp(seg, 0x30);
    dmem_add_device("EMMXXXX0", farp(seg, 0));
    int_raw(0x67, farp(seg, 0x28), int67);
    dos_on_exit([](u16 psp) {
        for (int i = 1; i < NH; i++) if (hs[i].used && hs[i].owner == psp && psp) release(i);
    });
}

}  // namespace dos

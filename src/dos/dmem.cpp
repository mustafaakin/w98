// Extended memory pool, XMS 3.0 driver and int 15h memory services.
#include "dmem.h"
#include <cctype>
#include <cstdlib>

namespace dos {

bool dmem_trace;

// ---------------- pool ----------------
struct Blk { u32 addr, size; bool used; };
static std::vector<Blk> pool;
static u32 pool_total;
static bool ready;
static u32 low_next = DMEM_PRIV_BASE, stub_seg_base, stub_used = 0x10000;

static u32 page_up(u32 n) { return (n + 0xfff) & ~0xfffu; }

u16 dmem_low(u32 bytes) {
    dmem_setup();
    bytes = (bytes + 15) & ~15u;
    if (low_next + bytes > DMEM_PRIV_END) fatal("dmem: out of private low memory");
    u32 a = low_next; low_next += bytes;
    memset(P(a), 0, bytes);
    return a >> 4;
}

static u32 take(size_t i, u32 n, bool top) {
    Blk& b = pool[i];
    if (b.size == n) { b.used = true; return b.addr; }
    if (top) {
        b.size -= n; u32 a = b.addr + b.size;
        pool.insert(pool.begin() + i + 1, {a, n, true}); return a;
    }
    u32 a = b.addr; b.addr += n; b.size -= n;
    pool.insert(pool.begin() + i, {a, n, true}); return a;
}
u32 ext_alloc(u32 n) {
    dmem_setup();
    if (!n || n > pool_total) return 0;
    n = page_up(n);
    for (size_t i = 0; i < pool.size(); i++) if (!pool[i].used && pool[i].size >= n) return take(i, n, false);
    return 0;
}
u32 ext_alloc_top(u32 n) {
    dmem_setup();
    if (!n || n > pool_total) return 0;
    n = page_up(n);
    for (size_t i = pool.size(); i-- > 0;) if (!pool[i].used && pool[i].size >= n) return take(i, n, true);
    return 0;
}
static int find(u32 a) {
    for (size_t i = 0; i < pool.size(); i++) if (pool[i].addr == a && pool[i].used) return i;
    return -1;
}
static void coalesce(size_t i) {
    if (i + 1 < pool.size() && !pool[i + 1].used) { pool[i].size += pool[i + 1].size; pool.erase(pool.begin() + i + 1); }
    if (i > 0 && !pool[i - 1].used) { pool[i - 1].size += pool[i].size; pool.erase(pool.begin() + i); }
}
void ext_free(u32 a) {
    int i = find(a); if (i < 0) return;
    pool[i].used = false; coalesce(i);
}
u32 ext_size(u32 a) { int i = find(a); return i < 0 ? 0 : pool[i].size; }
bool ext_resize(u32 a, u32 n) {
    int i = find(a); if (i < 0 || !n || n > pool_total) return false;
    n = page_up(n);
    u32 cur = pool[i].size;
    if (n == cur) return true;
    if (n < cur) {
        pool[i].size = n;
        pool.insert(pool.begin() + i + 1, {a + n, cur - n, false});
        coalesce(i + 1); return true;
    }
    if (size_t(i + 1) >= pool.size() || pool[i + 1].used || cur + pool[i + 1].size < n) return false;
    pool[i].size = n;
    pool[i + 1].addr += n - cur; pool[i + 1].size -= n - cur;
    if (!pool[i + 1].size) pool.erase(pool.begin() + i + 1);
    return true;
}
u32 ext_realloc(u32 a, u32 n) {
    if (ext_resize(a, n)) return a;
    int i = find(a); if (i < 0 || !n || n > pool_total) return 0;
    u32 old = pool[i].size;
    std::vector<Blk> save = pool;
    ext_free(a);
    u32 b = ext_alloc(n);
    if (!b) { pool = save; return 0; }
    if (b != a) { memmove(P(b), P(a), std::min(old, n)); cpu_mem_changed(b, std::min(old, n)); }
    return b;
}
u32 ext_largest() { dmem_setup(); u32 m = 0; for (auto& b : pool) if (!b.used) m = std::max(m, b.size); return m; }
u32 ext_total_free() { dmem_setup(); u32 m = 0; for (auto& b : pool) if (!b.used) m += b.size; return m; }
u32 ext_total() { dmem_setup(); return pool_total; }

// ---------------- physical copies ----------------
static inline u64 ram_end() { return u64(RAM_SIZE) + cpu_ram_extra; }
static inline bool plain(u32 a, u32 n) { return u64(a) + n <= ram_end() && (a >= 0xC0000 || a + n <= 0xA0000); }
static inline u8 prd(u32 a) { return a - 0xA0000 < 0x20000 ? vga_rd(a, 1) : a < ram_end() ? RAM[a] : 0xff; }
static inline void pwr(u32 a, u8 v) { if (a - 0xA0000 < 0x20000) vga_wr(a, v, 1); else if (a < ram_end()) RAM[a] = v; }
void phys_read(u32 s, void* o, u32 n) {
    if (plain(s, n)) { memcpy(o, P(s), n); return; }
    for (u32 i = 0; i < n; i++) ((u8*)o)[i] = prd(s + i);
}
void phys_write(u32 d, const void* in, u32 n) {
    if (plain(d, n)) { memcpy(P(d), in, n); cpu_mem_changed(d, n); return; }
    for (u32 i = 0; i < n; i++) pwr(d + i, ((const u8*)in)[i]);
}
void phys_copy(u32 d, u32 s, u32 n) {
    if (!n) return;
    if (plain(d, n) && plain(s, n)) { memmove(P(d), P(s), n); cpu_mem_changed(d, n); return; }
    std::vector<u8> t(n); phys_read(s, t.data(), n); phys_write(d, t.data(), n);
}
std::string phys_str(u32 a, u32 max) {
    std::string s;
    for (u32 i = 0; i < max; i++) { u8 c = prd(a + i); if (!c) break; s += char(c); }
    return s;
}

// ---------------- real-mode stubs ----------------
static u32 stub_alloc(u32 n) {
    if (stub_used + n > 0x800) { stub_seg_base = u32(dmem_low(0x800)) << 4; stub_used = 0; }
    u32 a = stub_seg_base + stub_used; stub_used += (n + 3) & ~3u; return a;
}
static u32 stub_far(u32 a) { return farp(stub_seg_base >> 4, a - stub_seg_base); }
void rm_load(const RmRegs& r) {
    for (int i = 0; i < 8; i++) if (i != ESP) C.r[i] = r.r[i];
    cpu_set_real_seg(ES, r.es); cpu_set_real_seg(DS, r.ds); cpu_set_real_seg(FS, r.fs); cpu_set_real_seg(GS, r.gs);
}
void rm_store(RmRegs& r) {
    for (int i = 0; i < 8; i++) if (i != ESP) r.r[i] = C.r[i];
    r.es = C.s[ES].sel; r.ds = C.s[DS].sel; r.fs = C.s[FS].sel; r.gs = C.s[GS].sel;
    r.fl = C.fl;
}
static std::vector<std::pair<std::string, u32>> devices;
void dmem_add_device(const char* name, u32 hdr) { devices.push_back({name, hdr}); }
u32 dmem_device(const char* name) {
    std::string n = name;
    size_t k = n.find_last_of("\\/:"); if (k != n.npos) n = n.substr(k + 1);
    k = n.find('.'); if (k != n.npos) n.resize(k);
    while (!n.empty() && n.back() == ' ') n.pop_back();
    for (auto& c : n) c = toupper((u8)c);
    for (auto& d : devices) if (d.first == n) return d.second;
    return 0;
}

void dmem_setup() {
    if (ready) return;
    ready = true;
    cpu_prefetch(getenv("W98_PREFETCH") ? atoi(getenv("W98_PREFETCH")) : g_game.num_opt("prefetch", 0));
    dmem_trace = getenv("W98_DPMITRACE") || cfg.trace || dos_trace > 1;
    u32 end = RAM_SIZE & ~0xfffu;
    if (end > DMEM_EXT_BASE) { pool_total = end - DMEM_EXT_BASE; pool.push_back({DMEM_EXT_BASE, pool_total, false}); }
}

// ---------------- XMS ----------------
struct Emb { bool used = false; u32 addr = 0, kb = 0; int locks = 0; };
static Emb emb[128];
static bool hma_used, xms_on, umb_on;
static int a20_local; static bool a20_global = true;
static void a20_apply() { a20_set(a20_global || a20_local); }
struct Umb { u16 seg, paras; bool used; };
static std::vector<Umb> umbs;

static Emb* emb_get(u16 h) { return h >= 1 && h < 128 && emb[h].used ? &emb[h] : nullptr; }
static void xok() { C.w(EAX, 1); C.l(EBX, 0); }
static void xerr(u8 e) { C.w(EAX, 0); C.l(EBX, e); }

static u32 emb_addr(u16 h, u32 off, u32 len, u8& err, bool dst) {
    if (!h) {
        u32 a = farlin(off);
        if (a + len > 0x110000) { err = dst ? 0xa6 : 0xa4; return 0; }
        return a;
    }
    Emb* e = emb_get(h);
    if (!e) { err = dst ? 0xa5 : 0xa3; return 0; }
    if (u64(off) + len > u64(e->kb) * 1024) { err = dst ? 0xa6 : 0xa4; return 0; }
    return e->addr + off;
}

static void umb_merge() {
    for (size_t i = 0; i + 1 < umbs.size();)
        if (!umbs[i].used && !umbs[i + 1].used) { umbs[i].paras += umbs[i + 1].paras; umbs.erase(umbs.begin() + i + 1); }
        else i++;
}
static u16 umb_largest() { u16 m = 0; for (auto& u : umbs) if (!u.used) m = std::max(m, u.paras); return m; }

static void xms_call() {
    u8 fn = C.ah();
    DTRACE("xms %02x dx=%08x bx=%04x si=%04x", fn, C.r[EDX], C.bx(), C.si());
    switch (fn) {
    case 0x00: C.w(EAX, 0x0300); C.w(EBX, 0x035f); C.w(EDX, 1); return;
    case 0x01: if (hma_used) return xerr(0x91); hma_used = true; return xok();
    case 0x02: if (!hma_used) return xerr(0x93); hma_used = false; return xok();
    case 0x03: a20_global = true; a20_apply(); return xok();
    case 0x04: a20_global = false; a20_apply(); return xok();
    case 0x05: a20_local++; a20_apply(); return xok();
    case 0x06: if (a20_local) a20_local--; a20_apply(); return xok();
    case 0x07: C.w(EAX, a20_get() ? 1 : 0); C.l(EBX, 0); return;
    case 0x08: case 0x88: {
        u32 big = ext_largest() >> 10, tot = ext_total_free() >> 10;
        if (fn == 8) { C.w(EAX, std::min(big, 0xffffu)); C.w(EDX, std::min(tot, 0xffffu)); }
        else { C.r[EAX] = big; C.r[EDX] = tot; C.r[ECX] = RAM_SIZE - 1; }
        C.l(EBX, big ? 0 : 0xa0); return;
    }
    case 0x09: case 0x89: {
        u32 kb = fn == 9 ? C.dx() : C.r[EDX];
        int h = 1; while (h < 128 && emb[h].used) h++;
        if (h == 128) { C.w(EDX, 0); return xerr(0xa1); }
        u32 a = 0;
        if (kb) {
            a = kb > 0x3fffff ? 0 : ext_alloc(kb << 10);
            if (!a) { C.w(EDX, 0); return xerr(0xa0); }
        }
        emb[h] = {true, a, kb, 0};
        C.w(EDX, h); return xok();
    }
    case 0x0a: {
        Emb* e = emb_get(C.dx()); if (!e) return xerr(0xa2);
        if (e->locks) return xerr(0xab);
        if (e->addr) ext_free(e->addr);
        *e = {}; return xok();
    }
    case 0x0b: {
        u32 p = C.at(DS, C.si());
        u32 len = m32(p), so = m32(p + 6), dof = m32(p + 12);
        u16 sh = m16(p + 4), dh = m16(p + 10);
        u8 err = 0;
        u32 s = emb_addr(sh, so, len, err, false); if (err) return xerr(err);
        u32 d = emb_addr(dh, dof, len, err, true); if (err) return xerr(err);
        phys_copy(d, s, len); return xok();
    }
    case 0x0c: {
        Emb* e = emb_get(C.dx()); if (!e) return xerr(0xa2);
        if (e->locks >= 255) return xerr(0xac);
        e->locks++;
        C.w(EAX, 1); C.w(EDX, e->addr >> 16); C.w(EBX, e->addr); return;
    }
    case 0x0d: {
        Emb* e = emb_get(C.dx()); if (!e) return xerr(0xa2);
        if (!e->locks) return xerr(0xaa);
        e->locks--; return xok();
    }
    case 0x0e: case 0x8e: {
        Emb* e = emb_get(C.dx()); if (!e) return xerr(0xa2);
        int fr = 0; for (int i = 1; i < 128; i++) fr += !emb[i].used;
        C.w(EAX, 1); C.w(EBX, e->locks << 8);
        if (fn == 0x0e) { C.l(EBX, fr); C.w(EDX, std::min(e->kb, 0xffffu)); }
        else { C.w(ECX, fr); C.r[EDX] = e->kb; }
        return;
    }
    case 0x0f: case 0x8f: {
        Emb* e = emb_get(C.dx()); if (!e) return xerr(0xa2);
        if (e->locks) return xerr(0xab);
        u32 kb = fn == 0x0f ? C.bx() : C.r[EBX];
        if (kb > 0x3fffff) return xerr(0xa0);
        if (!kb) { if (e->addr) ext_free(e->addr); e->addr = 0; }
        else {
            u32 a = e->addr ? ext_realloc(e->addr, kb << 10) : ext_alloc(kb << 10);
            if (!a) return xerr(0xa0);
            e->addr = a;
        }
        e->kb = kb; return xok();
    }
    case 0x10: {
        if (!umb_on) { C.w(EDX, 0); return xerr(0xb1); }
        u16 n = std::max<u16>(C.dx(), 1);
        for (size_t i = 0; i < umbs.size(); i++) if (!umbs[i].used && umbs[i].paras >= n) {
            if (umbs[i].paras > n) umbs.insert(umbs.begin() + i + 1, {u16(umbs[i].seg + n), u16(umbs[i].paras - n), false});
            umbs[i].paras = n; umbs[i].used = true;
            C.w(EAX, 1); C.w(EBX, umbs[i].seg); C.w(EDX, n); return;
        }
        C.w(EDX, umb_largest()); return xerr(0xb0);
    }
    case 0x11:
        for (auto& u : umbs) if (u.used && u.seg == C.dx()) { u.used = false; umb_merge(); return xok(); }
        return xerr(0xb2);
    case 0x12:
        for (size_t i = 0; i < umbs.size(); i++) if (umbs[i].used && umbs[i].seg == C.dx()) {
            u16 n = std::max<u16>(C.bx(), 1), have = umbs[i].paras;
            bool nextfree = i + 1 < umbs.size() && !umbs[i + 1].used;
            u16 maxp = have + (nextfree ? umbs[i + 1].paras : 0);
            if (n > maxp) { C.w(EDX, maxp); return xerr(0xb0); }
            if (nextfree) umbs.erase(umbs.begin() + i + 1);
            umbs[i].paras = n;
            if (maxp > n) { umbs.insert(umbs.begin() + i + 1, {u16(umbs[i].seg + n), u16(maxp - n), false}); umb_merge(); }
            return xok();
        }
        return xerr(0xb2);
    }
    xerr(0x80);
}

// ---------------- int 15h ----------------
static bool int15() {
    u32 kb = RAM_SIZE > 0x100000 ? (RAM_SIZE - 0x100000) >> 10 : 0;
    // With XMS loaded, HIMEM hides extended memory from the BIOS query. Some programs probe it
    // anyway, so keep reporting the free amount unless xms=hide15.
    static bool hide = g_game.get("xms") == "hide15";
    u32 avail = hide && xms_on ? 0 : kb;
    if (C.ah() == 0x88) {
        C.w(EAX, std::min(avail, 0xfc00u)); C.flag(CF, false); return true;
    }
    if (C.ax() == 0xe801) {
        u32 lo = std::min(avail, 0x3c00u), hi = avail > 0x3c00 ? (avail - 0x3c00) / 64 : 0;
        C.w(EAX, lo); C.w(ECX, lo); C.w(EBX, hi); C.w(EDX, hi); C.flag(CF, false); return true;
    }
    return false;
}

void xms_init() {
    dmem_setup();
    int_chain(0x15, "int15 mem", int15);
    xms_on = g_game.get("xms", "1") != "0" && pool_total;
    if (!xms_on) return;
    a20_apply();
    umb_on = g_game.num_opt("umb", 1) != 0;
    umbs = {{u16(DMEM_UMB_BASE >> 4), u16((DMEM_UMB_END - DMEM_UMB_BASE) >> 4), false}};
    // Hookable entry: jmp short +3 ; nop ; nop ; nop
    u32 a = stub_alloc(12);
    const u8 pre[] = {0xeb, 0x03, 0x90, 0x90, 0x90};
    memcpy(P(a), pre, 5);
    u32 e = cb_code(a + 5, cb_new("xms", xms_call));
    RAM[e] = 0xcb;
    u32 entry = stub_far(a);
    int_chain(0x2f, "xms 2f", [entry] {
        if (C.ax() == 0x4300) { C.l(EAX, 0x80); return true; }
        if (C.ax() == 0x4310) { cpu_set_real_seg(ES, entry >> 16); C.w(EBX, entry); return true; }
        return false;
    });
}

}  // namespace dos

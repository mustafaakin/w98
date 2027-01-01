// DPMI 1.0 linear memory services (0401h, 0504h-050Bh) on top of real page tables.
// Paging stays off until a client asks for these services.
#include "dpmi.h"

namespace dos {
namespace dpmi {

bool paging;

namespace {
u32 pdir, arena, arena_end = 0x80000000u;
std::vector<u32> freepg;
struct LBlk { u32 base, pages; int owner; };
std::map<u32, LBlk> blks;
// PTE software bits: 0x200 = mapped (not owned).
constexpr u32 MAPPED = 0x200;

void fail(u16 e) { C.w(EAX, e); C.flag(CF, true); }

u32 pg_get() {
    if (freepg.empty()) {
        u32 n = std::min<u32>(ext_largest(), 0x40000);
        if (!n) return 0;
        u32 a = ext_alloc(n); if (!a) return 0;
        for (u32 i = n; i; i -= 4096) freepg.push_back(a + i - 4096);
    }
    u32 p = freepg.back(); freepg.pop_back();
    memset(P(p), 0, 4096);
    return p;
}
u32 avail() { return ext_total_free() + u32(freepg.size()) * 4096; }

u32 pte_addr(u32 a, bool make) {
    u32 d = pdir + (a >> 22) * 4, e = m32(d);
    if (!(e & 1)) {
        if (!make) return 0;
        u32 t = pg_get(); if (!t) return 0;
        e = t | 7; s32w(d, e);
    }
    return (e & ~0xfffu) + (a >> 12 & 0x3ff) * 4;
}
u32 pte(u32 a) { u32 p = pte_addr(a, false); return p ? m32(p) : 0; }
void pte_set(u32 a, u32 v) { u32 p = pte_addr(a, true); if (p) s32w(p, v); }
void drop(u32 a) {
    u32 p = pte_addr(a, false); if (!p) return;
    u32 e = m32(p);
    if ((e & 1) && !(e & MAPPED)) freepg.push_back(e & ~0xfffu);
    s32w(p, 0);
}
bool commit(u32 a, bool rw = true) {
    u32 p = pg_get(); if (!p) return false;
    u32 t = pte_addr(a, true); if (!t) { freepg.push_back(p); return false; }
    s32w(t, p | 5 | (rw ? 2 : 0)); return true;
}

bool enable() {
    if (paging) return true;
    pdir = pg_get(); if (!pdir) return false;
    arena = (RAM_SIZE + cpu_ram_extra + 0x3fffff) & ~0x3fffffu;
    for (u32 a = 0; a < arena; a += 4096) pte_set(a, a | 7);
    paging = true;
    C.cr3 = pdir; C.cr0 |= 0x80000000u;
    cpu_tlb_flush();
    logf("dpmi: paging enabled for DPMI 1.0 memory services");
    return true;
}

bool range_free(u32 b, u32 n) {
    u64 e = u64(b) + u64(n) * 4096;
    if (b < arena || e > arena_end) return false;
    for (auto& [h, k] : blks) if (b < k.base + k.pages * 4096 && e > k.base) return false;
    return true;
}
u32 range_find(u32 n) {
    std::vector<std::pair<u32, u32>> v;
    for (auto& [h, k] : blks) v.push_back({k.base, k.base + k.pages * 4096});
    std::sort(v.begin(), v.end());
    u64 at = arena, len = u64(n) * 4096;
    for (auto& [b, e] : v) { if (at + len <= b) return at; at = (u64(e) + 0x10000 + 0xffff) & ~0xffffull; }
    return at + len <= arena_end ? u32(at) : 0;
}
void release(LBlk& b) { for (u32 i = 0; i < b.pages; i++) drop(b.base + i * 4096); cpu_tlb_flush(); }

LBlk* find(u32 h) {
    auto i = blks.find(h);
    if (i != blks.end()) return &i->second;
    // Adopt a block from 0501h: its pages stay where they are but become individually owned.
    auto m = cl->mem.find(h);
    if (m == cl->mem.end()) return nullptr;
    u32 a = m->second, n = ext_size(a) >> 12;
    cl->mem.erase(m);
    return &(blks[h] = {a, n, cl->id});
}
bool span(LBlk* b, u32 o, u32 n) { return u64(o >> 12) + n <= b->pages; }

void resize(u32 h, LBlk& b) {
    u32 n = (C.r[ECX] + 4095) >> 12, fl = C.r[EDX];
    if (!C.r[ECX]) return fail(0x8021);
    if (n > b.pages && (fl & 1) && u64(n - b.pages) * 4096 > avail()) return fail(0x8013);
    u32 old = b.base, oldn = b.pages;
    if (n <= oldn) { for (u32 i = n; i < oldn; i++) drop(old + i * 4096); }
    else {
        if (!range_free(old + oldn * 4096, n - oldn)) {
            u32 nb = range_find(n); if (!nb) return fail(0x8012);
            for (u32 i = 0; i < oldn; i++) { pte_set(nb + i * 4096, pte(old + i * 4096)); pte_set(old + i * 4096, 0); }
            b.base = nb;
            if (fl & 2) for (u32 i = 0; i < C.r[EDI]; i++) {
                u16 s = l16(C.s[ES].base + C.r[EBX] + i * 2);
                if (!sel_valid(s)) continue;
                u32 sb = sel_base(s);
                if (sb >= old && sb - old < oldn * 4096) sel_move(s, sb - old + nb);
            }
        }
        if (fl & 1) for (u32 i = oldn; i < n; i++) commit(b.base + i * 4096);
    }
    b.pages = n;
    cpu_tlb_flush();
    C.r[EBX] = b.base; C.r[ESI] = h;
}
}  // namespace

u32 page_dir() { return pdir; }
void page_identity(u32 a, u32 n) {
    if (!paging) return;
    for (u64 x = a & ~0xfffu; x < u64(a) + n && x < 0x100000000ull; x += 4096) if (!(pte(x) & 1)) pte_set(x, u32(x) | 7);
    cpu_tlb_flush();
}
u32 l2p(u32 a) {
    if (!paging || a < arena) return a;
    u32 e = pte(a);
    return e & 1 ? (e & ~0xfffu) | (a & 0xfff) : 0xffffffffu;
}
void lread(u32 a, void* o, u32 n) {
    if (!paging) { phys_read(a, o, n); return; }
    u8* d = (u8*)o;
    while (n) {
        u32 k = std::min(n, 4096 - (a & 0xfff)), p = l2p(a);
        if (p == 0xffffffffu) memset(d, 0xff, k); else phys_read(p, d, k);
        a += k; d += k; n -= k;
    }
}
void lwrite(u32 a, const void* i, u32 n) {
    if (!paging) { phys_write(a, i, n); return; }
    const u8* s = (const u8*)i;
    while (n) {
        u32 k = std::min(n, 4096 - (a & 0xfff)), p = l2p(a);
        if (p != 0xffffffffu) phys_write(p, s, k);
        a += k; s += k; n -= k;
    }
}
std::string lstr(u32 a, u32 max) {
    std::string s;
    for (u32 i = 0; i < max; i++) { u8 c; lread(a + i, &c, 1); if (!c) break; s += char(c); }
    return s;
}
void page_end(int owner) {
    for (auto i = blks.begin(); i != blks.end();)
        if (i->second.owner == owner) { release(i->second); i = blks.erase(i); } else ++i;
}

bool page_api(u16 fn) {
    if (fn == 0x0401 || fn == 0x0504) { if (!enable()) { fail(0x8013); return true; } }
    if (!paging) return false;
    u32 eb = C.r[EBX], ec = C.r[ECX], ed = C.r[EDX], es = C.r[ESI];
    switch (fn) {
    case 0x0401: {
        u8 b[128] = {1, 0};
        strcpy((char*)b + 2, "W98 DPMI");
        lwrite(ptr(ES, EDI), b, 128);
        C.w(EAX, 0x7d); C.w(ECX, 0); C.w(EDX, 0); return true;
    }
    case 0x0500: {
        u32 fr = avail(), tot = ext_total() >> 12;
        u32 v[12] = {fr, fr >> 12, fr >> 12, tot, fr >> 12, fr >> 12, tot, fr >> 12, 0, ~0u, ~0u, ~0u};
        lwrite(ptr(ES, EDI), v, 48); return true;
    }
    case 0x0502: {
        u32 h = pair(ESI, EDI); LBlk* b = find(h); if (!b) return false;
        release(*b); blks.erase(h); return true;
    }
    case 0x0503: {
        u32 h = pair(ESI, EDI); LBlk* b = find(h); if (!b) return false;
        C.r[ECX] = pair(EBX, ECX); C.r[EDX] = 1; resize(h, *b); C.r[EDX] = ed;
        if (C.fl & CF) { C.r[ECX] = ec; return true; }
        u32 nb = C.r[EBX]; C.r[EBX] = eb; C.r[ECX] = ec; C.r[ESI] = es;
        setpair(EBX, ECX, nb); return true;
    }
    case 0x0501: {
        u32 sz = pair(EBX, ECX), n = (u64(sz) + 4095) >> 12;
        if (!sz) { fail(0x8021); return true; }
        if (u64(n) * 4096 > avail()) { fail(0x8012); return true; }
        u32 a = range_find(n); if (!a) { fail(0x8012); return true; }
        for (u32 i = 0; i < n; i++) commit(a + i * 4096);
        cpu_tlb_flush();
        u32 h = new_handle(); blks[h] = {a, n, cl->id};
        setpair(EBX, ECX, a); setpair(ESI, EDI, h); return true;
    }
    case 0x0504: {
        if (!ec) { fail(0x8021); return true; }
        if (eb & 0xfff) { fail(0x8025); return true; }
        u32 n = (u64(ec) + 4095) >> 12;
        u32 a = eb ? (range_free(eb, n) ? eb : 0) : range_find(n);
        if (!a) { fail(0x8012); return true; }
        if ((ed & 1) && u64(n) * 4096 > avail()) { fail(0x8013); return true; }
        for (u32 i = 0; i < n; i++) { if (ed & 1) commit(a + i * 4096); else pte_addr(a + i * 4096, true); }
        cpu_tlb_flush();
        u32 h = new_handle(); blks[h] = {a, n, cl->id};
        C.r[EBX] = a; C.r[ESI] = h; return true;
    }
    case 0x0505: {
        LBlk* b = find(es); if (!b) { fail(0x8023); return true; }
        resize(es, *b); return true;
    }
    case 0x0506: case 0x0507: {
        LBlk* b = find(es); u32 buf = C.s[ES].base + ed;
        if (!b) { fail(0x8023); return true; }
        if (!span(b, eb, ec)) { fail(0x8025); return true; }
        for (u32 i = 0; i < ec; i++) {
            u32 a = b->base + ((eb >> 12) + i) * 4096, e = pte(a);
            if (fn == 0x0506) {
                l16w(buf + i * 2, !(e & 1) ? 0 : (e & MAPPED ? 2 : 1) | (e & 2 ? 8 : 0) | 0x10 | (e & 0x60));
                continue;
            }
            u16 v = l16(buf + i * 2); int t = v & 7;
            auto bad = [&](u16 c) { C.r[ECX] = i; fail(c); cpu_tlb_flush(); return true; };
            if (t == 0) { drop(a); continue; }
            if (t == 1) {
                if (!(e & 1) || (e & MAPPED)) { drop(a); if (!commit(a)) return bad(0x8013); e = pte(a); }
            } else if (t == 3) { if (!(e & 1)) return bad(0x8002); }
            else return bad(0x8021);
            e = (e & ~2u) | (v & 8 ? 2 : 0);
            if (v & 0x10) e = (e & ~0x60u) | (v & 0x60);
            pte_set(a, e);
        }
        if (fn == 0x0507) cpu_tlb_flush();
        return true;
    }
    case 0x0508: case 0x0509: {
        LBlk* b = find(es); if (!b) { fail(0x8023); return true; }
        if ((eb | ed) & 0xfff || !span(b, eb, ec)) { fail(0x8025); return true; }
        if (fn == 0x0509 && u64(ed) + u64(ec) * 4096 > 0x110000) { fail(0x8003); return true; }
        for (u32 i = 0; i < ec; i++) { u32 a = b->base + eb + i * 4096; drop(a); pte_set(a, (ed + i * 4096) | MAPPED | 7); }
        cpu_tlb_flush(); return true;
    }
    case 0x050a: {
        u32 h = pair(ESI, EDI);
        if (LBlk* b = find(h)) { setpair(ESI, EDI, b->pages * 4096); setpair(EBX, ECX, b->base); return true; }
        fail(0x8023); return true;
    }
    case 0x050b: {
        u32 fr = avail(), used = ext_total() - fr;
        u32 v[32] = {used, used, fr, used, fr, used, fr, used, fr, arena_end - 1, fr, 4096, 4096};
        lwrite(ptr(ES, EDI), v, 128); return true;
    }
    }
    return false;
}

}  // namespace dpmi
}  // namespace dos

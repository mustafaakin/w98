// KERNEL: global and local heaps, selectors, pointer checks.
#include "core16.h"
using namespace k16;

// ---------------- global heap ----------------
static constexpr u32 FREE_SPACE = 64 << 20;
static u16 caller_cs(const A16& a) { return r16(a.sp - 2); }

K16(15, GlobalAlloc, "wl") {
    if (!a[1] && !(a[0] & 2)) return 0;
    u16 owner = task.psp;
    if (a[0] & 0x2000) if (Mod16* m = mod_of(caller_cs(a))) owner = m->hmod;
    return galloc16(a[1], a[0], owner);
}
K16(16, GlobalReAlloc, "wlw") { return gmem_realloc(a[0], a[1], a[2]); }
K16(17, GlobalFree, "w") {
    if (!a[0]) return 0;
    GBlock* b = gblock(a[0]); if (!b) return a[0];
    if (b->kind >= 2) return 0;  // never pull a module's DGROUP or database away
    gmem_free(a[0]); return 0;
}
static u32 glock(const A16& a) {
    GBlock* b = gblock(a[0]);
    u16 s = b && !b->discarded ? b->sel : 0;
    if (s) b->locks++;
    setreg16(a.c, ECX, s);
    return mkseg(s, 0);
}
static u32 gunlock(u16 h) { GBlock* b = gblock(h); if (!b) return 0; if (b->locks > 0) b->locks--; return b->locks > 0; }
K16(18, GlobalLock, "w") { return glock(a); }
K16(19, GlobalUnlock, "w") { return gunlock(a[0]); }
K16(20, GlobalSize, "w") { return gmem_size(a[0]); }
static u32 ghandle(u16 h) { GBlock* b = gblock(h); return b ? mkseg(h | 1, b->sel) : 0; }
K16(21, GlobalHandle, "w") { return ghandle(a[0]); }
K16(159, GlobalHandleNoRIP, "w") { return ghandle(a[0]); }
K16(22, GlobalFlags, "w") {
    GBlock* b = gblock(a[0]); if (!b) return 0;
    return std::min(b->locks, 255) | (b->flags & 0x2100) | (b->discarded ? 0x4000 : 0);
}
K16(23, LockSegment, "w") { u16 h = a[0] == 0xffff ? ds_of(a) : a[0]; GBlock* b = gblock(h); if (!b) return 0; b->locks++; return h; }
K16(24, UnlockSegment, "w") { u16 h = a[0] == 0xffff ? ds_of(a) : a[0]; gunlock(h); GBlock* b = gblock(h); setreg16(a.c, ECX, b ? b->locks : 0); return 0; }
K16(25, GlobalCompact, "l") { return 16 << 20; }
K16(26, GlobalFreeAll, "w") { return 0; }
K16(111, GlobalWire, "w") { return glock(a); }
K16(112, GlobalUnWire, "w") { return !gunlock(a[0]); }
K16(163, GlobalLRUOldest, "w") { return a[0]; }
K16(164, GlobalLRUNewest, "w") { return a[0]; }
K16(169, GetFreeSpace, "w") { return FREE_SPACE; }
K16(191, GlobalPageLock, "w") { GBlock* b = gblock(a[0]); return b ? ++b->pagelocks : 0; }
K16(192, GlobalPageUnlock, "w") { GBlock* b = gblock(a[0]); if (b && b->pagelocks > 0) b->pagelocks--; return b ? b->pagelocks : 0; }
K16(230, GlobalSmartPageLock, "w") { return k16_GlobalPageLock(a); }
K16(231, GlobalSmartPageUnlock, "w") { return k16_GlobalPageUnlock(a); }
K16(197, GlobalFix, "w") { if (GBlock* b = gblock(a[0])) b->locks++; return 0; }
K16(198, GlobalUnfix, "w") { gunlock(a[0]); return 0; }
K16(316, GetFreeMemInfo, "") { return 0x40008000; }
K16(403, FarSetOwner, "ww") { if (GBlock* b = gblock(a[0])) b->owner = a[1]; return 0; }
K16(404, FarGetOwner, "w") { GBlock* b = gblock(a[0]); return b ? b->owner : 0; }
K16(365, GlobalChangeLockCount, "ww") { GBlock* b = gblock(a[0]); if (!b) return 0; b->locks = std::max(0, b->locks + s16(a[1])); return b->locks; }

// DOS memory below 1 MB
namespace k16 {
static std::map<u32, u32> dosused;
u32 dos_alloc(u32 size) {
    size = (std::max<u32>(size, 1) + 15) & ~15u;
    u32 at = 0x10000;
    for (auto& [b, n] : dosused) { if (at + size <= b) break; at = b + n; }
    if (at + size > 0x9f000) return 0;
    dosused[at] = size; memset(gptr(dosmem() + at), 0, size); return at;
}
u32 dos_avail() {
    u32 at = 0x10000, best = 0;
    for (auto& [b, n] : dosused) { best = std::max(best, b - at); at = b + n; }
    return std::max(best, 0x9f000 - at);
}
u32 dos_galloc(u32 size) {
    u32 at = dos_alloc(size); if (!at) return 0;
    u16 s = gwrap16(dosmem() + at, std::max<u32>(size, 1), task.psp);
    if (!s) { dosused.erase(at); return 0; }
    return mkseg(at >> 4, s);
}
bool dos_gfree(u16 s) {
    GBlock* b = gblock(s); if (!b || b->own) return false;
    if (!dosused.erase(lin_to_dos(b->base))) return false;
    gmem_free(s); return true;
}
}
K16(184, GlobalDOSAlloc, "l") { return dos_galloc(a[0]); }
K16(185, GlobalDOSFree, "w") { return dos_gfree(a[0]) ? 0 : a[0]; }

// ---------------- selectors ----------------
static u16 alias(u16 s, bool code) { u16 n = seg_clone(s); for (int i = 0; n && i < seg_count(n); i++) seg_get(n + 8 * i)->code = code; return n; }
K16(170, AllocCStoDSAlias, "w") { return alias(a[0], false); }
K16(171, AllocDStoCSAlias, "w") { return alias(a[0], true); }
K16(172, AllocAlias, "w") { return alias(a[0], false); }
K16(175, AllocSelector, "w") { return a[0] ? seg_clone(a[0]) : seg_alloc_n(1); }
K16(206, AllocSelectorArray, "w") { return seg_alloc_n(a[0]); }
K16(176, FreeSelector, "w") {
    if (!seg_get(a[0])) return a[0];
    for (int i : {S_ES, S_DS, S_FS, S_GS}) if ((a.c->s[i] | 1) == (a[0] | 1)) a.c->s[i] = 0;
    if (GBlock* b = gblock(a[0]); b && b->sel == (a[0] | 1)) return 0;
    seg_free_one(a[0]); return 0;
}
K16(177, PrestoChangoSelector, "ww") {
    Seg16 *s = seg_get(a[0]), *d = seg_get(a[1]);
    if (s && d) { *d = *s; d->code = !s->code; }
    return a[1];
}
K16(180, LongPtrAdd, "ll") { if (Seg16* s = seg_get(a[0] >> 16)) s->base += a[1]; return 0; }
K16(186, GetSelectorBase, "w") { Seg16* s = seg_get(a[0]); return s ? lin_to_dos(s->base) : 0; }
K16(187, SetSelectorBase, "wl") { Seg16* s = seg_get(a[0]); if (!s) return 0; s->base = dos_to_lin(a[1]); return a[0]; }
K16(188, GetSelectorLimit, "w") { Seg16* s = seg_get(a[0]); return s ? s->limit : 0; }
K16(189, SetSelectorLimit, "wl") { Seg16* s = seg_get(a[0]); if (!s) return 0; s->limit = a[1] > 0xfffff ? a[1] | 0xfff : a[1]; return a[0]; }
K16(196, SelectorAccessRights, "www") {
    Seg16* s = seg_get(a[0]); if (!s) return 0;
    if (!a[1]) return (s->code ? 0xfb : 0xf3) | (s->big ? 0x4000 : 0) | (s->limit > 0xfffff ? 0x8000 : 0);
    s->code = a[2] & 8; s->big = a[2] & 0x4000; return 0;
}
K16(345, IsSharedSelector, "w") { Mod16* m = mod_of(a[0]); return m && m->lib(); }

static u32 badptr(u32 p, u32 n) {
    if (!n) return 0;
    Seg16* s = seg_get(p >> 16);
    return !s || u64(p & 0xffff) + n - 1 > s->limit;
}
K16(334, IsBadReadPtr, "Sw") { return badptr(a[0], a[1]); }
K16(335, IsBadWritePtr, "Sw") { return badptr(a[0], a[1]); }
K16(346, IsBadHugeReadPtr, "Sl") { return badptr(a[0], a[1]); }
K16(347, IsBadHugeWritePtr, "Sl") { return badptr(a[0], a[1]); }
K16(336, IsBadCodePtr, "S") { return badptr(a[0], 1); }
K16(337, IsBadStringPtr, "Sw") {
    if (badptr(a[0], 1)) return 1;
    Seg16* s = seg_get(a[0] >> 16); u32 o = a[0] & 0xffff;
    for (u32 i = 0; i < a[1]; i++) { if (o + i > s->limit) return 1; if (!r8(s->base + o + i)) break; }
    return 0;
}
K16(348, hmemcpy, "ppl") { if (a[0] && a[1] && s32(a[2]) > 0) memmove(gptr(a[0]), gptr(a[1]), a[2]); return 0; }
K16(357, MapSL, "S") { return a[0] >> 16 ? lin16(a[0]) : a[0]; }
K16(358, MapLS, "l") { return mapls16(a[0]); }
K16(359, UnMapLS, "S") { unmapls16(a[0]); return 0; }

// ---------------- local heap ----------------
// Bookkeeping lives on the host; the guest-visible conventions are kept: fixed blocks are
// 4-aligned, moveable handles sit at 4n+2 and hold the block address, DS:[6] -> heap info.
namespace {
struct LBlk { u16 size, flags; u16 addr; int locks; bool mov; };
struct LHeap {
    u16 sel; u32 start, end, info;
    bool grow;
    std::map<u32, u32> used;   // offset -> length
    std::map<u16, LBlk> h;
    u32 base() { return lin16(mkseg(sel, 0)); }
};
std::map<u16, LHeap> heaps;
u32 al4(u32 n) { return (n + 3) & ~3u; }
LHeap* heap(u16 sel) { auto i = heaps.find(sel | 1); return i == heaps.end() ? nullptr : &i->second; }

u32 lraw(LHeap& H, u32 n) {
    n = al4(std::max<u32>(n, 4));
    for (int pass = 0; pass < 2; pass++) {
        u32 at = H.start;
        for (auto& [o, l] : H.used) {
            if (o >= at + n) break;
            at = o + l;
        }
        if (at + n <= H.end) { H.used[at] = n; return at; }
        if (!H.grow || H.end >= 0xfff0) break;
        u32 want = std::min<u32>(std::max(at, H.end) + n + 0x400, 0xfff0);
        if (gmem_size(H.sel) < want && gmem_realloc(H.sel, want, 2) != H.sel) break;
        H.end = want;
    }
    return 0;
}
u32 lgap(LHeap& H, bool largest) {
    u32 at = H.start, best = 0, tot = 0;
    for (auto& [o, l] : H.used) { u32 g = o - at; tot += g; best = std::max(best, g); at = o + l; }
    u32 end = H.grow ? 0xfff0 : H.end, g = end > at ? end - at : 0;
    return largest ? std::max(best, g) : tot + g;
}
u16 lalloc(LHeap& H, u16 fl, u32 n) {
    n = al4(n);
    if (fl & 2) {
        u32 e = lraw(H, 8); if (!e) return 0;
        u32 b = n ? lraw(H, n) : 0;
        if (n && !b) { H.used.erase(e); return 0; }
        u16 h = e + 2;
        w16(H.base() + h, b); w8(H.base() + h + 2, b ? (fl >> 8) & 0xf : 0x40); w8(H.base() + h + 3, 0);
        if (b) memset(gptr(H.base() + b), 0, n);
        H.h[h] = {u16(n), fl, u16(b), 0, true};
        return h;
    }
    if (!n) return 0;
    u32 b = lraw(H, n); if (!b) return 0;
    memset(gptr(H.base() + b), 0, n);
    H.h[b] = {u16(n), fl, u16(b), 0, false};
    return b;
}
bool lresize(LHeap& H, LBlk& B, u32 n) {
    n = al4(n);
    if (B.addr) {
        auto it = H.used.find(B.addr); auto nx = std::next(it);
        u32 lim = nx == H.used.end() ? H.end : nx->first;
        if (nx == H.used.end() && B.addr + n > lim && H.grow && B.addr + n <= 0xfff0) {
            u32 want = std::min<u32>(B.addr + n + 0x400, 0xfff0);
            if (gmem_size(H.sel) >= want || gmem_realloc(H.sel, want, 2) == H.sel) lim = H.end = want;
        }
        if (B.addr + n <= lim) {
            if (n > B.size) memset(gptr(H.base() + B.addr + B.size), 0, n - B.size);
            it->second = std::max<u32>(n, 4); B.size = n; return true;
        }
    }
    return false;
}
}  // namespace

namespace k16 {
bool local_init(u16 sel, u16 start, u16 end) {
    GBlock* b = gblock(sel); if (!b) return false;
    u32 s = start, e = end;
    if (!s) { u32 top = std::min<u32>(b->size, 0xfffe); s = top > e ? top - e : 0x10; e = top; }
    s = al4(std::max<u32>(s, 0x10)); e = std::min<u32>(e, 0xfff0) & ~3u;
    if (e < s + 0x60) e = std::min<u32>(s + 0x100, 0xfff0);
    if (e > b->size) gmem_realloc(b->sel, e, 2);
    LHeap H{}; H.sel = b->sel; H.info = s + 4; H.start = al4(s + 0x30); H.end = e;
    H.grow = e + 0x40 >= b->size || b->kind == 2;
    u32 base = b->base, i = base + H.info;
    memset(gptr(i), 0, 0x2a);
    w16(i + 4, 4); w16(i + 6, s); w16(i + 0xa, e); w16(i + 0x18, 0x20); w16(i + 0x24, 0x200); w16(i + 0x26, e - s); w16(i + 0x28, 0x484c);
    w16(base + 6, H.info);
    heaps[b->sel] = H;
    return true;
}
void local_drop(u16 sel) { heaps.erase(sel | 1); }
u16 local_free_space(u16 sel) { LHeap* H = heap(sel); return H ? lgap(*H, false) : 0; }
u16 local_heap_size(u16 sel) { LHeap* H = heap(sel); return H ? H->end - H->info : 0; }
}

K16(4, LocalInit, "www") { return local_init(a[0] ? a[0] : ds_of(a), a[1], a[2]); }
K16(5, LocalAlloc, "ww") {
    LHeap* H = heap(ds_of(a));
    if (!H) { ONCE("win16: LocalAlloc without a heap in %04x", ds_of(a)); return 0; }
    return lalloc(*H, a[0], a[1]);
}
static LBlk* lblk(const A16& a, LHeap*& H) {
    H = heap(ds_of(a)); if (!H) return nullptr;
    auto i = H->h.find(a[0]); return i == H->h.end() ? nullptr : &i->second;
}
K16(6, LocalReAlloc, "www") {
    LHeap* H; LBlk* B = lblk(a, H); if (!B) return 0;
    u16 h = a[0], fl = a[2]; u32 n = al4(a[1]);
    if (fl & 0x80) { B->flags = (B->flags & ~0xf00) | (fl & 0xf00); return h; }
    if (!n) {
        if (!(fl & 2)) return 0;
        if (B->addr) H->used.erase(B->addr);
        if (B->mov) { B->addr = 0; B->size = 0; w16(H->base() + h, 0); return h; }
        H->h.erase(h); return 0;
    }
    if (lresize(*H, *B, n)) return h;
    if (!B->mov && !(fl & 2)) { ONCE("win16: LocalReAlloc cannot grow a fixed block in place"); return 0; }
    u32 nb = lraw(*H, n); if (!nb) return 0;
    u32 base = H->base();
    memset(gptr(base + nb), 0, n);
    if (B->addr) { memcpy(gptr(base + nb), gptr(base + B->addr), std::min<u32>(n, B->size)); H->used.erase(B->addr); }
    B->addr = nb; B->size = n;
    if (B->mov) { w16(base + h, nb); return h; }
    LBlk c = *B; H->h.erase(h); H->h[nb] = c; return nb;
}
K16(7, LocalFree, "w") {
    if (!a[0]) return 0;
    LHeap* H; LBlk* B = lblk(a, H); if (!B) return a[0];
    if (B->addr) H->used.erase(B->addr);
    if (B->mov) H->used.erase(a[0] - 2);
    H->h.erase(a[0]); return 0;
}
K16(8, LocalLock, "w") {
    LHeap* H; LBlk* B = lblk(a, H);
    if (!B) return mkseg(ds_of(a), a[0]);
    if (B->mov) { B->locks++; w8(H->base() + a[0] + 3, B->locks); }
    return mkseg(ds_of(a), B->addr);
}
K16(9, LocalUnlock, "w") {
    LHeap* H; LBlk* B = lblk(a, H); if (!B || !B->mov) return 0;
    if (B->locks > 0) B->locks--;
    w8(H->base() + a[0] + 3, B->locks); return B->locks > 0;
}
K16(10, LocalSize, "w") { LHeap* H; LBlk* B = lblk(a, H); return B ? B->size : 0; }
K16(11, LocalHandle, "w") {
    LHeap* H = heap(ds_of(a)); if (!H) return 0;
    for (auto& [h, B] : H->h) if (B.addr == a[0]) return h;
    return 0;
}
K16(12, LocalFlags, "w") { LHeap* H; LBlk* B = lblk(a, H); return B ? (B->locks & 0xff) | (B->flags & 0xf00) | (B->addr ? 0 : 0x4000) : 0; }
K16(13, LocalCompact, "w") { LHeap* H = heap(ds_of(a)); return H ? lgap(*H, true) : 0; }
K16(14, LocalNotify, "l") { LHeap* H = heap(ds_of(a)); if (!H) return 0; u32 p = H->base() + H->info + 0x1e, o = r32(p); w32(p, a[0]); return o; }
K16(121, LocalShrink, "ww") { return local_heap_size(a[0] ? a[0] : ds_of(a)); }
K16(161, LocalCountFree, "") { return local_free_space(ds_of(a)); }
K16(162, LocalHeapSize, "") { return local_heap_size(ds_of(a)); }
K16(310, LocalHandleDelta, "w") { return 0x20; }
K16(138, GetHeapSpaces, "w") {
    Mod16* m = mod_of(a[0]); u16 s = m ? m->hinst : a[0];
    if (!heap(s)) return 0xf000f000;
    return u32(local_heap_size(s)) << 16 | std::min(local_free_space(s), local_heap_size(s));
}

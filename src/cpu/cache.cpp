// Block cache and self-modifying-code tracking shared by both backends.
#include "internal.h"
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace x86 {

u8 smc_map[1u << SMC_BITS];
u32 smc_gen = 0;
void (*cache_on_kill)(CBlock*) = nullptr;

namespace {
constexpr u32 HBITS = 16;
CBlock* htab[1u << HBITS];
inline u32 hidx(u32 a) { return (a * 0x9E3779B1u) >> (32 - HBITS); }

struct Page {
    std::vector<CBlock*> blocks;
    u32 heat = 0;
    bool marked = false;
};
std::unordered_map<u32, Page>& pages() { static std::unordered_map<u32, Page> m; return m; }
// Refcounts so that hash collisions don't unmark live granules.
std::vector<u32>& refs() { static std::vector<u32> v(1u << SMC_BITS); return v; }

void mark(CBlock* b, int d) {
    u32 g0 = (b->start - 16) >> SMC_SHIFT, g1 = (b->end - 1) >> SMC_SHIFT;
    auto& r = refs();
    for (u32 g = g0; g <= g1; g++) {
        u32 i = g & SMC_MASK;
        r[i] += d;
        smc_map[i] = r[i] != 0;
    }
}
}

void cache_add(CBlock* b) {
    b->dead = false;
    u32 h = hidx(b->start);
    b->hnext = htab[h];
    htab[h] = b;
    for (u32 pg = b->start >> 12; pg <= (b->end - 1) >> 12; pg++) pages()[pg].blocks.push_back(b);
    mark(b, 1);
}

CBlock* cache_find(u32 eip) {
    for (CBlock* b = htab[hidx(eip)]; b; b = b->hnext) if (b->start == eip) return b;
    return nullptr;
}

void cache_kill(CBlock* b) {
    if (b->dead) return;
    b->dead = true;
    smc_gen++;
    CBlock** pp = &htab[hidx(b->start)];
    while (*pp && *pp != b) pp = &(*pp)->hnext;
    if (*pp) *pp = b->hnext;
    for (u32 pg = b->start >> 12; pg <= (b->end - 1) >> 12; pg++) {
        auto& v = pages()[pg].blocks;
        auto it = std::find(v.begin(), v.end(), b);
        if (it != v.end()) { *it = v.back(); v.pop_back(); }
    }
    mark(b, -1);
    if (cache_on_kill) cache_on_kill(b);
}

static bool kill_range(u32 addr, u32 len, bool heat) {
    if (!len) return false;
    u64 end = (u64)addr + len;
    if (end > (1ull << 32)) end = 1ull << 32;
    auto& pm = pages();
    bool any = false;
    auto visit = [&](Page& p) {
        for (size_t i = 0; i < p.blocks.size();) {
            CBlock* b = p.blocks[i];
            if (b->start < end && addr < b->end) {
                cache_kill(b);
                any = true;
                if (heat) p.heat++;
            } else i++;
        }
    };
    u32 p0 = addr >> 12, p1 = (u32)((end - 1) >> 12);
    if (p1 - p0 > pm.size()) {
        for (auto& kv : pm) if (kv.first >= p0 && kv.first <= p1) visit(kv.second);
    } else {
        for (u32 pg = p0; pg <= p1; pg++) {
            auto it = pm.find(pg);
            if (it != pm.end()) visit(it->second);
        }
    }
    return any;
}

bool smc_write(u32 addr, u32 len) {
    if (len > 16) {
        bool hit = false;
        u64 g0 = addr >> SMC_SHIFT, g1 = ((u64)addr + len - 1) >> SMC_SHIFT;
        if (g1 - g0 > SMC_MASK) hit = true;
        else for (u64 g = g0; g <= g1; g++) if (smc_map[g & SMC_MASK]) { hit = true; break; }
        if (!hit) return false;
    }
    return kill_range(addr, len, true);
}

void cache_invalidate(u32 addr, u32 len) { kill_range(addr, len, false); }

u32 cache_heat(u32 eip) {
    auto it = pages().find(eip >> 12);
    return it == pages().end() ? 0 : it->second.heat;
}

void cache_clear() {
    memset(htab, 0, sizeof htab);
    memset(smc_map, 0, sizeof smc_map);
    std::fill(refs().begin(), refs().end(), 0);
    pages().clear();
    smc_gen++;
}

}  // namespace x86

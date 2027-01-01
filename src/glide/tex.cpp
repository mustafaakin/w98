// Emulated TMU memory and decoded texture cache.
#include "glide.h"
#include <unordered_map>

namespace gl {

// Voodoo texture memory footprint per level (8-bit texels), indexed by aspect class.
static const u32 kHwSize[4][9] = {
    {0x2000, 0x800, 0x200, 0x80, 0x20, 0x10, 8, 4, 4},
    {0x4000, 0x1000, 0x400, 0x100, 0x40, 0x10, 8, 4, 4},
    {0x8000, 0x2000, 0x800, 0x200, 0x80, 0x20, 8, 4, 4},
    {0x10000, 0x4000, 0x1000, 0x400, 0x100, 0x40, 0x10, 4, 4},
};
static int aclass(int a) { return a > 3 ? 6 - a : a; }
static bool has_level(int lod, u32 eo) { return eo & (lod & 1 ? 2 : 1); }
static int bpp(int fmt) { return fmt >= 8 ? 2 : 1; }

bool tex_valid(int sm, int lg, int asp, int fmt) {
    return lg >= 0 && lg <= 8 && sm >= lg && sm <= 8 && asp >= 0 && asp <= 6 && fmt >= 0 && fmt <= 15;
}
void tex_dims(int lod, int asp, int& w, int& h) {
    w = h = 256 >> lod;
    if (asp < 3) h = std::max(1, h >> (3 - asp));
    else if (asp > 3) w = std::max(1, w >> (asp - 3));
}
u32 tex_host_size(int lod, int asp, int fmt) {
    int w, h; tex_dims(lod, asp, w, h);
    return w * h * bpp(fmt);
}
u32 tex_mem_required(int sm, int lg, int asp, int fmt, u32 eo) {
    if (!tex_valid(sm, lg, asp, fmt)) return 0;
    u32 n = 0;
    for (int l = lg; l <= sm; l++) if (has_level(l, eo)) n += kHwSize[aclass(asp)][l];
    return (n * bpp(fmt) + 7) & ~7u;
}
static u32 level_ofs(int lod, int asp, int fmt, u32 eo) {
    u32 n = 0;
    for (int l = (eo == 3 ? 0 : (lod & 1)); l < lod; l += eo == 3 ? 1 : 2) n += kHwSize[aclass(asp)][l];
    return n * bpp(fmt);
}
u32 tex_base(u32 start, int lg, int asp, int fmt, u32 eo) {
    if (eo != 3 && !has_level(lg, eo)) lg++;
    return start - level_ofs(lg, asp, fmt, eo);
}
static u32 level_addr(u32 start, int lod, int lg, int asp, int fmt, u32 eo) {
    return tex_base(start, lg, asp, fmt, eo) + level_ofs(lod, asp, fmt, eo);
}

// ---- storage ----
constexpr u32 PAGE = 4096, NPAGES = TEXMEM / PAGE;
constexpr u32 SLACK = 0x40000;
struct Variant { u64 hash; void* tex; u64 used; };
struct Entry {
    u32 lo = 0, hi = 0, gen = 0;
    u64 used[4] = {};
    u64 palhash = 0;
    u32 palgen = 0;
    std::vector<Variant> var;
    u64 last = 0;
};
static struct {
    std::vector<u8> mem[NTMU];
    u32 pgen[NTMU][NPAGES];
    u32 gen = 1;
    u32 pal[256], ncc[2][256];
    u32 palgen = 1;
    std::unordered_map<u64, Entry> cache;
    size_t ntex = 0;
    u64 tick = 0;
} T;

static void drop(Entry& e) {
    for (auto& v : e.var) r_tex_free(v.tex);
    T.ntex -= e.var.size();
    e.var.clear();
}
void tex_reset() {
    for (auto& [k, e] : T.cache) drop(e);
    T.cache.clear();
    T.ntex = 0;
    for (auto& m : T.mem) m.assign(TEXMEM + SLACK, 0);
    memset(T.pgen, 0, sizeof T.pgen);
    for (int i = 0; i < 256; i++) T.pal[i] = T.ncc[0][i] = T.ncc[1][i] = 0xff000000 | i * 0x010101;
    T.palgen++;
}

void tex_download_level(int tmu, u32 start, int lod, int lg, int asp, int fmt, u32 eo, const u8* data, int r0, int r1) {
    if (tmu < 0 || tmu >= NTMU || !tex_valid(lod, lg, asp, fmt) || !(eo &= 3) || !has_level(lod, eo)) return;
    if (T.mem[tmu].empty()) tex_reset();
    int w, h; tex_dims(lod, asp, w, h);
    r0 = std::max(r0, 0); r1 = std::min(r1, h - 1);
    if (r0 > r1) return;
    u32 row = w * bpp(fmt), n = row * (r1 - r0 + 1);
    u32 a = level_addr(start, lod, lg, asp, fmt, eo) + r0 * row;
    if (a >= TEXMEM) return;
    u8* d = T.mem[tmu].data() + a;
    if (!memcmp(d, data, n)) return;
    memcpy(d, data, n);
    T.gen++;
    for (u32 p = a / PAGE; p <= std::min(a + n - 1, TEXMEM - 1) / PAGE; p++) T.pgen[tmu][p] = T.gen;
}
void tex_download(int tmu, u32 start, u32 eo, const GrTexInfo& i, const u8* data) {
    if (!tex_valid(i.small_lod, i.large_lod, i.aspect, i.format)) return;
    for (int l = i.large_lod; l <= i.small_lod; l++) {
        tex_download_level(tmu, start, l, i.large_lod, i.aspect, i.format, eo, data, 0, 255);
        data += tex_host_size(l, i.aspect, i.format);
    }
}

template <class X> static X ld(const u8* p) { X v; memcpy(&v, p, sizeof v); return v; }

void tex_table(int type, const u8* d, int s, int e) {
    if (T.mem[0].empty()) tex_reset();
    if (type == 2 || type == 3) {
        bool ch = false;
        for (int i = std::max(s, 0); i <= std::min(e, 255); i++) {
            u32 c = ld<u32>(d + 4 * i) | (type == 2 ? 0xff000000 : 0);
            if (T.pal[i] != c) { T.pal[i] = c; ch = true; }
        }
        if (ch) T.palgen++;
        return;
    }
    if (type != 0 && type != 1) return;
    int Y[16], I[4][3], Q[4][3];
    u32 pk[12];
    memcpy(pk, d + 64, 48);
    bool packed = false;
    for (u32 v : pk) packed |= v != 0;
    auto sx9 = [](u32 v) { v &= 0x1ff; return int(v ^ 0x100) - 0x100; };
    for (int i = 0; i < 16; i++) Y[i] = packed ? (pk[i / 4] >> (8 * (i & 3)) & 255) : d[i];
    for (int i = 0; i < 4; i++)
        for (int c = 0; c < 3; c++) {
            I[i][c] = packed ? sx9(pk[4 + i] >> (18 - 9 * c)) : sx9(ld<u16>(d + 16 + 2 * (i * 3 + c)));
            Q[i][c] = packed ? sx9(pk[8 + i] >> (18 - 9 * c)) : sx9(ld<u16>(d + 40 + 2 * (i * 3 + c)));
        }
    bool ch = false;
    for (int t = 0; t < 256; t++) {
        u32 o = 0xff000000;
        for (int c = 0; c < 3; c++)
            o |= u32(std::clamp(Y[t >> 4] + I[t >> 2 & 3][c] + Q[t & 3][c], 0, 255)) << (16 - 8 * c);
        if (T.ncc[type][t] != o) { T.ncc[type][t] = o; ch = true; }
    }
    if (ch) T.palgen++;
}

static inline u32 argb(u32 a, u32 r, u32 g, u32 b) { return a << 24 | r << 16 | g << 8 | b; }
static inline u32 x5(u32 v) { return v << 3 | v >> 2; }
static inline u32 x6(u32 v) { return v << 2 | v >> 4; }
static inline u32 c332(u32 v, u32 a) {
    u32 r = v >> 5, g = v >> 2 & 7, b = v & 3;
    return argb(a, r << 5 | r << 2 | r >> 1, g << 5 | g << 2 | g >> 1, b * 85);
}

static void decode(int fmt, const u8* s, u32* d, int n, const u32* tab) {
    if (fmt < 8) {
        for (int i = 0; i < n; i++) {
            u32 v = s[i];
            switch (fmt) {
            case TF_332: d[i] = c332(v, 255); break;
            case TF_YIQ: case TF_P8: d[i] = tab[v]; break;
            case TF_A8: d[i] = v * 0x01010101; break;
            case TF_I8: d[i] = 0xff000000 | v * 0x010101; break;
            case TF_AI44: d[i] = (v >> 4) * 17 << 24 | (v & 15) * 17 * 0x010101; break;
            default: d[i] = 0xff000000 | v * 0x010101;
            }
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        u32 v = s[2 * i] | s[2 * i + 1] << 8;
        switch (fmt) {
        case TF_8332: d[i] = c332(v & 255, v >> 8); break;
        case TF_AYIQ: case TF_AP88: d[i] = (tab[v & 255] & 0xffffff) | (v >> 8) << 24; break;
        case TF_565: d[i] = argb(255, x5(v >> 11), x6(v >> 5 & 63), x5(v & 31)); break;
        case TF_1555: d[i] = argb(v >> 15 ? 255 : 0, x5(v >> 10 & 31), x5(v >> 5 & 31), x5(v & 31)); break;
        case TF_4444: d[i] = argb((v >> 12) * 17, (v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17); break;
        case TF_AI88: d[i] = (v >> 8) << 24 | (v & 255) * 0x010101; break;
        default: d[i] = 0xff000000 | (v & 255) * 0x010101;
        }
    }
}

static void evict() {
    std::vector<std::pair<u64, u64>> v;
    for (auto& [k, e] : T.cache) v.push_back({e.last, k});
    std::sort(v.begin(), v.end());
    for (size_t i = 0; i < v.size() / 2; i++) {
        drop(T.cache[v[i].second]);
        T.cache.erase(v[i].second);
    }
}

void* tex_get(int tmu, const TmuState& t) {
    const GrTexInfo& i = t.info;
    if (!t.valid || T.mem[tmu].empty()) return nullptr;
    int fmt = i.format, lg = i.large_lod, sm = i.small_lod, asp = i.aspect;
    u32 eo = t.evenodd;
    bool isncc = fmt == TF_YIQ || fmt == TF_AYIQ, ispal = fmt == TF_P8 || fmt == TF_AP88;
    const u32* tab = isncc ? T.ncc[t.ncc & 1] : T.pal;
    u64 key = u64(t.addr) | u64(lg) << 24 | u64(sm) << 28 | u64(asp) << 32 | u64(fmt) << 36 | u64(eo) << 40 |
              u64(tmu) << 42 | u64(isncc ? t.ncc & 1 : 0) << 44;
    auto addr = [&](int l) { return std::min(level_addr(t.addr, l, lg, asp, fmt, eo), TEXMEM); };
    auto it = T.cache.find(key);
    if (it == T.cache.end()) {
        if (T.ntex > 6000 || T.cache.size() > 8000) evict();
        it = T.cache.emplace(key, Entry{}).first;
        Entry& e = it->second;
        e.lo = TEXMEM; e.hi = 0;
        for (int l = lg; l <= sm; l++) if (has_level(l, eo)) {
            e.lo = std::min(e.lo, addr(l));
            e.hi = std::max(e.hi, std::min(addr(l) + tex_host_size(l, asp, fmt), TEXMEM));
        }
        if (e.lo >= e.hi) e.lo = e.hi = 0;
    }
    Entry& e = it->second;
    e.last = ++T.tick;
    const u8* mem = T.mem[tmu].data();
    if (e.gen != T.gen) {
        bool stale = e.gen == 0;
        if (!stale && e.hi > e.lo)
            for (u32 p = e.lo / PAGE; p <= (e.hi - 1) / PAGE; p++) if (T.pgen[tmu][p] > e.gen) { stale = true; break; }
        e.gen = T.gen;
        if (stale) {
            drop(e);
            e.palgen = 0;
            if (ispal || isncc) {
                memset(e.used, 0, sizeof e.used);
                int st = bpp(fmt);
                for (int l = lg; l <= sm; l++) if (has_level(l, eo)) {
                    const u8* s = mem + addr(l);
                    for (u32 k = 0, n = tex_host_size(l, asp, fmt); k < n; k += st) e.used[s[k] >> 6] |= 1ull << (s[k] & 63);
                }
            }
        }
    }
    u64 hash = 0;
    if (ispal || isncc) {
        if (e.palgen != T.palgen) {
            u64 h = 0xcbf29ce484222325ull;
            for (int w = 0; w < 4; w++)
                for (u64 m = e.used[w]; m; m &= m - 1) {
                    h = (h ^ tab[w * 64 + __builtin_ctzll(m)]) * 0x100000001b3ull;
                    h ^= h >> 29;
                }
            e.palhash = h; e.palgen = T.palgen;
        }
        hash = e.palhash;
    }
    if (t.tkey_on) hash = (hash ^ (u64(t.tkey0) << 32 | t.tkey1 | 1ull << 63)) * 0x9e3779b97f4a7c15ull;
    for (auto& v : e.var) if (v.hash == hash) { v.used = T.tick; return v.tex; }

    static std::vector<u32> buf[9];
    const u32* lv[9];
    int n = sm - lg + 1;
    for (int l = lg; l <= sm; l++) {
        int w, h; tex_dims(l, asp, w, h);
        buf[l].resize(w * h);
        if (has_level(l, eo)) decode(fmt, mem + addr(l), buf[l].data(), w * h, tab);
        if (t.tkey_on && has_level(l, eo))
            for (u32& c : buf[l]) {
                bool in = true;
                for (int sh = 0; sh < 24; sh += 8) { u32 v = c >> sh & 255; in &= v >= (t.tkey0 >> sh & 255) && v <= (t.tkey1 >> sh & 255); }
                if (in) c = 0;
            }
    }
    if (eo != 3) {  // fill absent levels from the nearest present one
        for (int l = lg; l <= sm; l++) {
            if (has_level(l, eo)) continue;
            int src = l > lg ? l - 1 : l + 1;
            int w, h, sw, sh; tex_dims(l, asp, w, h);
            if (src > sm) { std::fill(buf[l].begin(), buf[l].end(), 0u); continue; }
            tex_dims(src, asp, sw, sh);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) buf[l][y * w + x] = buf[src][(y * sh / h) * sw + x * sw / w];
        }
    }
    for (int l = 0; l < n; l++) lv[l] = buf[lg + l].data();
    int w, h; tex_dims(lg, asp, w, h);
    void* tex = r_tex(w, h, n, lv);
    if (e.var.size() >= 8) {
        auto m = std::min_element(e.var.begin(), e.var.end(), [](auto& a, auto& b) { return a.used < b.used; });
        r_tex_free(m->tex); e.var.erase(m); T.ntex--;
    }
    e.var.push_back({hash, tex, T.tick});
    T.ntex++;
    return tex;
}

}  // namespace gl

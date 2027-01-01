// Linear frame buffer access. Locks expose a native-resolution shadow in guest memory;
// only pixels the guest changed are composited over the high-resolution scene.
#include "glide.h"
#include "host/gstat.h"

namespace gl {

struct Cache { std::vector<u32> c; std::vector<u16> z; bool valid = false; u64 ver = 0; };
struct Lock {
    bool on = false, shared = false, pipe = false, flip = false;
    u32 buf = 0, mode = 0, mem = 0, cap = 0;
    int t = 0, bpp = 2, stride = 0;
    std::vector<u8> pre;
    u64 pre_ver = 0;  // cache version `pre` mirrors, 0 if unknown
};
static struct {
    Cache cache[3];
    Lock lk[2];
    int pitch = 1024;
    // pending region writes
    std::vector<u32> pend;
    int pt = -1, x0, y0, x1, y1;
    bool pdepth = false, ppipe = false;
    std::vector<u32> tmp;
    u64 ver = 0;
} L;

static inline u32 x5(u32 v) { return v << 3 | v >> 2; }
static inline u32 x6(u32 v) { return v << 2 | v >> 4; }
static inline u16 to565(u32 c) { return (c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 0x1f); }
static inline u16 to555(u32 c) { return (c >> 9 & 0x7c00) | (c >> 6 & 0x3e0) | (c >> 3 & 0x1f); }

static int mode_bpp(u32 m) {
    switch (m) {
    case LM_565: case LM_555: case LM_1555: case LM_ZA16: return 2;
    case LM_888: case LM_8888: case LM_565D: case LM_555D: case LM_1555D: return 4;
    }
    return 0;
}
static bool has_depth(u32 m) { return m >= LM_565D && m <= LM_ZA16; }

static u32 lanes(u32 c, bool back) {
    u32 f = G.s.lfb_fmt;
    if (back && f == 2) return c << 8 | c >> 24;
    return swizzle(c, f);
}
static u32 dec16(u32 m, u32 v) {
    u32 r, g, b, a = G.s.lfb_alpha;
    if (m == LM_565 || m == LM_565D) { r = x5(v >> 11 & 31); g = x6(v >> 5 & 63); b = x5(v & 31); }
    else {
        r = x5(v >> 10 & 31); g = x5(v >> 5 & 31); b = x5(v & 31);
        if (m == LM_1555 || m == LM_1555D) a = v & 0x8000 ? 255 : 0;
    }
    if (G.s.lfb_fmt == 1 || G.s.lfb_fmt == 3) std::swap(r, b);
    return a << 24 | r << 16 | g << 8 | b;
}
static u32 decode(u32 m, u32 v, u32& z) {
    z = G.s.lfb_depth;
    switch (m) {
    case LM_888: return (lanes(v, false) & 0xffffff) | u32(G.s.lfb_alpha) << 24;
    case LM_8888: return lanes(v, false);
    case LM_ZA16: z = v & 0xffff; return 0;
    case LM_565D: case LM_555D: case LM_1555D: z = v >> 16; return dec16(m, v & 0xffff);
    }
    return dec16(m, v);
}
static u32 encode(u32 m, u32 c, u32 z) {
    if (m == LM_888 || m == LM_8888) return lanes(c, true);
    if (m == LM_ZA16) return z;
    if (G.s.lfb_fmt == 1 || G.s.lfb_fmt == 3) c = swizzle(c, 1);
    u32 v = (m == LM_565 || m == LM_565D) ? to565(c) : to555(c);
    if ((m == LM_1555 || m == LM_1555D) && c >> 31) v |= 0x8000;
    return has_depth(m) ? v | z << 16 : v;
}

static int target_of(u32 buf) {
    switch (buf) {
    case BUF_FRONT: return phys(BUF_FRONT);
    case BUF_BACK: case 5: return phys(BUF_BACK);
    case BUF_AUX: case 3: case 4: return 2;
    }
    return -1;
}

static void flush_pending() {
    if (L.pt < 0) return;
    int w = L.x1 - L.x0, h = L.y1 - L.y0;
    L.tmp.resize(size_t(w) * h * 2);
    for (int y = 0; y < h; y++) {
        u32* s = &L.pend[(size_t(L.y0 + y) * G.w + L.x0) * 2];
        memcpy(&L.tmp[size_t(y) * w * 2], s, w * 8);
        memset(s, 0, w * 8);
    }
    lfb_draw(L.pt, L.x0, L.y0, w, h, L.tmp.data(), L.ppipe, L.pdepth, false);
    if (L.ppipe) L.cache[2].valid = false;
    if (L.pt < 2 && L.pdepth) L.cache[2].valid = false;
    L.pt = -1;
}

static Cache& get(int t) {
    Cache& c = L.cache[t];
    if (!c.valid) {
        flush_pending();
        if (t == 2) { c.z.resize(G.w * G.h); r_read_depth(c.z.data()); }
        else { c.c.resize(G.w * G.h); r_read(t, c.c.data()); }
        c.valid = true;
        c.ver = ++L.ver;
    }
    return c;
}
static u16 read16(int t, int i) { return t == 2 ? L.cache[t].z[i] : to565(L.cache[t].c[i]); }

void lfb_open() {
    L.pitch = G.w > 1024 ? 2048 : 1024;
    for (auto& c : L.cache) c = Cache{};
    L.pend.assign(size_t(G.w) * G.h * 2, 0);
    L.pt = -1;
}
void lfb_close() {
    for (auto& l : L.lk) { if (l.mem) gfree(l.mem); l = Lock{}; }
    for (auto& c : L.cache) c = Cache{};
    L.pt = -1;
}
void lfb_invalidate(int t) {
    if (L.pt >= 0 && (L.pt == t || (t == 2 && L.pdepth))) flush_pending();
    L.cache[t].valid = false;
}
bool lfb_locked() { return L.lk[0].on || L.lk[1].on || L.pt >= 0; }

static void fill(Lock& l) {
    Cache& c = get(l.t);
    bool zd = has_depth(l.mode) && l.t < 2;
    if (zd) get(2);
    l.pre_ver = 0;
    if (l.mode == LM_565 && G.s.lfb_fmt == 0 && l.t < 2) {
        l.pre.resize(size_t(l.stride) * G.h);
        for (int y = 0; y < G.h; y++) {
            const u32* s = &c.c[(l.flip ? G.h - 1 - y : y) * G.w];
            u16* d = (u16*)&l.pre[size_t(y) * l.stride];
            for (int x = 0; x < G.w; x++) d[x] = to565(s[x]);
        }
        l.pre_ver = c.ver;
        memcpy(MEM + l.mem, l.pre.data(), l.pre.size());
        return;
    }
    l.pre.assign(size_t(l.stride) * G.h, 0);
    for (int y = 0; y < G.h; y++) {
        int sy = l.flip ? G.h - 1 - y : y;
        u8* d = &l.pre[size_t(y) * l.stride];
        for (int x = 0; x < G.w; x++) {
            int i = sy * G.w + x;
            u32 v = l.t == 2 ? c.z[i] : encode(l.mode, c.c[i], zd ? L.cache[2].z[i] : 0);
            memcpy(d + x * l.bpp, &v, l.bpp);
        }
    }
    memcpy(MEM + l.mem, l.pre.data(), l.pre.size());
}

static void sync_lock(Lock& l) {
    if (!l.on || l.shared) return;
    gstat::Scope tm(gstat::T_SYNC);
    u8* g = MEM + l.mem;
    size_t row = size_t(G.w) * l.bpp;
    int y0 = -1, y1 = 0;
    for (int y = 0; y < G.h; y++)
        if (memcmp(g + size_t(y) * l.stride, &l.pre[size_t(y) * l.stride], row)) { if (y0 < 0) y0 = y; y1 = y + 1; }
    if (y0 < 0) return;
    flush_pending();
    bool mirrors = l.pre_ver && L.cache[l.t].valid && L.cache[l.t].ver == l.pre_ver && !l.pipe && !G.s.lfb_swz && G.s.lfb_fmt == 0;
    L.cache[l.t].ver = ++L.ver;
    l.pre_ver = mirrors ? L.cache[l.t].ver : 0;
    int h = y1 - y0, x0 = G.w, x1 = 0;
    static std::vector<u32> full;
    full.assign(size_t(G.w) * h * 2, 0);
    bool zd = has_depth(l.mode);
    Cache& c = L.cache[l.t];
    bool fast = l.mode == LM_565 && l.t < 2 && G.s.lfb_fmt == 0 && !G.s.lfb_swz;
    u32 alpha = u32(G.s.lfb_alpha) << 24, zc = u32(G.s.lfb_depth) | 0x10000;
    for (int y = 0; y < h; y++) {
        size_t o = size_t(y0 + y) * l.stride;
        int sy = l.flip ? G.h - 1 - (y0 + y) : y0 + y, dy = l.flip ? h - 1 - y : y;
        if (!memcmp(g + o, &l.pre[o], row)) continue;
        if (fast) {
            const u16 *gv = (const u16*)(g + o), *pv = (const u16*)&l.pre[o];
            u32* d = &full[size_t(dy) * G.w * 2];
            u32* cc = c.valid && !l.pipe ? &c.c[sy * G.w] : nullptr;
            int a = G.w, b = 0;
            for (int x = 0; x < G.w; x++) {
                u32 v = gv[x];
                if (v == pv[x]) continue;
                u32 col_ = alpha | x5(v >> 11) << 16 | x6(v >> 5 & 63) << 8 | x5(v & 31);
                d[2 * x] = col_; d[2 * x + 1] = zc;
                if (cc) cc[x] = col_;
                if (x < a) a = x;
                b = x + 1;
            }
            x0 = std::min(x0, a); x1 = std::max(x1, b);
            memcpy(&l.pre[o], g + o, row);
            continue;
        }
        for (int x = 0; x < G.w; x++) {
            u32 v = 0, p = 0;
            memcpy(&v, g + o + x * l.bpp, l.bpp);
            memcpy(&p, &l.pre[o + x * l.bpp], l.bpp);
            if (v == p) continue;
            if (G.s.lfb_swz) v = l.bpp == 2 ? __builtin_bswap16(v) : __builtin_bswap32(v);
            if (G.s.lfb_swap && l.bpp == 4) v = v >> 16 | v << 16;
            u32 z, col_ = decode(l.mode, v, z);
            u32* d = &full[(size_t(dy) * G.w + x) * 2];
            d[0] = col_; d[1] = z | 0x10000;
            x0 = std::min(x0, x); x1 = std::max(x1, x + 1);
            if (c.valid && !l.pipe) {
                if (l.t == 2) c.z[sy * G.w + x] = z; else c.c[sy * G.w + x] = col_;
            }
        }
        memcpy(&l.pre[o], g + o, row);
    }
    if (x1 <= x0) return;
    int w = x1 - x0;
    const u32* px = full.data();
    if (w != G.w) {
        L.tmp.resize(size_t(w) * h * 2);
        for (int y = 0; y < h; y++) memcpy(&L.tmp[size_t(y) * w * 2], &full[(size_t(y) * G.w + x0) * 2], w * 8);
        px = L.tmp.data();
    }
    lfb_draw(l.t, x0, l.flip ? G.h - y1 : y0, w, h, px, l.pipe, zd, l.flip);
    if (l.pipe) { c.valid = false; L.cache[2].valid = false; }
    else if (zd) L.cache[2].valid = l.t == 2 && c.valid;
    if (l.t == G.front) front_touched(false);
}

void lfb_sync() {
    if (!G.open) return;
    flush_pending();
    sync_lock(L.lk[1]);
    sync_lock(L.lk[0]);
}

bool lfb_lock(u32 type, u32 buf, u32 mode, u32 origin, bool pipe, u32 info) {
    type &= ~0x10u;
    int t = target_of(buf);
    if (!G.open || type > 1 || t < 0 || !gok(info)) return false;
    ONCE("glide: first LFB lock (type %u, buffer %u, mode %x, origin %u, pipe %d)", type, buf, mode, origin, pipe);
    Lock& l = L.lk[type];
    Lock& o = L.lk[type ^ 1];
    gstat::add(type ? gstat::LOCKW : gstat::LOCK);
    gstat::Scope tm(gstat::T_SYNC);
    lfb_sync();
    if (type == 0) { mode = t == 2 ? LM_ZA16 : LM_565; pipe = false; }
    else {
        if (mode == LM_ANY) mode = t == 2 ? LM_ZA16 : LM_565;
        if (!mode_bpp(mode) || (t == 2) != (mode == LM_ZA16)) return false;
    }
    if (l.on && l.shared) o.shared = false;
    if (origin == 0xff) origin = G.s.origin;
    // Repeated locks of unchanged contents (some games lock hundreds of times a second) reuse the shadow.
    bool reuse = l.pre_ver && l.mem && l.t == t && l.mode == mode && l.flip == (origin == 1) && G.s.lfb_fmt == 0 &&
                 L.pt < 0 && L.cache[t].valid && L.cache[t].ver == l.pre_ver;
    l.on = true; l.shared = false; l.buf = buf; l.t = t; l.mode = mode; l.pipe = pipe;
    l.flip = origin == 1;
    l.bpp = mode_bpp(mode);
    l.stride = L.pitch * l.bpp;
    u32 ptr;
    if (o.on && !o.shared && o.t == t && o.mode == mode && o.flip == l.flip) {
        // Real hardware maps both locks to the same memory.
        if (type == 0) { l.shared = true; l.pre_ver = 0; ptr = o.mem; }
        else {
            std::swap(l.mem, o.mem); std::swap(l.cap, o.cap);
            l.pre.swap(o.pre); std::swap(l.pre_ver, o.pre_ver);
            o.shared = true;
            ptr = l.mem;
        }
    } else {
        u32 need = u32(l.stride) * (G.h + 16);
        if (l.cap < need) {
            if (l.mem) gfree(l.mem);
            l.cap = std::max<u32>(need, L.pitch * 4 * (G.h + 16));
            l.mem = galloc(l.cap);
            if (!l.mem) { l.on = false; l.cap = 0; return false; }
        }
        if (reuse) memcpy(MEM + l.mem, l.pre.data(), l.pre.size());
        else fill(l);
        ptr = l.mem;
    }
    w32(info + 4, ptr);
    w32(info + 8, l.stride);
    if (type == 1) w32(info + 12, mode);
    w32(info + 16, origin);
    return true;
}

bool lfb_unlock(u32 type, u32 buf) {
    type &= ~0x10u;
    if (!G.open || type > 1) return false;
    Lock& l = L.lk[type];
    if (!l.on) return false;
    Lock& o = L.lk[type ^ 1];
    lfb_sync();
    if (o.on && o.shared) {  // hand the shared mapping to the remaining lock
        std::swap(l.mem, o.mem); std::swap(l.cap, o.cap);
        l.pre.swap(o.pre); std::swap(l.pre_ver, o.pre_ver);
        o.shared = false;
    }
    l.on = l.shared = false;
    if (G.front_dirty) front_touched(true);
    return true;
}

bool lfb_write(u32 buf, u32 x, u32 y, u32 fmt, u32 w, u32 h, s32 stride, u32 data, bool pipe) {
    int t = target_of(buf);
    if (t == 2) pipe = false;
    bool rle = fmt == 0x80;
    if (rle) fmt = LM_565;
    int bpp = mode_bpp(fmt);
    if (!G.open || t < 0 || !bpp || (t == 2) != (fmt == LM_ZA16) || !gok(data)) return false;
    ONCE("glide: first LFB region write (buffer %u, fmt %u, %ux%u)", buf, fmt, w, h);
    if (!w || !h || w > 8192 || h > 8192) return true;
    sync_lock(L.lk[1]); sync_lock(L.lk[0]);
    bool zd = has_depth(fmt);
    if (L.pt >= 0 && (L.pt != t || L.pdepth != zd || pipe || L.ppipe)) flush_pending();
    int cw = int(std::min<s64>(w, s64(G.w) - x)), ch = int(std::min<s64>(h, s64(G.h) - y));
    if (cw <= 0 || ch <= 0) return true;
    if (L.pt < 0) { L.pt = t; L.pdepth = zd; L.ppipe = pipe; L.x0 = x; L.y0 = y; L.x1 = x + cw; L.y1 = y + ch; }
    else { L.x0 = std::min<int>(L.x0, x); L.y0 = std::min<int>(L.y0, y); L.x1 = std::max<int>(L.x1, x + cw); L.y1 = std::max<int>(L.y1, y + ch); }
    Cache& c = L.cache[t];
    c.ver = ++L.ver;
    if (pipe) c.valid = false;
    u32 run = 0, rc = 0;
    for (u32 j = 0; j < (rle ? h : u32(ch)); j++) {
        for (u32 i = 0; i < (rle ? w : u32(cw)); i++) {
            u32 v;
            if (rle) {
                while (!run) { u32 e = r32(data); data += 4; run = e >> 16; rc = e & 0xffff; if (!run) return true; }
                run--; v = rc;
                if (int(i) >= cw || int(j) >= ch) continue;
            } else {
                u32 p = data + u32(s32(j) * stride) + i * bpp;
                v = bpp == 2 ? r16(p) : r32(p);
                if (G.s.lfb_swz) v = bpp == 2 ? __builtin_bswap16(v) : __builtin_bswap32(v);
                if (G.s.lfb_swap && bpp == 4) v = v >> 16 | v << 16;
            }
            u32 z, cc = decode(fmt, v, z);
            size_t k = size_t(y + j) * G.w + x + i;
            L.pend[k * 2] = cc; L.pend[k * 2 + 1] = z | 0x10000;
            if (c.valid) { if (t == 2) c.z[k] = z; else c.c[k] = cc; }
        }
    }
    if (t == G.front) front_touched(false);
    return true;
}

bool lfb_read(u32 buf, u32 x, u32 y, u32 w, u32 h, s32 stride, u32 data) {
    int t = target_of(buf);
    if (!G.open || t < 0 || !gok(data)) return false;
    lfb_sync();
    get(t);
    int cw = int(std::min<s64>(w, s64(G.w) - x)), ch = int(std::min<s64>(h, s64(G.h) - y));
    for (int j = 0; j < ch; j++)
        for (int i = 0; i < cw; i++) w16(data + u32(j * stride) + i * 2, read16(t, (y + j) * G.w + x + i));
    return true;
}

}  // namespace gl

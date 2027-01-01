// Win16 mmio over the 32-bit mmio.
#include "mm16.h"
#include <cctype>

using namespace x16;
using namespace mm16;

namespace {
constexpr u32 FCC_MEM = 0x204d454d, FCC_DOS = 0x20534f44;
enum { INFO16 = 66, INFO32 = 72 };

struct File {
    u32 h = 0, proc = 0, name = 0, adw0 = 0;
    bool dosh = false;
    u32 ubuf = 0, useg = 0;          // buffer supplied by the caller
    u32 mbuf = 0, mcap = 0; u16 msel = 0;  // mapping of a buffer owned by winmm
    u16 info = 0;                    // MMIOINFO16 handed to a custom I/O procedure
    ~File() { if (msel) seg_free(msel); if (info) gmem_free(info); }
    u32 base(u32 buf, u32 cap) {
        if (!buf) return 0;
        if (useg && buf == ubuf) return useg;
        if (msel && (buf != mbuf || cap != mcap)) { seg_free(msel); msel = 0; }
        if (!msel) { msel = seg_alloc(buf, std::max<u32>(cap, 1)); mbuf = buf; mcap = cap; }
        return mkseg(msel, 0);
    }
};
auto& files = *new std::map<u32, std::unique_ptr<File>>;
File* opening;
std::map<u32, u32> procs;  // fourcc -> 16-bit I/O procedure

File* get(u32 h) { auto it = files.find(H(h)); return it == files.end() ? nullptr : it->second.get(); }

void down(File& f, u32 s, u32 d) {
    u32 cap = r32(s + 20), buf = r32(s + 24), b = f.base(buf, cap);
    w32(d, r32(s)); w32(d + 4, r32(s + 4)); w32(d + 8, f.proc);
    w16(d + 12, r32(s + 12)); w16(d + 14, 0);
    w32(d + 16, cap); w32(d + 20, b);
    for (int i = 0; i < 3; i++) w32(d + 24 + 4 * i, b ? huge_add(b, r32(s + 28 + 4 * i) - buf) : 0);
    memcpy(MEM + d + 36, MEM + s + 40, 28);
    if (f.dosh) w32(d + 44, f.adw0);
    w16(d + 64, h16(r32(s + 68)));
}
void up(File& f, u32 s, u32 d) {
    w32(d, r32(s));
    u32 n = lin16(r32(s + 24));
    w32(d + 28, n);
}

u32 io_thunk() {
    static u32 t;
    if (!t) t = thunk32("mmioProc16", 4, [](const Args& a) -> u32 {
        u32 g = a[0], msg = a[1], p1 = a[2], p2 = a[3];
        auto it = files.find(r32(g + 68));
        File* f = it != files.end() ? it->second.get() : opening;
        if (!f || !f->proc) return msg == 3 ? 259 : 0;
        if (!f->info) f->info = gmem_alloc(INFO16 + 14);
        u32 d = gmem_lin(f->info);
        down(*f, g, d);
        u32 r = 0, self = mkseg(f->info, 0);
        auto go = [&](u32 x, u32 y) { return cb16(f->proc, "lwll", self, msg, x, y); };
        if (msg == 0 || msg == 1) {
            u32 s = seg_from_lin(p1);
            if (s || !p2) r = go(s, p2);
            else {
                Tmp16 tmp = tmp16(p2);
                if (msg == 1) memcpy(MEM + tmp.lin, MEM + p1, p2);
                r = go(tmp.seg, p2);
                if (msg == 0 && s32(r) > 0) memcpy(MEM + p1, MEM + tmp.lin, std::min(r, p2));
            }
        } else if (msg == 3) r = go(f->name, p2);
        else r = go(p1, p2);
        memcpy(MEM + g + 48, MEM + d + 44, 12);
        return r;
    });
    return t;
}
u32 fcc_of(const std::string& path) {
    u32 want = 0;
    auto plus = path.find('+');
    if (plus == std::string::npos) return 0;
    auto dot = path.rfind('.', plus);
    if (dot != std::string::npos) for (size_t i = 0; i < 4; i++) want |= u32(dot + 1 + i < plus ? toupper(u8(path[dot + 1 + i])) : ' ') << (8 * i);
    return want;
}
u32 rw(const char* fn, const A16& a, bool rd) {
    if (a.i(2) <= 0) return M(fn, H(a[0]), lin16(a[1]), a[2]);
    Huge m(a[1], std::min<u32>(a[2], 256u << 20), rd);
    return M(fn, H(a[0]), m.p, a[2]);
}
}  // namespace

MM16(1210, mmioOpen, "Spl") {
    u32 name = lin16(a[0]), in = a[1], fl = a[2];
    auto f = std::make_unique<File>();
    f->name = a[0];
    Buf b(INFO32);
    bool use = in != 0;
    if (in) {
        w32(b, r32(in)); w32(b + 4, r32(in + 4));
        f->proc = r32(in + 8);
        w32(b + 20, r32(in + 16));
        f->useg = r32(in + 20); f->ubuf = lin16(f->useg);
        if (!f->ubuf) f->useg = 0;
        w32(b + 24, f->ubuf);
        memcpy(MEM + b.p + 48, MEM + in + 44, 12);
    }
    u32 fcc = r32(b + 4);
    if (!f->proc && !procs.empty()) {
        u32 want = fcc ? fcc : name ? fcc_of(gstr(name)) : 0;
        if (auto it = procs.find(want); want && it != procs.end()) { f->proc = it->second; w32(b + 4, fcc = want); use = true; }
    }
    if (fcc == FCC_MEM) f->proc = 0;
    if (f->proc) w32(b + 8, io_thunk());
    else if (in && !name && fcc != FCC_MEM && (fcc == FCC_DOS || (!fcc && !f->ubuf && !r32(b + 20)))) {
        f->dosh = true; f->adw0 = r32(b + 48);
        w32(b + 48, hfile32(u16(f->adw0)));
    }
    File* prev = opening; opening = f.get();
    u32 h = M("mmioOpenA", name, use ? b.p : 0, fl);
    opening = prev;
    if (in) w16(in + 12, r32(b + 12));
    if (!h || (fl & 0x4300)) return h ? 1 : 0;
    f->h = h;
    files[h] = std::move(f);
    return h16(h);
}
MM16(1211, mmioClose, "ww") {
    u32 h = H(a[0]), r = M("mmioClose", h, a[1]);
    if (files.erase(h)) h16_drop(h);
    return u16(r);
}
MM16(1212, mmioRead, "wSl") { return rw("mmioRead", a, true); }
MM16(1213, mmioWrite, "wSl") { return rw("mmioWrite", a, false); }
MM16(1214, mmioSeek, "wls") { return M("mmioSeek", H(a[0]), a[1], a.s(2)); }
MM16(1215, mmioGetInfo, "wpw") {
    File* f = get(a[0]);
    if (!f) return E_HANDLE;
    if (!a[1]) return E_PARAM;
    Buf b(INFO32);
    u32 r = M("mmioGetInfo", f->h, b.p, a[2]);
    if (!r) down(*f, b, a[1]);
    return u16(r);
}
MM16(1216, mmioSetInfo, "wpw") {
    File* f = get(a[0]);
    if (!f) return E_HANDLE;
    if (!a[1]) return E_PARAM;
    Buf b(INFO32); up(*f, a[1], b);
    return u16(M("mmioSetInfo", f->h, b.p, a[2]));
}
MM16(1217, mmioSetBuffer, "wSlw") {
    File* f = get(a[0]);
    if (!f) return E_HANDLE;
    u32 l = lin16(a[1]), r = M("mmioSetBuffer", f->h, l, a[2], a[3]);
    if (!r) { f->ubuf = l; f->useg = l ? a[1] : 0; if (f->msel) { seg_free(f->msel); f->msel = 0; } }
    return u16(r);
}
MM16(1218, mmioFlush, "ww") { return u16(M("mmioFlush", H(a[0]), a[1])); }
MM16(1219, mmioAdvance, "wpw") {
    File* f = get(a[0]);
    if (!f) return E_HANDLE;
    if (!a[1]) return u16(M("mmioAdvance", f->h, 0, a[2]));
    Buf b(INFO32); up(*f, a[1], b);
    u32 r = M("mmioAdvance", f->h, b.p, a[2]);
    down(*f, b, a[1]);
    return u16(r);
}
MM16(1220, mmioStringToFOURCC, "pw") { return M("mmioStringToFOURCCA", a[0], a[1]); }
MM16(1221, mmioInstallIOProc, "lSl") {
    auto it = procs.find(a[0]);
    if (a[2] & 0x40000) return it == procs.end() ? 0 : it->second;
    if (a[2] & 0x20000) {
        if (it == procs.end()) return 0;
        u32 p = it->second; procs.erase(it); return p;
    }
    if (!a[1]) return 0;
    procs[a[0]] = a[1];
    return a[1];
}
MM16(1222, mmioSendMessage, "wwll") { return M("mmioSendMessage", H(a[0]), a[1], a[2], a[3]); }
MM16(1223, mmioDescend, "wppw") { return u16(M("mmioDescend", H(a[0]), a[1], a[2], a[3])); }
MM16(1224, mmioAscend, "wpw") { return u16(M("mmioAscend", H(a[0]), a[1], a[2])); }
MM16(1225, mmioCreateChunk, "wpw") { return u16(M("mmioCreateChunk", H(a[0]), a[1], a[2])); }
MM16(1226, mmioRename, "pppl") { return u16(M("mmioRenameA", a[0], a[1], 0, a[3])); }

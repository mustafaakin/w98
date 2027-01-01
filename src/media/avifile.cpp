// avifil32: read-only AVI file and stream access.
#include "media.h"

using namespace med;
BUILTIN_DLL(avifil32, "avifil32.dll")

namespace {
constexpr u32 ERR(u32 n) { return 0x80044000 + n; }
constexpr u32 E_UNSUP = ERR(101), E_BADFMT = ERR(102), E_PARAM = ERR(106), E_SIZE = ERR(107), E_HANDLE = ERR(108), E_READ = ERR(109),
              E_OPEN = ERR(111), E_NOCOMP = ERR(113), E_RDONLY = ERR(114), E_NODATA = ERR(115), E_SMALL = ERR(116);

struct Obj {
    enum { FILE_, STREAM, FRAME } kind;
    u32 obj = 0, refs = 1;
    std::shared_ptr<Avi> avi;
    int s = -1;
    // frame getter
    std::unique_ptr<Decoder> dec;
    Dib out;
    u32 gbuf = 0, bits = 0;
    bool ownbits = false;
    int cur = -1;
    Rect dr;
    std::vector<u8> tmp;
    AviStream& st() { return avi->st[s]; }
    ~Obj() { if (gbuf) gfree(gbuf); }
};
std::map<u32, std::unique_ptr<Obj>>& objs = *new std::map<u32, std::unique_ptr<Obj>>;
u32 vt[3], next_id = 1;
void build();

Obj* make(decltype(Obj::kind) k, std::shared_ptr<Avi> a, int s = -1) {
    build();
    auto o = std::make_unique<Obj>();
    o->kind = k; o->avi = std::move(a); o->s = s;
    u32 id = next_id++;
    o->obj = com_new(vt[k], id);
    Obj* r = o.get();
    objs[id] = std::move(o);
    return r;
}
Obj* get(u32 o, int k) {
    if (!gok(o) || r32(o) != vt[k] || !vt[k]) return nullptr;
    auto it = objs.find(com_id(o));
    return it == objs.end() ? nullptr : it->second.get();
}
u32 addref_(u32 o) { for (int k = 0; k < 3; k++) if (Obj* x = get(o, k)) return ++x->refs; return 0; }
u32 release_(u32 o) {
    for (int k = 0; k < 3; k++) if (Obj* x = get(o, k)) {
        if (--x->refs) return x->refs;
        objs.erase(com_id(o)); w32(o + 4, 0);
        return 0;
    }
    return 0;
}
void put_name(u32 p, u32 off, u32 cap, const std::string& s, bool wide) {
    if (cap <= off) return;
    if (wide) putw(p + off, s, std::min<u32>(64, (cap - off) / 2)); else gstrcpy(p + off, s, std::min<u32>(64, cap - off));
}

u32 open_file(const std::string& path, u32 mode, std::shared_ptr<Avi>& a) {
    VFile* f = vfs_open(path);
    if (!f) return E_OPEN;
    vfs_close(f);
    if (mode & 0x1000) return E_UNSUP;
    a = avi_open(path);
    return a ? 0 : E_BADFMT;
}
u32 file_info(Obj* o, u32 p, u32 cap, bool wide) {
    if (!gok(p)) return E_PARAM;
    Avi& a = *o->avi;
    int v = std::max(0, a.find(fourcc("vids")));
    AviStream& s = a.st[v];
    u32 h[11] = {a.maxbps, a.flags, 1, u32(a.st.size()), a.sugg, a.w, a.h, s.scale, s.rate, s.length, 0};
    memcpy(MEM + p, h, std::min<u32>(cap, 44));
    put_name(p, 44, cap, "AVI Default File Handler", wide);
    return 0;
}
u32 get_stream(std::shared_ptr<Avi> a, u32 out, u32 type, u32 n) {
    if (!gok(out)) return E_PARAM;
    int s = a->find(type, n);
    if (s < 0) { w32(out, 0); return E_NODATA; }
    w32(out, make(Obj::STREAM, a, s)->obj);
    return 0;
}
u32 stream_info(Obj* o, u32 p, u32 cap, bool wide) {
    if (!gok(p)) return E_PARAM;
    AviStream& s = o->st();
    u32 h[19] = {s.type, s.handler, s.flags, 0, s.prio | u32(s.lang) << 16, s.scale, s.rate, s.start, s.length, s.init, s.sugg, s.quality, s.ssize,
                 u32(s.rc[0]), u32(s.rc[1]), u32(s.rc[2]), u32(s.rc[3]), 0, 0};
    memcpy(MEM + p, h, std::min<u32>(cap, 76));
    put_name(p, 76, cap, !s.name.empty() ? s.name : s.type == fourcc("vids") ? "Video #1" : "Audio #1", wide);
    return 0;
}
// Index of the chunk holding sample i.
int chunk_of(AviStream& s, u32 i) {
    if (!s.ssize) return i < s.idx.size() ? int(i) : -1;
    auto it = std::upper_bound(s.idx.begin(), s.idx.end(), i, [](u32 v, const AviChunk& c) { return v < c.sample; });
    while (it != s.idx.begin()) { --it; if (i < it->sample + it->size / s.ssize) return int(it - s.idx.begin()); if (it->size) break; }
    return -1;
}
u32 read_format(Obj* o, u32 p, u32 pcb) {
    if (!gok(pcb)) return E_PARAM;
    auto& f = o->st().fmt;
    if (!gok(p)) { w32(pcb, u32(f.size())); return 0; }
    u32 n = std::min<u32>(r32(pcb), u32(f.size()));
    memcpy(MEM + p, f.data(), n);
    w32(pcb, n);
    return n < f.size() ? E_SMALL : 0;
}
u32 read_samples(Obj* o, s32 start, s32 n, u32 buf, s32 cb, u32 pbytes, u32 psamp) {
    AviStream& s = o->st();
    put32(pbytes, 0); put32(psamp, 0);
    if (start < s32(s.start) || u32(start) - s.start >= s.length) return E_NODATA;
    u32 i = start - s.start;
    int c = chunk_of(s, i);
    if (c < 0) return E_NODATA;
    if (!s.ssize) {
        auto& k = s.idx[c];
        put32(pbytes, k.size);
        if (!gok(buf)) { put32(psamp, 1); return 0; }
        if (cb < s32(k.size)) return E_SMALL;
        if (!o->avi->read(k.off, MEM + buf, k.size)) return E_READ;
        put32(psamp, 1);
        return 0;
    }
    u32 off = (i - s.idx[c].sample) * s.ssize;
    u32 want = n < 0 ? (s.idx[c].size - off) / s.ssize : std::min<u32>(n, s.length - i);
    if (!gok(buf)) { put32(pbytes, want * s.ssize); put32(psamp, want); return 0; }
    u32 fit = std::max(cb, 0) / s.ssize;
    if (!fit && want) { put32(pbytes, s.ssize); return E_SMALL; }
    want = std::min(want, fit);
    u32 got = 0;
    for (; got < want && c < (int)s.idx.size(); c++, off = 0) {
        auto& k = s.idx[c];
        u32 m = std::min(want - got, (k.size - off) / s.ssize);
        if (!o->avi->read(k.off + off, MEM + buf + got * s.ssize, m * s.ssize)) return E_READ;
        got += m;
    }
    put32(pbytes, got * s.ssize); put32(psamp, got);
    return 0;
}
s32 find_sample(Obj* o, s32 pos, u32 fl) {
    AviStream& s = o->st();
    if (fl & 8) pos = s.start;
    s32 i = pos - s32(s.start);
    if (i < 0 || i >= s32(s.length)) return -1;
    int c = chunk_of(s, i);
    if (c < 0) return -1;
    u32 type = fl & 0xF0; int dir = (fl & 0xF) == 4 ? -1 : 1;
    if (type == 0x40) return dir < 0 ? s32(s.start) : (i == 0 ? s32(s.start) : -1);
    if (!s.ssize) {
        for (; c >= 0 && c < (int)s.idx.size(); c += dir) {
            auto& k = s.idx[c];
            if (type == 0x10 ? (k.flags & 0x10) != 0 : type == 0x20 ? k.size != 0 : true) break;
        }
        if (c < 0 || c >= (int)s.idx.size()) return -1;
        i = c;
    }
    switch (fl & 0xF000) {
        case 0x1000: case 0x3000: return s.idx[c].size;
        case 0x2000: return s32(s.idx[c].off);
        case 0x4000: return c;
    }
    return i + s.start;
}

u32 set_format(Obj* o, u32 bi, u32 bits, Rect r) {
    Dib src;
    if (!dib_parse(o->st().fmt.data(), o->st().fmt.size(), src)) return E_BADFMT;
    if (o->gbuf) { gfree(o->gbuf); o->gbuf = 0; }
    o->cur = -1;
    std::vector<u8> hdr(1100);
    Dib want;
    if (bi > 1 && dib_parse_g(bi, want) && want.rgb() && want.bpp >= 16) {
        make_bih(hdr.data(), want.w, want.h, want.pf, want.topdown);
    } else if (bi > 1 && dib_parse_g(bi, want) && want.bpp == 8 && src.ncol) {
        memcpy(hdr.data(), o->st().fmt.data(), std::min<size_t>(o->st().fmt.size(), 1064));
        memset(hdr.data() + 16, 0, 4);
        u32 sz = ((src.w + 3) & ~3) * src.h; memcpy(hdr.data() + 20, &sz, 4);
    } else if (bi <= 1 && src.bpp == 8 && src.ncol && (src.comp == 0 || src.comp == 1)) {
        memcpy(hdr.data(), o->st().fmt.data(), std::min<size_t>(o->st().fmt.size(), 1064));
        memset(hdr.data() + 16, 0, 4);
        u32 sz = ((src.w + 3) & ~3) * src.h; memcpy(hdr.data() + 20, &sz, 4);
    } else make_bih(hdr.data(), src.w, src.h, PixFmt{24});
    dib_parse(hdr.data(), hdr.size(), o->out);
    u32 hl = o->out.bpp == 8 ? 40 + 4 * o->out.ncol : bih_size(o->out.pf), n = o->out.stride() * o->out.h;
    o->ownbits = !gok(bits);
    o->gbuf = galloc(hl + (o->ownbits ? n + 64 : 0));
    memcpy(MEM + o->gbuf, hdr.data(), hl);
    o->bits = o->ownbits ? o->gbuf + hl : bits;
    o->dr = r.w > 0 && r.h > 0 ? r : Rect{0, 0, o->out.w, o->out.h};
    return 0;
}
u32 get_frame(Obj* o, s32 pos) {
    AviStream& s = o->st();
    s32 i = pos - s32(s.start);
    if (i < 0 || i >= s32(s.idx.size())) return 0;
    if (i == o->cur) return o->gbuf;
    int k = i;
    while (k > 0 && !(s.idx[k].flags & 0x10)) k--;
    if (i < o->cur || k > o->cur) o->cur = k - 1;
    while (o->cur < i) {
        auto& c = s.idx[++o->cur];
        o->tmp.resize(c.size + 64);
        if (o->avi->read(c.off, o->tmp.data(), c.size)) o->dec->decode(o->tmp.data(), c.size, c.flags & 0x10);
    }
    Dib src;
    if (o->out.bpp == 8 && dib_parse(s.fmt.data(), s.fmt.size(), src)) {
        // Keep the source palette indices.
        std::unordered_map<u32, u8> inv;
        for (int q = 255; q >= 0; q--) inv[src.pal[q]] = q;
        const Image& im = o->dec->image();
        for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) MEM[o->bits + (im.h - 1 - y) * o->out.stride() + x] = inv[im.px[y * im.w + x]];
        return o->gbuf;
    }
    const Image& im = o->dec->image();
    int st = o->out.stride();
    u8* top = MEM + o->bits + (o->out.topdown ? 0 : size_t(o->out.h - 1) * st);
    blit(im, {0, 0, im.w, im.h}, top, o->out.topdown ? st : -st, o->out.w, o->out.h, o->dr, o->out.pf);
    return o->gbuf;
}

u32 qi(const Args& a) {
    if (!gok(a[1]) || !gok(a[2])) return E_PTR;
    u32 i = r32(a[1]);
    static const u32 ids[3] = {0x20020, 0x20021, 0x20023};
    for (int k = 0; k < 3; k++) if (Obj* o = get(a[0], k)) if (!i || i == ids[k]) { o->refs++; w32(a[2], a[0]); return 0; }
    w32(a[2], 0);
    return E_NOIFACE;
}
#define UNK {"QueryInterface", 2, qi}, {"AddRef", 0, [](const Args& a) -> u32 { return addref_(a[0]); }}, {"Release", 0, [](const Args& a) -> u32 { return release_(a[0]); }}
#define M(k, name, n, ...) {#name, n, [](const Args& a) -> u32 { Obj* o = get(a[0], k); if (!o) return E_HANDLE; __VA_ARGS__ }}
#define RO(name, n) {#name, n, [](const Args&) -> u32 { return E_RDONLY; }}
#define ND(name, n) {#name, n, [](const Args&) -> u32 { return E_NODATA; }}
#define OKM(name, n) {#name, n, [](const Args&) -> u32 { return 0; }}

void build() {
    if (vt[0]) return;
    vt[0] = com_vtable("IAVIFile", {UNK,
        M(0, Info, 2, return file_info(o, a[1], a[2], true);),
        M(0, GetStream, 3, return get_stream(o->avi, a[1], a[2], a[3]);),
        RO(CreateStream, 2), RO(WriteData, 3), ND(ReadData, 3), OKM(EndRecord, 0), RO(DeleteStream, 2)});
    vt[1] = com_vtable("IAVIStream", {UNK,
        {"Create", 2, [](const Args&) -> u32 { return E_UNSUP; }},
        M(1, Info, 2, return stream_info(o, a[1], a[2], true);),
        M(1, FindSample, 2, return find_sample(o, a.i(1), a[2]);),
        M(1, ReadFormat, 3, return read_format(o, a[2], a[3]);),
        RO(SetFormat, 3),
        M(1, Read, 6, return read_samples(o, a.i(1), a.i(2), a[3], a.i(4), a[5], a[6]);),
        RO(Write, 7), RO(Delete, 2), ND(ReadData, 3), RO(WriteData, 3), RO(SetInfo, 2)});
    vt[2] = com_vtable("IGetFrame", {UNK,
        {"GetFrame", 1, [](const Args& a) -> u32 { Obj* o = get(a[0], 2); return o ? get_frame(o, a.i(1)) : 0; }},
        OKM(Begin, 3), OKM(End, 0),
        M(2, SetFormat, 6, return set_format(o, a[1], a[2], {a.i(3), a.i(4), a.i(5), a.i(6)});)});
}
u32 file_open(u32 out, const std::string& path, u32 mode) {
    if (!gok(out)) return E_PARAM;
    w32(out, 0);
    std::shared_ptr<Avi> f;
    if (u32 r = open_file(path, mode, f)) return r;
    w32(out, make(Obj::FILE_, f)->obj);
    return 0;
}
u32 stream_open(u32 out, const std::string& path, u32 type, u32 n, u32 mode) {
    if (!gok(out)) return E_PARAM;
    w32(out, 0);
    std::shared_ptr<Avi> f;
    if (u32 r = open_file(path, mode, f)) return r;
    return get_stream(f, out, type, n);
}
std::string gs(u32 p) { return gok(p) ? gstr(p) : ""; }
}  // namespace

#define A(n, c) API("avifil32.dll", n, c)
#define OBJ(k) Obj* o = get(a[0], k); if (!o) return E_HANDLE;
A(AVIFileInit, 0) { return 0; }
A(AVIFileExit, 0) { return 0; }
A(AVIFileOpenA, 4) { return file_open(a[0], gs(a[1]), a[2]); }
A(AVIFileOpen, 4) { return file_open(a[0], gs(a[1]), a[2]); }
A(AVIFileOpenW, 4) { return file_open(a[0], wstr(a[1]), a[2]); }
A(AVIFileAddRef, 1) { return addref_(a[0]); }
A(AVIFileRelease, 1) { return release_(a[0]); }
A(AVIFileInfoA, 3) { OBJ(0) return file_info(o, a[1], a[2], false); }
A(AVIFileInfo, 3) { OBJ(0) return file_info(o, a[1], a[2], false); }
A(AVIFileInfoW, 3) { OBJ(0) return file_info(o, a[1], a[2], true); }
A(AVIFileGetStream, 4) { OBJ(0) return get_stream(o->avi, a[1], a[2], a[3]); }
A(AVIFileCreateStreamA, 3) { return E_RDONLY; }
A(AVIFileCreateStream, 3) { return E_RDONLY; }
A(AVIFileReadData, 4) { return E_NODATA; }
A(AVIFileWriteData, 4) { return E_RDONLY; }
A(AVIFileEndRecord, 1) { return 0; }
A(AVIStreamOpenFromFileA, 6) { return stream_open(a[0], gs(a[1]), a[2], a[3], a[4]); }
A(AVIStreamOpenFromFile, 6) { return stream_open(a[0], gs(a[1]), a[2], a[3], a[4]); }
A(AVIStreamOpenFromFileW, 6) { return stream_open(a[0], wstr(a[1]), a[2], a[3], a[4]); }
A(AVIStreamAddRef, 1) { return addref_(a[0]); }
A(AVIStreamRelease, 1) { return release_(a[0]); }
A(AVIStreamInfoA, 3) { OBJ(1) return stream_info(o, a[1], a[2], false); }
A(AVIStreamInfo, 3) { OBJ(1) return stream_info(o, a[1], a[2], false); }
A(AVIStreamInfoW, 3) { OBJ(1) return stream_info(o, a[1], a[2], true); }
A(AVIStreamFindSample, 3) { Obj* o = get(a[0], 1); return o ? find_sample(o, a.i(1), a[2]) : -1; }
A(AVIStreamReadFormat, 4) { OBJ(1) return read_format(o, a[2], a[3]); }
A(AVIStreamRead, 7) { OBJ(1) return read_samples(o, a.i(1), a.i(2), a[3], a.i(4), a[5], a[6]); }
A(AVIStreamWrite, 8) { return E_RDONLY; }
A(AVIStreamSetFormat, 4) { return E_RDONLY; }
A(AVIStreamReadData, 4) { return E_NODATA; }
A(AVIStreamWriteData, 4) { return E_RDONLY; }
A(AVIStreamBeginStreaming, 4) { return 0; }
A(AVIStreamEndStreaming, 1) { return 0; }
A(AVIStreamStart, 1) { Obj* o = get(a[0], 1); return o ? o->st().start : u32(-1); }
A(AVIStreamLength, 1) { Obj* o = get(a[0], 1); return o ? o->st().length : u32(-1); }
A(AVIStreamSampleToTime, 2) {
    Obj* o = get(a[0], 1);
    if (!o) return u32(-1);
    auto& s = o->st();
    s64 i = std::clamp<s64>(a.i(1), s.start, s64(s.start) + s.length);
    return u32((i * s.scale * 1000 + s.rate / 2) / s.rate);
}
A(AVIStreamTimeToSample, 2) {
    Obj* o = get(a[0], 1);
    if (!o) return u32(-1);
    auto& s = o->st();
    s64 d = s64(s.scale) * 1000;
    return u32(std::clamp<s64>((s64(a.i(1)) * s.rate + d / 2) / d, s.start, s64(s.start) + s.length));
}
A(AVIStreamGetFrameOpen, 2) {
    Obj* s = get(a[0], 1);
    if (!s || s->st().type != fourcc("vids")) return 0;
    auto dec = decoder_open(s->st().fmt, s->st().handler);
    if (!dec) return 0;
    Obj* o = make(Obj::FRAME, s->avi, s->s);
    o->dec = std::move(dec);
    if (set_format(o, a[1], 0, {})) { release_(o->obj); return 0; }
    return o->obj;
}
A(AVIStreamGetFrame, 2) { Obj* o = get(a[0], 2); return o ? get_frame(o, a.i(1)) : 0; }
A(AVIStreamGetFrameClose, 1) { if (!get(a[0], 2)) return E_HANDLE; release_(a[0]); return 0; }
A(AVIMakeCompressedStream, 4) { put32(a[0], 0); return E_NOCOMP; }
A(AVISaveOptions, 5) { return 0; }
A(AVISaveOptionsFree, 2) { return 0; }
A(AVISaveA, -1) { return E_UNSUP; }
A(AVISave, -1) { return E_UNSUP; }
A(AVISaveVA, 6) { return E_UNSUP; }
A(AVISaveV, 6) { return E_UNSUP; }
A(AVIBuildFilterA, 3) { if (gok(a[0]) && a[1] > 32) memcpy(MEM + a[0], "Video (*.avi)\0*.avi\0", 21); return 0; }
A(AVIBuildFilter, 3) { return api_AVIBuildFilterA(a); }

// AVI demuxer.
#include "media.h"

namespace med {

bool Avi::read(u64 off, void* d, u32 n) {
    if (!n) return true;
    return vfs_seek(f, off, 0) >= 0 && vfs_read(f, d, n) == n;
}
int Avi::find(u32 type, int n) const {
    for (size_t i = 0; i < st.size(); i++) if ((!type || st[i].type == type) && n-- == 0) return int(i);
    return -1;
}

namespace {
int stream_no(u32 id) {
    auto dg = [](u32 c) { return c >= '0' && c <= '9' ? int(c - '0') : (c | 32) >= 'a' && (c | 32) <= 'f' ? int((c | 32) - 'a' + 10) : -1; };
    int a = dg(id & 255), b = dg((id >> 8) & 255);
    return a < 0 || b < 0 ? -1 : a * 10 + b;
}
void add(Avi& v, u32 id, u64 off, u32 size, u32 flags) {
    int s = stream_no(id);
    if (s < 0 || s >= (int)v.st.size()) return;
    u32 cc = (id >> 16) | 0x2020;
    if (cc == ('p' | 'c' << 8) || cc == ('i' | 'x' << 8)) return;
    if (off + size > v.fsize) return;
    AviStream& t = v.st[s];
    if (t.type == fourcc("auds")) flags |= 0x10;
    t.idx.push_back({off, size, flags, id, t.samples});
    t.samples += t.ssize ? size / t.ssize : 1;
    t.sugg = std::max(t.sugg, size);
}
void scan(Avi& v, u64 o, u64 end, int depth = 0) {
    u32 h[3];
    while (o + 8 <= end && v.read(o, h, 8)) {
        if (h[0] == fourcc("LIST") && depth < 4 && v.read(o + 8, &h[2], 4)) scan(v, o + 12, std::min<u64>(end, o + 8 + h[1]), depth + 1);
        else add(v, h[0], o + 8, h[1], (h[0] >> 16) == ('d' | 'b' << 8) || v.st.empty() ? 0x10 : 0);
        o += 8 + u64(h[1]) + (h[1] & 1);
    }
}
template <class F> void each(const std::vector<u8>& b, size_t o, size_t e, F f) {
    while (o + 8 <= e) {
        u32 id = ld<u32>(&b[o]), n = ld<u32>(&b[o + 4]);
        size_t av = std::min<size_t>(n, e - o - 8);
        f(id, o + 8, av);
        o += 8 + size_t(n) + (n & 1);
    }
}
}  // namespace

std::shared_ptr<Avi> avi_open(const std::string& path) {
    auto v = std::make_shared<Avi>();
    v->f = vfs_open(path);
    if (!v->f) return nullptr;
    v->fsize = vfs_size(v->f);
    u32 h[3];
    if (!v->read(0, h, 12) || h[0] != fourcc("RIFF") || h[2] != fourcc("AVI ")) return nullptr;
    u64 end = std::min<u64>(v->fsize, 8 + u64(h[1]));
    if (end <= 12) end = v->fsize;
    u64 movi = 0, moviend = 0;
    std::vector<u8> idx;
    for (u64 o = 12; o + 8 <= end && v->read(o, h, 8); o += 8 + u64(h[1]) + (h[1] & 1)) {
        u32 n = u32(std::min<u64>(h[1], end - o - 8));
        if (h[0] == fourcc("LIST") && n >= 4 && v->read(o + 8, &h[2], 4)) {
            if (h[2] == fourcc("movi")) { movi = o + 8; moviend = o + 8 + n; }
            else if (h[2] == fourcc("hdrl") && n < (16 << 20)) {
                std::vector<u8> b(n);
                if (!v->read(o + 8, b.data(), n)) return nullptr;
                each(b, 4, n, [&](u32 id, size_t p, size_t k) {
                    if (id == fourcc("avih") && k >= 40) {
                        const u8* q = &b[p];
                        v->us_frame = ld<u32>(q); v->maxbps = ld<u32>(q + 4); v->flags = ld<u32>(q + 12); v->frames = ld<u32>(q + 16);
                        v->sugg = ld<u32>(q + 28); v->w = ld<u32>(q + 32); v->h = ld<u32>(q + 36);
                    } else if (id == fourcc("LIST") && k >= 4 && ld<u32>(&b[p]) == fourcc("strl")) {
                        AviStream s;
                        each(b, p + 4, p + k, [&](u32 id2, size_t p2, size_t k2) {
                            const u8* q = b.data() + p2;
                            if (id2 == fourcc("strh") && k2 >= 48) {
                                s.type = ld<u32>(q); s.handler = ld<u32>(q + 4); s.flags = ld<u32>(q + 8); s.prio = ld<u16>(q + 12); s.lang = ld<u16>(q + 14);
                                s.init = ld<u32>(q + 16); s.scale = ld<u32>(q + 20); s.rate = ld<u32>(q + 24); s.start = ld<u32>(q + 28);
                                s.length = ld<u32>(q + 32); s.sugg = ld<u32>(q + 36); s.quality = ld<u32>(q + 40); s.ssize = ld<u32>(q + 44);
                                if (k2 >= 56) memcpy(s.rc, q + 48, 8);
                            } else if (id2 == fourcc("strf")) s.fmt.assign(q, q + k2);
                            else if (id2 == fourcc("strn")) s.name.assign((const char*)q, strnlen((const char*)q, k2));
                        });
                        if (s.type == fourcc("vids")) {
                            s.ssize = 0;
                            if (s.fmt.size() >= 40) {
                                if (!s.rc[2]) { s.rc[2] = ld<s32>(&s.fmt[4]); s.rc[3] = abs(ld<s32>(&s.fmt[8])); }
                                if (!s.handler) s.handler = ld<u32>(&s.fmt[16]);
                            }
                        } else if (s.type == fourcc("auds") && s.fmt.size() >= 14) {
                            u16 tag = ld<u16>(&s.fmt[0]), al = ld<u16>(&s.fmt[12]);
                            if (tag == 1 && al) s.ssize = al;
                            else if (!s.ssize && al > 1 && s.scale == al) s.ssize = al;
                            if (s.fmt.size() < 18) s.fmt.resize(18);
                        }
                        if (!s.scale) s.scale = 1;
                        if (!s.rate) s.rate = 1;
                        v->st.push_back(std::move(s));
                    }
                });
            }
        } else if (h[0] == fourcc("idx1") && n < (64 << 20)) {
            idx.resize(n);
            v->read(o + 8, idx.data(), n);
        }
    }
    if (v->st.empty() || !movi) return nullptr;
    if (idx.size() >= 16) {
        // Offsets are normally relative to 'movi', sometimes absolute.
        u64 base = movi;
        for (size_t i = 0; i + 16 <= idx.size(); i += 16) {
            u32 id = ld<u32>(&idx[i]), off = ld<u32>(&idx[i + 8]), t = 0;
            if (stream_no(id) < 0) continue;
            if (!(v->read(movi + off, &t, 4) && t == id) && v->read(off, &t, 4) && t == id) base = 0;
            break;
        }
        for (size_t i = 0; i + 16 <= idx.size(); i += 16) {
            u32 id = ld<u32>(&idx[i]), fl = ld<u32>(&idx[i + 4]);
            if (fl & 1) continue;
            add(*v, id, base + ld<u32>(&idx[i + 8]) + 8, ld<u32>(&idx[i + 12]), fl);
        }
    }
    bool any = false;
    for (auto& s : v->st) any |= !s.idx.empty();
    if (!any) scan(*v, movi + 4, moviend);
    for (auto& s : v->st) {
        if (!s.idx.empty() && !(s.idx[0].flags & 0x10)) s.idx[0].flags |= 0x10;
        s.length = s.samples;
        v->sugg = std::max(v->sugg, s.sugg);
    }
    return v;
}

bool decode_audio(const u8* fp, u32 fn, const u8* d, size_t n, Wav& w) {
    if (fn < 14 || !n) return false;
    if (parse_fmt(fp, fn, w.fmt)) { w.pcm.assign(d, d + n - n % w.fmt.align()); return !w.pcm.empty(); }
    u16 tag = ld<u16>(fp);
    w.pcm.clear();
    if (decode_adpcm(tag, ld<u16>(fp + 2), ld<u32>(fp + 4), ld<u16>(fp + 12), d, n, w.fmt, &w.pcm)) return !w.pcm.empty();
    if (tag == 0x50) return mpeg_audio(d, n, w);
    logf("video: unsupported audio format 0x%x", tag);
    return false;
}
bool avi_audio(Avi& a, int s, Wav& out) {
    AviStream& t = a.st[s];
    size_t total = 0;
    for (auto& c : t.idx) total += c.size;
    if (!total || total > (256u << 20)) return false;
    std::vector<u8> d(total);
    size_t o = 0;
    for (auto& c : t.idx) { a.read(c.off, d.data() + o, c.size); o += c.size; }
    return decode_audio(t.fmt.data(), u32(t.fmt.size()), d.data(), d.size(), out);
}
}  // namespace med

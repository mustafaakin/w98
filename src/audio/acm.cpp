// msacm32: PCM conversion, MS ADPCM, IMA ADPCM and G.711. (The native MSACM32 thunks to 16-bit code.)
#include "audio.h"

using namespace aud;
void builtin_dll(const std::string& name);
namespace { struct Claim { Claim() { builtin_dll("msacm32.dll"); } } claim; }

namespace {
enum : u32 { E_NOPE = 512, E_UNPREP = 514, E_CANCEL = 515 };
enum : u32 { H_DONE = 0x10000, H_PREP = 0x20000 };

struct WF {
    u16 tag = 1, ch = 1, align = 2, bits = 16;
    u32 rate = 22050, avg = 44100, spb = 1;  // spb: frames per block
    bool pcm() const { return tag == 1; }
};

u32 fmt_size(u16 tag) { return tag == 2 ? 50 : tag == 0x11 ? 20 : tag == 1 ? 16 : 18; }
bool known(u32 tag) { return tag == 1 || tag == 2 || tag == 0x11 || tag == 6 || tag == 7; }

u32 block_frames(u16 tag, u16 ch, u16 align) {
    if (tag == 2) return (align - 7 * ch) * 2 / ch + 2;
    if (tag == 0x11) return (align - 4 * ch) / (4 * ch) * 8 + 1;
    return 1;
}
bool read_wf(u32 p, WF& f) {
    if (!gok(p)) return false;
    f.tag = r16(p); f.ch = r16(p + 2); f.rate = r32(p + 4); f.avg = r32(p + 8); f.align = r16(p + 12); f.bits = r16(p + 14);
    if (!known(f.tag) || f.ch < 1 || f.ch > 2 || f.rate < 100 || f.rate > 200000) return false;
    f.spb = 1;
    switch (f.tag) {
        case 1:
            if (!f.bits) f.bits = f.align * 8 / f.ch;
            if (f.bits != 8 && f.bits != 16) return false;
            f.align = f.ch * f.bits / 8;
            break;
        case 2: if (f.align < 7 * f.ch || f.align > 7 * f.ch + 16000) return false; f.bits = 4; break;
        case 0x11: if (f.align < 4 * f.ch) return false; f.bits = 4; break;
        default: f.bits = 8; f.align = f.ch;
    }
    f.spb = block_frames(f.tag, f.ch, f.align);
    f.avg = u32(u64(f.rate) * f.align / f.spb);
    return true;
}
WF make_wf(u16 tag, u16 ch, u32 rate, u16 bits) {
    WF f; f.tag = tag; f.ch = ch; f.rate = rate;
    if (tag == 1) { f.bits = bits; f.align = ch * bits / 8; }
    else if (tag == 2 || tag == 0x11) { f.bits = 4; f.align = ch * (rate > 22050 ? 1024 : rate > 11025 ? 512 : 256); }
    else { f.bits = 8; f.align = ch; }
    f.spb = block_frames(tag, ch, f.align);
    f.avg = u32(u64(rate) * f.align / f.spb);
    return f;
}
void write_wf(u32 p, const WF& f, u32 cap = 64) {
    u8 b[50] = {};
    auto s16_ = [&](int o, u16 v) { memcpy(b + o, &v, 2); };
    auto s32_ = [&](int o, u32 v) { memcpy(b + o, &v, 4); };
    s16_(0, f.tag); s16_(2, f.ch); s32_(4, f.rate); s32_(8, f.avg); s16_(12, f.align); s16_(14, f.bits);
    u32 n = fmt_size(f.tag);
    if (n > 18) { s16_(16, n - 18); s16_(18, f.spb); }
    if (f.tag == 2) {
        static const s16 co[14] = {256, 0, 512, -256, 0, 0, 192, 64, 240, 0, 460, -208, 392, -232};
        s16_(20, 7); memcpy(b + 22, co, 28);
    }
    if (f.tag == 1 && cap >= 18) n = 18;
    memcpy(MEM + p, b, std::min(n, cap));
}
bool can(const WF& s, const WF& d) {
    if (s.pcm() && d.pcm()) return true;
    if (s.pcm() == d.pcm()) return false;
    return s.ch == d.ch && s.rate == d.rate;
}

// ---- codecs ----
const s16 steps[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
const s8 idx[8] = {-1,-1,-1,-1,2,4,6,8};
s16 c16(int v) { return s16(std::clamp(v, -32768, 32767)); }

s16 ulaw_d(u8 u) { u = ~u; int t = ((u & 15) << 3) + 0x84; t <<= (u & 0x70) >> 4; return s16(u & 0x80 ? 0x84 - t : t - 0x84); }
s16 alaw_d(u8 a) {
    a ^= 0x55; int t = (a & 15) << 4, seg = (a & 0x70) >> 4;
    t = seg == 0 ? t + 8 : (t + 0x108) << (seg - 1);
    return s16(a & 0x80 ? t : -t);
}
u8 ulaw_e(int v) {
    int sign = v < 0 ? 0x80 : 0; v = std::min(abs(v), 32635) + 0x84;
    int e = 7; for (int m = 0x4000; e > 0 && !(v & m); e--, m >>= 1) {}
    return u8(~(sign | e << 4 | ((v >> (e + 3)) & 15)));
}
u8 alaw_e(int v) {
    int sign = v >= 0 ? 0x80 : 0; v = std::min(v < 0 ? -v - 1 : v, 32767) >> 3;
    int e = 0; for (int x = v >> 5; x; x >>= 1) e++;
    return u8((sign | e << 4 | ((e ? v >> e : v >> 1) & 15)) ^ 0x55);
}

void decode(const WF& f, const u8* d, u32 n, std::vector<s16>& out) {
    out.clear();
    if (f.tag == 1) {
        if (f.bits == 16) { out.resize(n / 2); memcpy(out.data(), d, out.size() * 2); }
        else for (u32 i = 0; i < n; i++) out.push_back(s16((d[i] - 128) << 8));
    } else if (f.tag == 6 || f.tag == 7) {
        for (u32 i = 0; i < n; i++) out.push_back(f.tag == 6 ? alaw_d(d[i]) : ulaw_d(d[i]));
    } else {
        Fmt o; std::vector<u8> pcm;
        decode_adpcm(f.tag, f.ch, f.rate, f.align, d, n, o, &pcm);
        out.resize(pcm.size() / 2);
        memcpy(out.data(), pcm.data(), pcm.size());
    }
}

void enc_ima(const WF& f, const s16* s, u8* o, int* ix) {
    int ch = f.ch;
    memset(o, 0, f.align);
    for (int c = 0; c < ch; c++) {
        int pred = s[c];
        memcpy(o + 4 * c, &s[c], 2); o[4 * c + 2] = ix[c];
        for (u32 k = 0; k + 1 < f.spb; k++) {
            int st = steps[ix[c]], diff = s[(k + 1) * ch + c] - pred, nib = 0, dl = st >> 3;
            if (diff < 0) { nib = 8; diff = -diff; }
            if (diff >= st) { nib |= 4; diff -= st; dl += st; }
            if (diff >= st >> 1) { nib |= 2; diff -= st >> 1; dl += st >> 1; }
            if (diff >= st >> 2) { nib |= 1; dl += st >> 2; }
            pred = c16(pred + (nib & 8 ? -dl : dl));
            ix[c] = std::clamp(ix[c] + idx[nib & 7], 0, 88);
            o[4 * ch + ((k / 8) * ch + c) * 4 + (k % 8) / 2] |= nib << ((k & 1) * 4);
        }
    }
}
void enc_ms(const WF& f, const s16* s, u8* o) {
    static const int adapt[16] = {230,230,230,230,307,409,512,614,768,614,512,409,307,230,230,230};
    int ch = f.ch, s1[2], s2[2], dl[2];
    memset(o, 0, f.align);
    for (int c = 0; c < ch; c++) {
        s2[c] = s[c]; s1[c] = s[ch + c];
        dl[c] = std::max(16, abs(s1[c] - s2[c]) / 4);
        s16 v = dl[c];
        memcpy(o + ch + 2 * c, &v, 2); memcpy(o + 3 * ch + 2 * c, &s[ch + c], 2); memcpy(o + 5 * ch + 2 * c, &s[c], 2);
    }
    for (u32 i = 2 * ch; i < f.spb * ch; i++) {
        int c = i % ch, e = s[i] - s1[c];
        int q = std::clamp((e + (e < 0 ? -dl[c] / 2 : dl[c] / 2)) / dl[c], -8, 7), nib = q & 15;
        s2[c] = s1[c]; s1[c] = c16(s1[c] + q * dl[c]);
        dl[c] = std::clamp(adapt[nib] * dl[c] / 256, 16, 1 << 20);
        u32 k = i - 2 * ch;
        o[7 * ch + k / 2] |= nib << ((k & 1) ? 0 : 4);
    }
}

struct Stream {
    WF s, d;
    int drv;
    double phase = 0;  // resampler position relative to the current block
    int ix[2] = {};
};
std::map<u32, Stream> streams;
u32 next_h = 0x6100;

// drivers: 0 PCM converter, 1 MS ADPCM, 2 IMA ADPCM, 3 G.711
struct Drv { u16 pid; u32 sup; const char *sname, *name; std::vector<u16> tags; };
const Drv drvs[] = {
    {38, 2, "MS-PCM", "Microsoft PCM Converter", {1}},
    {33, 1, "MS-ADPCM", "Microsoft ADPCM CODEC", {1, 2}},
    {34, 1, "IMA ADPCM", "Microsoft IMA ADPCM CODEC", {1, 0x11}},
    {37, 1, "CCITT G.711", "Microsoft CCITT G.711 A-Law and u-Law CODEC", {1, 6, 7}},
};
constexpr int NDRV = 4;
constexpr u32 DID = 0x6000, DH = 0x6080;
int drv_of(u32 h) {
    if (h >= DID && h < DID + NDRV) return h - DID;
    if (h >= DH && h < DH + NDRV) return h - DH;
    auto it = streams.find(h);
    return it == streams.end() ? -1 : it->second.drv;
}
int pick(const WF& s, const WF& d) {
    u16 t = s.pcm() ? d.tag : s.tag;
    return t == 1 ? 0 : t == 2 ? 1 : t == 0x11 ? 2 : 3;
}
const char* tag_name(u16 t) { return t == 1 ? "PCM" : t == 2 ? "Microsoft ADPCM" : t == 0x11 ? "IMA ADPCM" : t == 6 ? "CCITT A-Law" : "CCITT u-Law"; }
std::vector<WF> std_fmts(u16 tag, int drv) {
    std::vector<WF> v;
    for (u32 r : {8000, 11025, 22050, 44100}) for (u16 b : {8, 16}) {
        if (b == 8 && !(tag == 1 && drv == 0)) continue;
        for (u16 c : {1, 2}) v.push_back(make_wf(tag, c, r, b));
    }
    return v;
}
void fmt_desc(u32 p, const WF& f) {
    char b[128];
    snprintf(b, sizeof b, "%u.%03u kHz, %u Bit, %s", f.rate / 1000, f.rate % 1000, f.bits, f.ch == 1 ? "Mono" : "Stereo");
    gstrcpy(p, b, 128);
}

u32 size_for(const WF& from, const WF& to, u32 n) {
    u64 blocks = (u64(n) + from.align - 1) / from.align;
    u64 frames = blocks * from.spb;
    if (from.rate != to.rate) frames = (frames * to.rate + from.rate - 1) / from.rate + 1;
    return u32(std::min<u64>(((frames + to.spb - 1) / to.spb) * to.align, 0x7FFFFFFF));
}

void convert(Stream& st, const u8* src, u32 sn, u8* dst, u32 dn, u32 fl, u32& used, u32& made) {
    const WF &s = st.s, &d = st.d;
    used = made = 0;
    if (fl & 0x10) { st.phase = 0; st.ix[0] = st.ix[1] = 0; }
    bool partial = !s.pcm() && !(fl & 4);
    u32 in = partial ? sn : sn - sn % s.align;
    std::vector<s16> pcm;
    if (!d.pcm()) {  // encode
        u32 blocks = std::min(in / s.align / d.spb, dn / d.align);
        bool tail = (fl & 0x20) && !(fl & 4) && d.spb > 1 && in / s.align > blocks * d.spb && blocks < dn / d.align;
        u32 frames = blocks * d.spb + (tail ? in / s.align - blocks * d.spb : 0);
        decode(s, src, frames * s.align, pcm);
        if (tail) { blocks++; pcm.resize(size_t(blocks) * d.spb * d.ch, pcm.empty() ? 0 : pcm.back()); }
        for (u32 b = 0; b < blocks; b++) {
            const s16* p = &pcm[size_t(b) * d.spb * d.ch]; u8* o = dst + size_t(b) * d.align;
            if (d.tag == 2) enc_ms(d, p, o);
            else if (d.tag == 0x11) enc_ima(d, p, o, st.ix);
            else for (int c = 0; c < d.ch; c++) o[c] = d.tag == 6 ? alaw_e(p[c]) : ulaw_e(p[c]);
        }
        used = frames * s.align; made = blocks * d.align;
        return;
    }
    u32 cap = dn / d.align;
    if (s.rate == d.rate) {
        u32 blocks = std::min(in / s.align, cap / s.spb);
        bool tail = partial && in % s.align && blocks == in / s.align && (u64(blocks) + 1) * s.spb <= cap;
        if (!tail && partial && in % s.align && blocks == in / s.align) {
            decode(s, src, in, pcm);
            tail = pcm.size() / s.ch <= cap;
        }
        if (!tail) in = blocks * s.align;
    }
    decode(s, src, in, pcm);
    u32 n = u32(pcm.size() / s.ch);
    auto put = [&](int l, int r) {
        u8* o = dst + made;
        int v[2] = {l, r};
        if (d.ch == 1 && s.ch == 2) v[0] = (l + r) / 2;
        for (int c = 0; c < d.ch; c++) {
            if (d.bits == 16) { s16 x = s16(v[c]); memcpy(o + 2 * c, &x, 2); }
            else o[c] = u8((v[c] >> 8) + 128);
        }
        made += d.align;
    };
    auto L = [&](u32 i) -> int { return pcm[i * s.ch]; };
    auto R = [&](u32 i) -> int { return pcm[i * s.ch + s.ch - 1]; };
    if (s.rate == d.rate) {
        for (u32 i = 0; i < n && i < cap; i++) put(L(i), R(i));
        used = in;
        return;
    }
    double step = double(s.rate) / d.rate, p = st.phase;
    u32 k = 0;
    for (; k < cap && p < n; k++, p += step) {
        u32 i = u32(p), j = std::min(i + 1, n - 1); double f = p - i;
        put(int(L(i) + (L(j) - L(i)) * f), int(R(i) + (R(j) - R(i)) * f));
    }
    u32 c = std::min<u32>(u32(p), n);
    st.phase = p - c;
    used = c * s.align;
}
}  // namespace

#define A(n, c) API("msacm32.dll", n, c)
#define ST(s) auto it_ = streams.find(a[0]); if (it_ == streams.end()) return MM_INVALHANDLE; Stream& s = it_->second;

A(acmGetVersion, 0) { return 0x04000000; }

A(acmMetrics, 3) {
    if (!gok(a[2])) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    u32 v;
    switch (a[1]) {
        case 1: v = NDRV; break;
        case 2: v = NDRV - 1; break;
        case 3: v = 1; break;
        case 4: case 5: case 6: case 20: case 21: case 22: case 23: case 24: case 51: v = 0; break;
        case 30: case 31: v = 0xFFFFFFFF; break;
        case 50:
            v = dv < 0 ? 50 : 18;
            if (dv >= 0) for (u16 t : drvs[dv].tags) v = std::max(v, fmt_size(t));
            break;
        case 100: if (dv < 0) return MM_INVALHANDLE; v = drvs[dv].sup; break;
        case 101: if (dv < 0) return MM_INVALHANDLE; v = dv + 1; break;
        default: return MM_NOTSUPPORTED;
    }
    w32(a[2], v);
    return 0;
}

A(acmDriverEnum, 3) {
    if (!a[0]) return MM_INVALPARAM;
    for (int i = 0; i < NDRV; i++) if (!guest_call(a[0], {DID + i, a[1], drvs[i].sup})) break;
    return 0;
}
A(acmDriverDetailsA, 3) {
    int i = drv_of(a[0]);
    if (i < 0) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    u8 b[920] = {};
    u32 v[10] = {920, fourcc("audc"), 0, 1u | u32(drvs[i].pid) << 16, 0x04000000, 0x04000000, drvs[i].sup, u32(drvs[i].tags.size()), 0, 0};
    memcpy(b, v, 40);
    strcpy((char*)b + 40, drvs[i].sname); strcpy((char*)b + 72, drvs[i].name);
    memcpy(MEM + a[1], b, std::min<u32>(r32(a[1]), 920));
    return 0;
}
A(acmDriverOpen, 3) {
    int i = drv_of(a[1]);
    if (i < 0) return MM_INVALHANDLE;
    if (!gok(a[0])) return MM_INVALPARAM;
    w32(a[0], DH + i);
    return 0;
}
A(acmDriverClose, 2) { return drv_of(a[0]) < 0 ? MM_INVALHANDLE : 0; }
A(acmDriverID, 3) {
    int i = drv_of(a[0]);
    if (i < 0) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], DID + i);
    return 0;
}
A(acmDriverMessage, 4) { return MM_NOTSUPPORTED; }
A(acmDriverPriority, 3) { return 0; }
A(acmDriverAddA, 5) {
    if ((a[4] & 7) == 4) { put32(a[0], DID + 0x40); return 0; }  // notification window
    put32(a[0], 0);
    return MM_NOTSUPPORTED;
}
A(acmDriverRemove, 2) { return 0; }

static void put_tag(u32 p, int dv, u32 ix) {
    u16 t = drvs[dv].tags[ix];
    w32(p + 4, ix); w32(p + 8, t); w32(p + 12, fmt_size(t)); w32(p + 16, drvs[dv].sup);
    w32(p + 20, u32(std_fmts(t, dv).size()));
    gstrcpy(p + 24, tag_name(t), 48);
}
A(acmFormatTagDetailsA, 3) {
    u32 p = a[1];
    if (!gok(p)) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    switch (a[2] & 15) {
        case 0:
            if (dv < 0) return MM_INVALHANDLE;
            if (r32(p + 4) >= drvs[dv].tags.size()) return E_NOPE;
            put_tag(p, dv, r32(p + 4));
            return 0;
        case 1:
            for (int i = 0; i < NDRV; i++) if (dv < 0 || dv == i)
                for (u32 k = 0; k < drvs[i].tags.size(); k++) if (drvs[i].tags[k] == r32(p + 8)) { put_tag(p, i, k); return 0; }
            return E_NOPE;
        case 2:
            if (dv < 0) put_tag(p, 1, 1); else put_tag(p, dv, u32(drvs[dv].tags.size()) - 1);
            return 0;
    }
    return MM_INVALFLAG;
}
A(acmFormatTagEnumA, 5) {
    if (!gok(a[1]) || !a[2]) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    for (int i = 0; i < NDRV; i++) if (dv < 0 || dv == i)
        for (u32 k = (dv < 0 && i) ? 1 : 0; k < drvs[i].tags.size(); k++) {
            put_tag(a[1], i, k);
            if (!guest_call(a[2], {DID + i, a[1], a[3], drvs[i].sup})) return 0;
        }
    return 0;
}
static int drv_for_tag(u32 t) { return t == 1 ? 0 : t == 2 ? 1 : t == 0x11 ? 2 : 3; }
A(acmFormatDetailsA, 3) {
    u32 p = a[1];
    if (!gok(p) || !gok(r32(p + 16))) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    WF f;
    if ((a[2] & 15) == 1) {
        if (!read_wf(r32(p + 16), f)) return E_NOPE;
        w32(p + 8, f.tag);
    } else {
        u32 t = r32(p + 8);
        if (!known(t)) return E_NOPE;
        if (dv < 0) dv = drv_for_tag(t);
        auto v = std_fmts(t, dv);
        if (r32(p + 4) >= v.size()) return E_NOPE;
        f = v[r32(p + 4)];
        if (r32(p + 20) < fmt_size(f.tag)) return MM_INVALPARAM;
        write_wf(r32(p + 16), f, r32(p + 20));
    }
    w32(p + 12, drvs[dv < 0 ? drv_for_tag(f.tag) : dv].sup);
    fmt_desc(p + 24, f);
    return 0;
}
A(acmFormatEnumA, 5) {
    u32 p = a[1], fl = a[4];
    if (!gok(p) || !gok(r32(p + 16)) || !a[2]) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    u32 w = r32(p + 16), cap = r32(p + 20);
    u16 tag = r16(w), ch = r16(w + 2), bits = r16(w + 14); u32 rate = r32(w + 4);
    WF ref;
    bool conv = fl & 0x300000;
    if (conv && !read_wf(w, ref)) return E_NOPE;
    for (int i = 0; i < NDRV; i++) if (dv < 0 || dv == i)
        for (u32 k = (dv < 0 && i && !conv) ? 1 : 0; k < drvs[i].tags.size(); k++) {
            auto v = std_fmts(drvs[i].tags[k], i);
            for (u32 x = 0; x < v.size(); x++) {
                WF& f = v[x];
                if (((fl & 0x10000) && f.tag != tag) || ((fl & 0x20000) && f.ch != ch) || ((fl & 0x40000) && f.rate != rate) || ((fl & 0x80000) && f.bits != bits)) continue;
                if (conv && (!can(ref, f) || pick(ref, f) != i)) continue;
                if (cap < fmt_size(f.tag)) continue;
                w32(p + 4, x); w32(p + 8, f.tag); w32(p + 12, drvs[i].sup);
                write_wf(w, f, cap); fmt_desc(p + 24, f);
                if (!guest_call(a[2], {DID + i, p, a[3], drvs[i].sup})) return 0;
            }
        }
    return 0;
}
A(acmFormatSuggest, 5) {
    u32 s = a[1], d = a[2], cap = a[3], fl = a[4];
    if (!gok(s) || !gok(d)) return MM_INVALPARAM;
    int dv = a[0] ? drv_of(a[0]) : -1;
    if (a[0] && dv < 0) return MM_INVALHANDLE;
    WF src;
    if (!read_wf(s, src)) { TRACE("acm: cannot suggest for format 0x%x", r16(s)); return E_NOPE; }
    u16 tag = (fl & 0x10000) ? r16(d) : (src.pcm() && dv > 0) ? drvs[dv].tags[1] : 1;
    u16 ch = (fl & 0x20000) ? r16(d + 2) : src.ch;
    u32 rate = (fl & 0x40000) ? r32(d + 4) : src.rate;
    u16 bits = (fl & 0x80000) ? r16(d + 14) : (src.pcm() ? src.bits : 16);
    if (!known(tag) || ch < 1 || ch > 2 || rate < 100 || rate > 200000) return E_NOPE;
    if (tag == 1 && bits != 8 && bits != 16) return E_NOPE;
    WF dst = make_wf(tag, ch, rate, bits);
    if (!can(src, dst) || (dv >= 0 && pick(src, dst) != dv)) return E_NOPE;
    if (cap < fmt_size(tag)) return MM_INVALPARAM;
    write_wf(d, dst, cap);
    return 0;
}
A(acmFormatChooseA, 1) { return E_CANCEL; }
A(acmFilterChooseA, 1) { return E_CANCEL; }
A(acmFilterDetailsA, 3) { return E_NOPE; }
A(acmFilterTagDetailsA, 3) { return E_NOPE; }
A(acmFilterEnumA, 5) { return 0; }
A(acmFilterTagEnumA, 5) { return 0; }

A(acmStreamOpen, 8) {
    u32 fl = a[7];
    if (!gok(a[2]) || !gok(a[3])) return MM_INVALPARAM;
    if (!(fl & 1) && !gok(a[0])) return MM_INVALPARAM;
    if (!(fl & 1)) w32(a[0], 0);
    int dv = a[1] ? drv_of(a[1]) : -1;
    if (a[1] && dv < 0) return MM_INVALHANDLE;
    if (a[4]) return E_NOPE;
    Stream st;
    if (!read_wf(a[2], st.s) || !read_wf(a[3], st.d) || !can(st.s, st.d)) {
        TRACE("acm: cannot convert 0x%x -> 0x%x", r16(a[2]), r16(a[3]));
        return E_NOPE;
    }
    st.drv = pick(st.s, st.d);
    if (dv >= 0 && dv != st.drv) return E_NOPE;
    if (fl & 1) return 0;
    u32 h = next_h += 4;
    streams[h] = st;
    w32(a[0], h);
    return 0;
}
A(acmStreamClose, 2) { return streams.erase(a[0]) ? 0 : MM_INVALHANDLE; }
A(acmStreamReset, 2) { ST(s) s.phase = 0; return 0; }
A(acmStreamMessage, 4) { ST(s) (void)s; return MM_NOTSUPPORTED; }
A(acmStreamSize, 4) {
    ST(s)
    if (!gok(a[2])) return MM_INVALPARAM;
    if (!a[1]) { w32(a[2], 0); return MM_INVALPARAM; }
    u32 v;
    if ((a[3] & 15) == 0) v = size_for(s.s, s.d, a[1]);
    else if ((a[3] & 15) == 1) {
        // Largest source size whose output fits in a[1] bytes.
        u64 frames = u64(a[1] / s.d.align) * s.d.spb;
        if (s.s.rate != s.d.rate) frames = frames * s.s.rate / s.d.rate;
        v = u32(frames / s.s.spb * s.s.align);
    } else return MM_INVALFLAG;
    w32(a[2], v);
    return v ? 0 : E_NOPE;
}
A(acmStreamPrepareHeader, 3) {
    ST(s) (void)s;
    if (!gok(a[1]) || r32(a[1]) < 44) return MM_INVALPARAM;
    w32(a[1] + 4, (r32(a[1] + 4) & 0xFFFF) | H_PREP);
    return 0;
}
A(acmStreamUnprepareHeader, 3) {
    ST(s) (void)s;
    if (!gok(a[1]) || r32(a[1]) < 44) return MM_INVALPARAM;
    if (!(r32(a[1] + 4) & H_PREP)) return E_UNPREP;
    w32(a[1] + 4, r32(a[1] + 4) & ~H_PREP);
    return 0;
}
A(acmStreamConvert, 3) {
    ST(s)
    u32 h = a[1];
    if (!gok(h) || r32(h) < 44) return MM_INVALPARAM;
    if (!(r32(h + 4) & H_PREP)) return E_UNPREP;
    u32 src = r32(h + 12), sn = r32(h + 16), dst = r32(h + 28), dn = r32(h + 32);
    if ((sn && !gok(src)) || (dn && !gok(dst))) return MM_INVALPARAM;
    u32 used = 0, made = 0;
    if (sn && dn) {
        if (src < dst + dn && dst < src + sn) {
            std::vector<u8> tmp(MEM + src, MEM + src + sn);
            convert(s, tmp.data(), sn, MEM + dst, dn, a[2], used, made);
        } else convert(s, MEM + src, sn, MEM + dst, dn, a[2], used, made);
    }
    w32(h + 20, used); w32(h + 36, made);
    w32(h + 4, r32(h + 4) | H_DONE);
    return 0;
}

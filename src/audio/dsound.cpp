#include "audio.h"
#include <unordered_map>

using namespace aud;

namespace {

enum : u32 {
    DS_OK = 0,
    E_NOINTERFACE = 0x80004002, E_INVALIDARG = 0x80070057, E_OUTOFMEMORY = 0x8007000E, E_NOTIMPL = 0x80004001,
    DSERR_CONTROLUNAVAIL = 0x8878001E, DSERR_INVALIDCALL = 0x88780032, DSERR_PRIOLEVELNEEDED = 0x88780046,
    DSERR_BADFORMAT = 0x88780064, DSERR_ALREADYINITIALIZED = 0x88780082, DSERR_NOAGGREGATION = 0x80040110,
    DSERR_OBJECTNOTFOUND = 0x88781161,
};
enum : u32 { CAPS_PRIMARY = 1, CAPS_STATIC = 2, CAPS_HW = 4, CAPS_SW = 8, CAPS_3D = 0x10, CAPS_MUTEMAX = 0x20000 };
enum : u32 { IID_UNK = 0, IID_DS = 0x279AFA83, IID_DS8 = 0xC50A7E93, IID_DSB = 0x279AFA85, IID_DSB8 = 0x6825A449,
             IID_NOTIFY = 0xB0210783, IID_LISTENER = 0x279AFA84, IID_3D = 0x279AFA86, IID_KS = 0x31EFAC30 };
constexpr u32 DSERR_NODRIVER = 0x88780078, E_PROPNOTFOUND = 0x80070490;

struct V3 { float x = 0, y = 0, z = 0; };
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float vlen(V3 a) { return sqrtf(dot(a, a)); }
V3 norm(V3 a) { float l = vlen(a); return l > 1e-12f && std::isfinite(l) ? V3{a.x / l, a.y / l, a.z / l} : V3{}; }
V3 v3(const Args& a, int i) { return {a.f(i), a.f(i + 1), a.f(i + 2)}; }
void putv(u32 p, V3 v) { if (gok(p)) wr<V3>(p, v); }

struct Listener { u32 size = 64; V3 pos, vel, front{0, 0, 1}, top{0, 1, 0}; float dist = 1, rolloff = 1, doppler = 1; };
struct Params3D { u32 size = 64; V3 pos, vel; u32 cin = 360, cout = 360; V3 cone{0, 0, 1}; s32 coutvol = 0; float dmin = 1, dmax = 1e9f; u32 mode = 0; };
static_assert(sizeof(Listener) == 64 && sizeof(Params3D) == 64);

struct Storage {
    u32 mem, bytes;
    Storage(u32 n, const Fmt& f) : mem(galloc(n + 16)), bytes(n) { if (mem && f.bits == 8) memset(MEM + mem, 0x80, n); }
    ~Storage() { if (mem) gfree(mem); }
};

struct Dev {
    u32 id, obj, refs = 1, coop = 1, speaker = 4 | (20 << 16);
    u32 primary = 0;
    bool inited = true;
    Fmt pfmt;
    s32 vol = 0, pan = 0;
    Listener lis;
};

enum { IF_BUF, IF_NOTIFY, IF_3D, IF_LIS, IF_KS, IF_N };
struct Buf {
    u32 id;
    std::shared_ptr<Dev> dev;
    u32 obj[IF_N] = {}, refs[IF_N] = {};
    u32 flags = 0;
    bool primary = false, locked_primary = false;
    std::shared_ptr<Storage> st;
    Fmt fmt;
    VoiceP v;
    s32 vol = 0, pan = 0;
    u32 freq = 0;
    bool playing = false, loop = false;
    u32 rest = 0;  // frame position while stopped
    u64 notified = 0;  // absolute byte position up to which notifications fired
    struct N { u32 off, ev; };
    std::vector<N> notes;
    Params3D p3;
    ~Buf() { voice_free(v); }  // detach from the mixer before storage goes away
};

std::unordered_map<u32, std::shared_ptr<Dev>>& devs = *new std::unordered_map<u32, std::shared_ptr<Dev>>;
std::unordered_map<u32, std::unique_ptr<Buf>>& bufs = *new std::unordered_map<u32, std::unique_ptr<Buf>>;
u32 next_id = 1;
u32 vt_dev, vt_buf, vt_notify, vt_3d, vt_lis, vt_ks;

Dev* dev_of(u32 o) { if (!gok(o)) return nullptr; auto it = devs.find(com_id(o)); return it == devs.end() ? nullptr : it->second.get(); }
Buf* buf_of(u32 o) { if (!gok(o)) return nullptr; auto it = bufs.find(com_id(o)); return it == bufs.end() ? nullptr : it->second.get(); }

float db(s32 v) { return v <= -10000 ? 0.f : v >= 0 ? 1.f : powf(10.f, v / 2000.f); }
void gains(s32 vol, s32 pan, float& l, float& r) {
    l = db(vol - std::max(pan, 0));
    r = db(vol + std::min(pan, 0));
}

bool audible(Buf* b) { return !b->primary || b->dev->coop == 4 || b->locked_primary; }

void apply(Buf* b) {
    float l, r, ml, mr;
    double rate = b->freq;
    gains(b->vol, b->pan, l, r);
    if (!b->primary) {
        gains(b->dev->vol, b->dev->pan, ml, mr);
        if ((b->flags & CAPS_3D) && b->p3.mode != 2) {
            const Listener& L = b->dev->lis;
            const Params3D& P = b->p3;
            V3 rel = P.mode == 1 ? P.pos : P.pos - L.pos;
            V3 right = P.mode == 1 ? V3{1, 0, 0} : norm(cross(L.top, L.front));
            float d = vlen(rel), g = db(b->vol);
            if (std::isfinite(d) && d > 0) {
                float dmin = std::max(P.dmin, 1e-6f), dmax = std::max(P.dmax, dmin);
                float dc = std::clamp(d, dmin, dmax);
                float att = dmin / (dmin + std::max(L.rolloff, 0.f) * (dc - dmin));
                if ((b->flags & CAPS_MUTEMAX) && d >= dmax) att = 0;
                g *= att;
                float x = std::clamp(dot(rel, right) / d, -1.f, 1.f);
                l = g * (x > 0 ? 1 - 0.8f * x : 1);
                r = g * (x < 0 ? 1 + 0.8f * x : 1);
                // Doppler
                if (L.doppler > 0 && L.dist > 0) {
                    V3 dir = norm(rel);
                    float vs = dot(P.vel, dir), vl = P.mode == 1 ? 0 : dot(L.vel, dir);
                    float k = L.dist * L.doppler;
                    float c = 343.f;
                    vs = std::clamp(vs * k, -c / 2, c / 2); vl = std::clamp(vl * k, -c / 2, c / 2);
                    if (std::isfinite(vs) && std::isfinite(vl)) rate *= (c + vl) / (c + vs);
                }
            } else l = r = g;
        }
        l *= ml; r *= mr;
    }
    if (!audible(b)) l = r = 0;
    MixLock g(mix_mutex());
    b->v->gl = l; b->v->gr = r;
    if (b->v->rate != rate) b->v->set_rate(rate, now_us());
}
void apply_all(Dev* d) { for (auto& [id, b] : bufs) if (b->dev.get() == d) apply(b.get()); }

u32 frames(Buf* b) { return b->st->bytes / b->fmt.align(); }
u32 bytes(Buf* b) { return frames(b) * b->fmt.align(); }

u64 abs_bytes(Buf* b, u64 t) { return u64(b->v->pos(t)) * b->fmt.align(); }

void fire(Buf* b, u64 from, u64 to) {
    u64 n = bytes(b);
    if (to <= from || !n) return;
    for (auto& e : b->notes) {
        if (e.off == 0xFFFFFFFF) continue;
        u64 o = e.off % n;
        u64 first = from - from % n + o;
        if (first <= from) first += n;
        if (first <= to) event_set(e.ev);
    }
}
void fire_stop(Buf* b) { for (auto& e : b->notes) if (e.off == 0xFFFFFFFF) event_set(e.ev); }

// Bring guest-side state up to date.
void sync(Buf* b, u64 t) {
    if (!b->playing) return;
    u64 now;
    bool ended;
    {
        MixLock g(mix_mutex());
        now = abs_bytes(b, t);
        ended = !b->v->active(t);
        if (ended) { b->v->playing = false; b->v->apos = b->v->len; b->v->atime = t; }
    }
    if (!b->notes.empty()) fire(b, b->notified, now);
    b->notified = std::max(b->notified, now);
    if (ended) { b->playing = false; b->notified = 0; b->rest = 0; fire_stop(b); }
}

u32 play_cursor(Buf* b, u64 t) {
    if (!b->playing) return b->rest * b->fmt.align();
    MixLock g(mix_mutex());
    return u32(abs_bytes(b, t) % bytes(b));
}
u32 write_cursor(Buf* b, u32 play) {
    if (!b->playing) return play;
    u32 lead = std::max<u32>(1, u32(b->v->rate * 0.015));
    lead = std::min(lead, std::max<u32>(1, frames(b) / 2));
    return (play + lead * b->fmt.align()) % bytes(b);
}

void set_storage(Buf* b, std::shared_ptr<Storage> st, const Fmt& f) {
    voice_free(b->v);
    b->st = std::move(st);
    b->fmt = f;
    b->v = voice_new(f, BUS_DSOUND);
    b->playing = false; b->notified = 0; b->rest = 0;
    MixLock g(mix_mutex());
    b->v->data = MEM + b->st->mem;
    b->v->len = frames(b);
}

std::shared_ptr<Storage> primary_storage(const Fmt& f) {
    u32 n = f.rate > 30000 ? 16384 : 8192;  // multiple of 16 frames, as eacsnd requires
    return std::make_shared<Storage>(n * f.align(), f);
}

Buf* new_buf(Dev* d) {
    auto b = std::make_unique<Buf>();
    b->id = next_id++;
    b->dev = devs[d->id];
    b->obj[IF_BUF] = com_new(vt_buf, b->id);
    b->refs[IF_BUF] = 1;
    Buf* p = b.get();
    bufs[p->id] = std::move(b);
    return p;
}
void destroy(Buf* b) {
    for (u32 o : b->obj) if (o) w32(o + 4, 0);  // shell stays allocated so stale calls fail cleanly
    if (b->primary && b->dev->primary == b->id) b->dev->primary = 0;
    u32 id = b->id;
    bufs.erase(id);
}
int iface(Buf* b, u32 o) { for (int i = 0; i < IF_N; i++) if (b->obj[i] == o) return i; return 0; }

u32 iid(u32 p) { return r32(p); }

u32 buf_qi(const Args& a) {
    Buf* b = buf_of(a[0]);
    if (!b || !gok(a[1]) || !gok(a[2])) return E_INVALIDARG;
    int k = -1;
    switch (iid(a[1])) {
        case IID_UNK: case IID_DSB: k = IF_BUF; break;
        case IID_DSB8: if (!b->primary) k = IF_BUF; break;
        case IID_NOTIFY: k = IF_NOTIFY; break;
        case IID_3D: if (!b->primary) k = IF_3D; break;
        case IID_LISTENER: if (b->primary) k = IF_LIS; break;
        case IID_KS: k = IF_KS; break;
    }
    if (k < 0) { TRACE("dsound: no interface %s", guid_str(a[1]).c_str()); w32(a[2], 0); return E_NOINTERFACE; }
    if (k == IF_3D && !(b->flags & CAPS_3D)) { b->flags |= CAPS_3D; apply(b); }
    if (!b->obj[k]) b->obj[k] = com_new(k == IF_NOTIFY ? vt_notify : k == IF_3D ? vt_3d : k == IF_KS ? vt_ks : vt_lis, b->id);
    b->refs[k]++;
    w32(a[2], b->obj[k]);
    return DS_OK;
}
u32 buf_addref(const Args& a) { Buf* b = buf_of(a[0]); return b ? ++b->refs[iface(b, a[0])] : 0; }
u32 buf_release(const Args& a) {
    Buf* b = buf_of(a[0]);
    if (!b) return 0;
    int k = iface(b, a[0]);
    u32 r = b->refs[k] ? --b->refs[k] : 0;
    for (u32 x : b->refs) if (x) return r;
    destroy(b);
    return 0;
}
#define UNK {"QueryInterface", 2, buf_qi}, {"AddRef", 0, buf_addref}, {"Release", 0, buf_release}
#define BM(name, n, ...) {#name, n, [](const Args& a) -> u32 { Buf* b = buf_of(a[0]); if (!b) return E_INVALIDARG; __VA_ARGS__ }}
#define DM(name, n, ...) {#name, n, [](const Args& a) -> u32 { Dev* d = dev_of(a[0]); if (!d) return E_INVALIDARG; __VA_ARGS__ }}
#define NEED(i) if (!gok(a[i])) return E_INVALIDARG;

void build() {
    if (vt_dev) return;
    vt_dev = com_vtable("IDirectSound", {
        DM(QueryInterface, 2, NEED(1) NEED(2)
            u32 i = iid(a[1]);
            if (i == IID_UNK || i == IID_DS || i == IID_DS8) { d->refs++; w32(a[2], d->obj); return DS_OK; }
            w32(a[2], 0); return E_NOINTERFACE;),
        DM(AddRef, 0, return ++d->refs;),
        {"Release", 0, [](const Args& a) -> u32 {
            Dev* d = dev_of(a[0]);
            if (!d) return 0;
            if (--d->refs) return d->refs;
            std::vector<Buf*> mine;
            for (auto& [id, b] : bufs) if (b->dev.get() == d) mine.push_back(b.get());
            for (Buf* b : mine) destroy(b);
            w32(d->obj + 4, 0);
            devs.erase(d->id);
            return 0;
        }},
        DM(CreateSoundBuffer, 3, NEED(1) NEED(2)
            w32(a[2], 0);
            if (a[3]) return DSERR_NOAGGREGATION;
            u32 desc = a[1], sz = r32(desc), fl = r32(desc + 4), n = r32(desc + 8), wf = r32(desc + 16);
            if (sz < 20) return E_INVALIDARG;
            if (fl & CAPS_PRIMARY) {
                auto it = bufs.find(d->primary);
                if (it != bufs.end()) { it->second->refs[IF_BUF]++; w32(a[2], it->second->obj[IF_BUF]); return DS_OK; }
                auto st = primary_storage(d->pfmt);
                if (!st->mem) return E_OUTOFMEMORY;
                Buf* b = new_buf(d);
                b->primary = true; b->flags = fl; b->freq = d->pfmt.rate; b->vol = d->vol; b->pan = d->pan;
                set_storage(b, st, d->pfmt);
                d->primary = b->id;
                apply(b);
                w32(a[2], b->obj[IF_BUF]);
                return DS_OK;
            }
            if (!gok(wf)) return E_INVALIDARG;
            Fmt f;
            if (!parse_gfmt(wf, f)) { logf("dsound: unsupported format tag 0x%x", r16(wf)); return DSERR_BADFORMAT; }
            if (n < f.align() || n > 0x0FFFFFFF) return E_INVALIDARG;
            auto st = std::make_shared<Storage>(n, f);
            if (!st->mem) return E_OUTOFMEMORY;
            Buf* b = new_buf(d);
            b->flags = fl; b->freq = f.rate;
            set_storage(b, st, f);
            apply(b);
            w32(a[2], b->obj[IF_BUF]);
            return DS_OK;),
        DM(GetCaps, 1, NEED(1)
            u32 p = a[1], sz = std::min<u32>(r32(p), 96);
            if (sz < 8) return E_INVALIDARG;
            u32 c[24] = {r32(p), 0x0F1F, 100, 100000, 1};
            c[20] = 4096; c[21] = 5;
            memcpy(MEM + p, c, sz);
            return DS_OK;),
        DM(DuplicateSoundBuffer, 2, NEED(2)
            Buf* o = buf_of(a[1]);
            if (!o) return E_INVALIDARG;
            if (o->primary) return DSERR_INVALIDCALL;
            Buf* b = new_buf(d);
            b->flags = o->flags; b->freq = o->freq; b->vol = o->vol; b->pan = o->pan; b->p3 = o->p3;
            set_storage(b, o->st, o->fmt);
            apply(b);
            w32(a[2], b->obj[IF_BUF]);
            return DS_OK;),
        DM(SetCooperativeLevel, 2,
            if (a[2] < 1 || a[2] > 4) return E_INVALIDARG;
            d->coop = a[2];
            apply_all(d);
            return DS_OK;),
        DM(Compact, 0, return DS_OK;),
        DM(GetSpeakerConfig, 1, NEED(1) w32(a[1], d->speaker); return DS_OK;),
        DM(SetSpeakerConfig, 1, d->speaker = a[1]; return DS_OK;),
        DM(Initialize, 1, if (d->inited) return DSERR_ALREADYINITIALIZED; d->inited = true; return DS_OK;),
        DM(VerifyCertification, 1, NEED(1) w32(a[1], 0); return DS_OK;),
    });

    vt_buf = com_vtable("IDirectSoundBuffer", {
        UNK,
        BM(GetCaps, 1, NEED(1)
            u32 p = a[1];
            u32 fl = b->flags & ~(CAPS_HW | CAPS_SW);
            fl |= b->primary || (b->flags & CAPS_HW) ? CAPS_HW : CAPS_SW;
            w32(p + 4, fl); w32(p + 8, b->st->bytes); w32(p + 12, 4096); w32(p + 16, 5);
            return DS_OK;),
        BM(GetCurrentPosition, 2,
            u64 t = now_us();
            sync(b, t);
            u32 pc = play_cursor(b, t);
            put32(a[1], pc); put32(a[2], write_cursor(b, pc));
            return DS_OK;),
        BM(GetFormat, 3,
            if (!a[1]) { NEED(3) w32(a[3], 18); return DS_OK; }
            NEED(1)
            if (a[2] < 16) return E_INVALIDARG;
            u8 f[18]; store_fmt(f, b->fmt);
            u32 n = std::min<u32>(a[2], 18);
            memcpy(MEM + a[1], f, n);
            put32(a[3], n);
            return DS_OK;),
        BM(GetVolume, 1, NEED(1) w32(a[1], b->vol); return DS_OK;),
        BM(GetPan, 1, NEED(1) w32(a[1], b->pan); return DS_OK;),
        BM(GetFrequency, 1, NEED(1) w32(a[1], b->freq); return DS_OK;),
        BM(GetStatus, 1, NEED(1)
            sync(b, now_us());
            w32(a[1], b->playing ? (b->loop ? 5 : 1) : 0);
            return DS_OK;),
        BM(Initialize, 2, return DSERR_ALREADYINITIALIZED;),
        BM(Lock, 7, NEED(3) NEED(4)
            u32 off = a[1], n = a[2], fl = a[7], size = b->st->bytes;
            if (b->primary && !b->locked_primary) {
                if (b->dev->coop != 4) return DSERR_PRIOLEVELNEEDED;
                b->locked_primary = true; apply(b);
            }
            if (fl & 1) { u64 t = now_us(); sync(b, t); off = write_cursor(b, play_cursor(b, t)); }
            if (fl & 2) n = size;
            if (off >= size || !n || n > size) {
                w32(a[3], 0); w32(a[4], 0); put32(a[5], 0); put32(a[6], 0);
                return E_INVALIDARG;
            }
            u32 n1 = std::min(n, size - off), n2 = n - n1;
            w32(a[3], b->st->mem + off); w32(a[4], n1);
            put32(a[5], n2 ? b->st->mem : 0); put32(a[6], n2);
            return DS_OK;),
        BM(Play, 3,
            u64 t = now_us();
            sync(b, t);
            bool loop = b->primary || (a[3] & 1);
            MixLock g(mix_mutex());
            Voice& v = *b->v;
            if (b->playing) {
                if (loop != b->loop) {
                    double p = fmod(v.pos(t), double(v.len));
                    double m = fmod(v.mpos, double(v.len));
                    if (m > p + v.len / 2.0) m = p;
                    v.apos = p; v.atime = t; v.mpos = m; v.loop = loop;
                    b->notified = u64(p) * b->fmt.align();
                }
            } else {
                v.loop = loop;
                v.start(b->rest, t);
                b->notified = u64(b->rest) * b->fmt.align();
            }
            b->playing = true; b->loop = loop;
            return DS_OK;),
        BM(SetCurrentPosition, 1,
            if (b->primary) return DSERR_INVALIDCALL;
            if (a[1] >= b->st->bytes) return E_INVALIDARG;
            u64 t = now_us();
            sync(b, t);
            u32 f = std::min(a[1] / b->fmt.align(), frames(b) - 1);
            MixLock g(mix_mutex());
            if (b->playing) b->v->start(f, t);
            else { b->rest = f; b->v->mixing = false; }
            b->notified = u64(f) * b->fmt.align();
            return DS_OK;),
        BM(SetFormat, 1,
            if (!b->primary) return DSERR_INVALIDCALL;
            NEED(1)
            Fmt f;
            if (!parse_gfmt(a[1], f)) return DSERR_BADFORMAT;
            auto st = primary_storage(f);
            if (!st->mem) return E_OUTOFMEMORY;
            bool was = b->playing;
            b->dev->pfmt = f; b->freq = f.rate;
            set_storage(b, st, f);
            apply(b);
            if (was) {
                MixLock g(mix_mutex());
                b->v->loop = true; b->v->start(0, now_us()); b->playing = true;
            }
            return DS_OK;),
        BM(SetVolume, 1,
            s32 v = a.i(1);
            if (v < -10000 || v > 0) return E_INVALIDARG;
            b->vol = v;
            if (b->primary) { b->dev->vol = v; apply_all(b->dev.get()); } else apply(b);
            return DS_OK;),
        BM(SetPan, 1,
            s32 v = a.i(1);
            if (v < -10000 || v > 10000) return E_INVALIDARG;
            b->pan = v;
            if (b->primary) { b->dev->pan = v; apply_all(b->dev.get()); } else apply(b);
            return DS_OK;),
        BM(SetFrequency, 1,
            if (b->primary) return DSERR_CONTROLUNAVAIL;
            u32 f = a[1] ? a[1] : b->fmt.rate;
            if (f < 100 || f > 200000) return E_INVALIDARG;
            b->freq = f; apply(b);
            return DS_OK;),
        BM(Stop, 0,
            u64 t = now_us();
            sync(b, t);
            if (b->playing) {
                {
                    MixLock g(mix_mutex());
                    b->v->stop(t);
                    b->rest = u32(u64(b->v->apos) % b->v->len);
                }
                b->playing = false;
                fire_stop(b);
            }
            return DS_OK;),
        BM(Unlock, 4, return DS_OK;),
        BM(Restore, 0, return DS_OK;),
        BM(SetFX, 3, return a[1] ? u32(DSERR_CONTROLUNAVAIL) : u32(DS_OK);),
        BM(AcquireResources, 3, return DS_OK;),
        BM(GetObjectInPath, 4, put32(a[4], 0); return DSERR_OBJECTNOTFOUND;),
    });

    // No hardware property sets (EAX etc.).
    vt_ks = com_vtable("IKsPropertySet", {
        UNK,
        BM(Get, 7, put32(a[7], 0); return E_PROPNOTFOUND;),
        BM(Set, 6, return E_PROPNOTFOUND;),
        BM(QuerySupport, 3, put32(a[3], 0); return E_PROPNOTFOUND;),
    });

    vt_notify = com_vtable("IDirectSoundNotify", {
        UNK,
        BM(SetNotificationPositions, 2,
            u32 n = a[1];
            if (n > 100000 || (n && !gok(a[2]))) return E_INVALIDARG;
            std::vector<Buf::N> v;
            for (u32 i = 0; i < n; i++) {
                Buf::N e{r32(a[2] + 8 * i), r32(a[2] + 8 * i + 4)};
                if (e.off != 0xFFFFFFFF && e.off >= b->st->bytes) return E_INVALIDARG;
                v.push_back(e);
            }
            sync(b, now_us());
            b->notes = std::move(v);
            return DS_OK;),
    });

    vt_3d = com_vtable("IDirectSound3DBuffer", {
        UNK,
        BM(GetAllParameters, 1, NEED(1) wr(a[1], b->p3); return DS_OK;),
        BM(GetConeAngles, 2, put32(a[1], b->p3.cin); put32(a[2], b->p3.cout); return DS_OK;),
        BM(GetConeOrientation, 1, putv(a[1], b->p3.cone); return DS_OK;),
        BM(GetConeOutsideVolume, 1, put32(a[1], b->p3.coutvol); return DS_OK;),
        BM(GetMaxDistance, 1, putf(a[1], b->p3.dmax); return DS_OK;),
        BM(GetMinDistance, 1, putf(a[1], b->p3.dmin); return DS_OK;),
        BM(GetMode, 1, put32(a[1], b->p3.mode); return DS_OK;),
        BM(GetPosition, 1, putv(a[1], b->p3.pos); return DS_OK;),
        BM(GetVelocity, 1, putv(a[1], b->p3.vel); return DS_OK;),
        BM(SetAllParameters, 2, NEED(1) b->p3 = rd<Params3D>(a[1]); b->p3.size = 64; apply(b); return DS_OK;),
        BM(SetConeAngles, 3, b->p3.cin = a[1]; b->p3.cout = a[2]; return DS_OK;),
        BM(SetConeOrientation, 4, b->p3.cone = v3(a, 1); return DS_OK;),
        BM(SetConeOutsideVolume, 2, b->p3.coutvol = a.i(1); return DS_OK;),
        BM(SetMaxDistance, 2, b->p3.dmax = a.f(1); apply(b); return DS_OK;),
        BM(SetMinDistance, 2, b->p3.dmin = a.f(1); apply(b); return DS_OK;),
        BM(SetMode, 2, if (a[1] > 2) return E_INVALIDARG; b->p3.mode = a[1]; apply(b); return DS_OK;),
        BM(SetPosition, 4, b->p3.pos = v3(a, 1); apply(b); return DS_OK;),
        BM(SetVelocity, 4, b->p3.vel = v3(a, 1); apply(b); return DS_OK;),
    });

#define LIS b->dev->lis
#define UPD apply_all(b->dev.get()); return DS_OK;
    vt_lis = com_vtable("IDirectSound3DListener", {
        UNK,
        BM(GetAllParameters, 1, NEED(1) wr(a[1], LIS); return DS_OK;),
        BM(GetDistanceFactor, 1, putf(a[1], LIS.dist); return DS_OK;),
        BM(GetDopplerFactor, 1, putf(a[1], LIS.doppler); return DS_OK;),
        BM(GetOrientation, 2, putv(a[1], LIS.front); putv(a[2], LIS.top); return DS_OK;),
        BM(GetPosition, 1, putv(a[1], LIS.pos); return DS_OK;),
        BM(GetRolloffFactor, 1, putf(a[1], LIS.rolloff); return DS_OK;),
        BM(GetVelocity, 1, putv(a[1], LIS.vel); return DS_OK;),
        BM(SetAllParameters, 2, NEED(1) LIS = rd<Listener>(a[1]); LIS.size = 64; UPD),
        BM(SetDistanceFactor, 2, LIS.dist = a.f(1); UPD),
        BM(SetDopplerFactor, 2, LIS.doppler = a.f(1); UPD),
        BM(SetOrientation, 7, LIS.front = v3(a, 1); LIS.top = v3(a, 4); UPD),
        BM(SetPosition, 4, LIS.pos = v3(a, 1); UPD),
        BM(SetRolloffFactor, 2, LIS.rolloff = a.f(1); UPD),
        BM(SetVelocity, 4, LIS.vel = v3(a, 1); UPD),
        BM(CommitDeferredSettings, 0, UPD),
    });
}

u32 create(const Args& a) {
    if (!gok(a[1])) return E_INVALIDARG;
    if (a[2]) return DSERR_NOAGGREGATION;
    build();
    auto d = std::make_shared<Dev>();
    d->id = next_id++;
    d->obj = com_new(vt_dev, d->id);
    devs[d->id] = d;
    w32(a[1], d->obj);
    return DS_OK;
}

const u8 dev_guid[16] = {0x1d, 0x6a, 0x31, 0x40, 0x5b, 0x60, 0x11, 0xd6, 0x87, 0xc6, 0x00, 0x80, 0xad, 0x00, 0x02, 0xfe};

u32 enumerate_w(const Args& a) {
    if (!a[0]) return E_INVALIDARG;
    static u32 s1 = gwstr("Primary Sound Driver"), s2 = gwstr("W98 Audio"), s3 = gwstr(""), s4 = gwstr("w98audio.drv"), guid = galloc(16);
    memcpy(MEM + guid, dev_guid, 16);
    if (guest_call(a[0], {0, s1, s3, a[1]})) guest_call(a[0], {guid, s2, s4, a[1]});
    return DS_OK;
}
u32 no_capture(const Args& a) { put32(a[1], 0); return DSERR_NODRIVER; }
u32 no_capture_enum(const Args& a) { return a[0] ? u32(DS_OK) : u32(E_INVALIDARG); }

u32 enumerate(const Args& a) {
    if (!a[0]) return E_INVALIDARG;
    static u32 s1 = gstrdup("Primary Sound Driver"), s2 = gstrdup("W98 Audio"), s3 = gstrdup(""), s4 = gstrdup("w98audio.drv"), guid;
    if (!guid) {
        guid = galloc(16);
        memcpy(MEM + guid, dev_guid, 16);
    }
    if (guest_call(a[0], {0, s1, s3, a[1]})) guest_call(a[0], {guid, s2, s4, a[1]});
    return DS_OK;
}

}  // namespace

void aud::dsound_tick(u64 t) {
    for (auto& [id, b] : bufs) if (b->playing) sync(b.get(), t);
}

API("dsound.dll", DirectSoundCreate, 3) { return create(a); }
API_AS("dsound.dll", "#1", DirectSoundCreate_1, 3) { return create(a); }
API("dsound.dll", DirectSoundEnumerateA, 2) { return enumerate(a); }
API_AS("dsound.dll", "#2", DirectSoundEnumerateA_2, 2) { return enumerate(a); }
API("dsound.dll", DirectSoundCreate8, 3) { return create(a); }
API_AS("dsound.dll", "#11", DirectSoundCreate8_11, 3) { return create(a); }
API("dsound.dll", DirectSoundEnumerateW, 2) { return enumerate_w(a); }
API_AS("dsound.dll", "#3", DirectSoundEnumerateW_3, 2) { return enumerate_w(a); }
API("dsound.dll", DirectSoundCaptureCreate, 3) { return no_capture(a); }
API_AS("dsound.dll", "#6", DirectSoundCaptureCreate_6, 3) { return no_capture(a); }
API("dsound.dll", DirectSoundCaptureCreate8, 3) { return no_capture(a); }
API_AS("dsound.dll", "#12", DirectSoundCaptureCreate8_12, 3) { return no_capture(a); }
API("dsound.dll", DirectSoundCaptureEnumerateA, 2) { return no_capture_enum(a); }
API_AS("dsound.dll", "#7", DirectSoundCaptureEnumerateA_7, 2) { return no_capture_enum(a); }
API("dsound.dll", DirectSoundCaptureEnumerateW, 2) { return no_capture_enum(a); }
API_AS("dsound.dll", "#8", DirectSoundCaptureEnumerateW_8, 2) { return no_capture_enum(a); }
API("dsound.dll", DirectSoundFullDuplexCreate, 10) { put32(a[6], 0); put32(a[7], 0); put32(a[8], 0); return DSERR_NODRIVER; }
API("dsound.dll", GetDeviceID, 2) {
    if (!gok(a[1])) return E_INVALIDARG;
    if (gok(a[0])) {
        u32 g = r32(a[0]);
        if (g == 0xDEF00001 || g == 0xDEF00003) return DSERR_NODRIVER;
        if (g != 0xDEF00000 && g != 0xDEF00002 && memcmp(MEM + a[0], dev_guid, 16)) return DSERR_NODRIVER;
    }
    memcpy(MEM + a[1], dev_guid, 16);
    return DS_OK;
}

// CoCreateInstance(CLSID_DirectSound): the caller initializes the device afterwards.
void com_register(const std::string& clsid, std::function<u32(u32 iid, u32 out)> create);
static u32 co_create(u32 riid, u32 out) {
    if (!gok(riid) || !gok(out)) return E_INVALIDARG;
    u32 i = r32(riid);
    if (i != IID_UNK && i != IID_DS && i != IID_DS8) { w32(out, 0); return E_NOINTERFACE; }
    build();
    auto d = std::make_shared<Dev>();
    d->id = next_id++; d->inited = false;
    d->obj = com_new(vt_dev, d->id);
    devs[d->id] = d;
    w32(out, d->obj);
    return DS_OK;
}
namespace {
static struct CoReg { CoReg() {
    com_register("47d4d946-62e8-11cf-93bc-444553540000", co_create);
    com_register("3901cc3f-84b5-4fa4-ba35-aa8172b8a09b", co_create);
} } coreg;
}  // namespace

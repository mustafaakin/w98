// amstream: multimedia streams delivering decoded frames into DirectDraw surfaces.
#include "media.h"

using namespace med;

namespace {
enum : u32 { MS_PENDING = 0x40001, MS_NOUPDATE = 0x40002, MS_EOS = 0x40003, MS_E_PURPOSE = 0x80040402, MS_E_NOSTREAM = 0x80040403,
             MS_E_BUSY = 0x80040406, MS_E_DEFINED = 0x80040408, MS_E_NOTRUNNING = 0x8004040A, MS_E_INCOMPAT = 0x80040405 };
constexpr u32 PID_V = 0xA35FF56A, PID_A = 0xA35FF56B;
const char* G_V = "a35ff56a-9fda-11d0-8fdf-00c04fd9189d";
const char* G_A = "a35ff56b-9fda-11d0-8fdf-00c04fd9189d";
u32 vt_mm, vt_vs, vt_as, vt_vsamp, vt_asamp, vt_data;

struct State {
    std::unique_ptr<Movie> mv;
    MediaP snd;
    Wav pcm;
    u32 owner = 0, graph = 0, dd = 0, eos = ev_new();
    u32 stream[2] = {};  // COM ids of the video and audio streams
    bool want[2] = {}, render_audio = false, open = false, run = false, noclock = false, ended = false;
    double base = 0, next = 0;
    u64 t0 = 0;
    u32 apos = 0;
    PixFmt pf{16, 0xF800, 0x7E0, 0x1F};
    ~State() { if (snd) snd->pause(); release(dd); release(graph); ev_free(eos); }
    double dur() { return mv ? mv->dur : 0; }
    double now() { return run ? std::min(dur(), base + (now_us() - t0) / 1e6) : base; }
    int w() { return mv && mv->w ? mv->w : 320; }
    int h() { return mv && mv->h ? mv->h : 240; }
    double fps() { return mv && mv->fps > 0 ? mv->fps : 25; }
    void start() {
        if (run) return;
        run = true; t0 = now_us();
        if (snd && render_audio) { snd->seek(base); snd->play(); }
    }
    void stop() { if (!run) return; base = now(); run = false; if (snd) snd->pause(); }
    void seek(double t) {
        base = next = std::clamp(t, 0.0, dur()); t0 = now_us(); ended = false; ev_reset(eos);
        apos = u32(base * pcm.fmt.rate) * pcm.fmt.align();
        if (snd) snd->seek(base);
    }
    u32 finish() { if (!ended) { ended = true; event_set(eos); } return MS_EOS; }
    bool ensure_dd() {
        if (dd) return true;
        GTmp o(4);
        if (call_api("ole32.dll", "CoCreateInstance", {guid_mem("d7b70ee0-4340-11cf-b063-0020afc2cd35"), 0, 1, guid_mem("6c14db80-a733-11ce-a521-0020af0be560"), o}) || !r32(o))
            if (call_api("ddraw.dll", "DirectDrawCreate", {0, o, 0}) || !r32(o)) return false;
        dd = r32(o);
        return true;
    }
    void default_fmt() {
        if (!ensure_dd()) return;
        GTmp d(124); w32(d, 108);
        if (vcall(dd, 12, {dd, d})) return;
        u32 bpp = r32(d + 84);
        if (bpp == 16 || bpp == 24 || bpp == 32) pf = {int(bpp), r32(d + 88), r32(d + 92), r32(d + 96)};
    }
    void desc(u32 d) {
        memset(MEM + d, 0, 108);
        u32 pitch = (w() * pf.bpp / 8 + 3) & ~3;
        w32(d, 108); w32(d + 4, 1 | 2 | 4 | 8 | 0x1000); w32(d + 8, h()); w32(d + 12, w()); w32(d + 16, pitch);
        u32 v[8] = {32, 0x40, 0, u32(pf.bpp), pf.rm, pf.gm, pf.bm, 0};
        memcpy(MEM + d + 72, v, 32);
        w32(d + 104, 0x840);
    }
};
using StateP = std::shared_ptr<State>;
s64 rt(double s) { return s64(s * 1e7); }
void p64(u32 p, s64 v) { if (gok(p)) wr<s64>(p, v); }
u32 out_id(u32 id, u32 out) { ComObj* o = com_by_id(id); if (!o) { put32(out, 0); return MS_E_NOSTREAM; } return com_out(o, 0, out); }

struct MM : ComObj {
    StateP s = std::make_shared<State>();
    ~MM() override {
        s->stop(); s->owner = 0;
        for (u32& id : s->stream) if (ComObj* c = com_by_id(id)) { id = 0; release(c->ifs[0]); }
    }
    int query(u32 i) override { return i == 0xBEBE595C || i == 0xB502D1BC ? 0 : -1; }
};
struct MS : ComObj {
    StateP s; int k;
    MS(StateP st, int kind) : s(std::move(st)), k(kind) {}
    int query(u32 i) override { return i == 0xB502D1BD || i == (k ? 0xF7537560u : 0xF4104FCEu) ? 0 : -1; }
};
struct AData : ComObj {
    u32 buf = 0, len = 0, actual = 0; bool own = false;
    Fmt fmt{44100, 2, 16, false};
    ~AData() override { if (own) gfree(buf); }
    int query(u32 i) override { return i == 0x54C719C0 || i == 0x327FC560 ? 0 : -1; }
};
struct Samp : ComObj {
    StateP s; u32 ms, surf = 0, data = 0;
    Rect rc;
    double t0 = 0, t1 = 0;
    bool pending = false;
    u32 ev = 0, apc = 0, apcdata = 0, result = MS_NOUPDATE;
    Samp(MS* m) : s(m->s), ms(m->id) { m->refs++; }
    ~Samp() override { release(surf); release(data); if (ComObj* c = com_by_id(ms)) release(c->ifs[0]); }
    int query(u32 i) override { return i == 0xB502D1BE || i == (surf ? 0xF4104FCFu : 0x345FEE00u) ? 0 : -1; }

    bool due() { return !surf || s->noclock || !s->run || !s->mv || s->next >= s->dur() || s->now() >= s->next; }
    u32 fill() {
        if (!s->mv) return s->finish();
        if (!surf) {
            auto* d = static_cast<AData*>(com_get(data));
            if (!d || !gok(d->buf)) return E_UNEXP;
            u32 total = u32(s->pcm.pcm.size());
            if (s->apos >= total) { d->actual = 0; return s->finish(); }
            u32 n = std::min(d->len - d->len % s->pcm.fmt.align(), total - s->apos);
            memcpy(MEM + d->buf, s->pcm.pcm.data() + s->apos, n);
            d->actual = n;
            t0 = double(s->apos) / s->pcm.fmt.avg(); s->apos += n; t1 = double(s->apos) / s->pcm.fmt.avg();
            return 0;
        }
        if (!s->mv->has_video() || s->next >= s->dur() - 1e-6) return s->finish();
        double step = 1 / s->fps(), t = s->next;
        if (!s->noclock) { double n = s->now(); if (n > t + step) t = floor(n / step) * step; }
        else s->base = t;
        t0 = t; t1 = t + step; s->next = t + step;
        s->mv->at(t + step * 0.01);
        GTmp d(124); w32(d, 108);
        if (u32 r = vcall(surf, 25, {surf, 0, d, 1, 0})) return r;
        int W = r32(d + 12), H = r32(d + 8), pitch = r32(d + 16);
        u32 bits = r32(d + 36);
        PixFmt pf{int(r32(d + 84)), r32(d + 88), r32(d + 92), r32(d + 96)};
        if (gok(bits) && pf.bpp >= 8) blit(s->mv->frame, {0, 0, s->mv->w, s->mv->h}, MEM + bits, pitch, W, H, rc, pf);
        vcall(surf, 32, {surf, 0});
        return 0;
    }
    void complete() {
        pending = false;
        result = s->run ? fill() : u32(MS_E_NOTRUNNING);
        if (ev) event_set(ev);
        if (apc) guest_call(apc, {apcdata});
    }
};

u32 update(Samp* o, u32 fl, u32 ev, u32 apc, u32 apcdata) {
    if (!o->s->run) return MS_E_NOTRUNNING;
    if (o->pending) return MS_E_BUSY;
    o->ev = ev; o->apc = apc; o->apcdata = apcdata;
    u32 id = o->id;
    auto ready = [id] { auto* x = static_cast<Samp*>(com_by_id(id)); return !x || x->due(); };
    if (ev) ev_reset(ev);
    if ((fl & 3) || ev || apc) {
        if (o->due()) { o->complete(); return o->result; }
        o->pending = true;
        thread_create_host([id, ready] {
            sched_wait(ready, 0xFFFFFFFF);
            auto* x = static_cast<Samp*>(com_by_id(id));
            if (x && x->pending) x->complete();
        });
        return MS_PENDING;
    }
    sched_wait(ready, 0xFFFFFFFF);
    if (!com_by_id(id)) return E_ABORT_;
    if (!o->s->run) return MS_E_NOTRUNNING;
    o->result = o->fill();
    return o->result;
}
u32 comp_status(Samp* o, u32 fl, u32 ms) {
    if (o->pending) {
        if (fl & 4) { o->pending = false; o->result = MS_NOUPDATE; return MS_NOUPDATE; }
        if (fl & 2) {
            u32 id = o->id;
            sched_wait([id] { auto* x = static_cast<Samp*>(com_by_id(id)); return !x || !x->pending; }, ms);
            if (!com_by_id(id)) return E_ABORT_;
        }
        if (o->pending) return MS_PENDING;
    }
    return o->result;
}

Rect rd_rect(u32 p) { return {s32(r32(p)), s32(r32(p + 4)), s32(r32(p + 8) - r32(p)), s32(r32(p + 12) - r32(p + 4))}; }
u32 make_vsample(MS* m, u32 surf, u32 rect, u32 out) {
    if (!gok(out)) return E_PTR;
    State& s = *m->s;
    if (gok(surf)) addref(surf);
    else {
        if (!s.ensure_dd()) return E_FAIL_;
        GTmp d(124), o(4);
        s.desc(d);
        if (u32 r = vcall(s.dd, 6, {s.dd, d, o, 0})) return r;
        surf = r32(o);
    }
    GTmp d(124); w32(d, 108);
    vcall(surf, 22, {surf, d});
    auto* x = new Samp(m);
    x->surf = surf;
    x->rc = gok(rect) ? rd_rect(rect) : Rect{0, 0, std::min<int>(s.w(), r32(d + 12)), std::min<int>(s.h(), r32(d + 8))};
    w32(out, com_add(x, {vt_vsamp}));
    return 0;
}
u32 make_asample(MS* m, u32 data, u32 out) {
    if (!gok(out) || !gok(data) || r32(data) != vt_data) return E_INVAL;
    auto* d = com_as<AData>(data);
    if (!d) return E_INVAL;
    d->fmt = m->s->pcm.fmt; d->refs++;
    auto* x = new Samp(m);
    x->data = data;
    w32(out, com_add(x, {vt_asamp}));
    return 0;
}
void add_stream(StateP s, int k) {
    if (s->stream[k]) return;
    auto* m = new MS(s, k);
    com_add(m, {k ? vt_as : vt_vs});
    s->stream[k] = m->id;
}
u32 open_file(StateP s, const std::string& path, u32 fl) {
    if (s->open) return MS_E_DEFINED;
    s->mv = movie_open(path);
    if (!s->mv) {
        auto m = std::make_unique<Movie>();
        if (load_wav_file(path, m->audio)) { m->dur = double(m->audio.pcm.size() / m->audio.fmt.align()) / m->audio.fmt.rate; s->mv = std::move(m); }
        else logf("amstream: cannot play '%s', skipping", path.c_str());
    }
    if (s->mv && s->mv->has_audio()) {
        if (s->want[1]) s->pcm = std::move(s->mv->audio);
        else s->snd = media_pcm(std::move(s->mv->audio));
    }
    if ((fl & 3) == 1) s->render_audio = true;
    s->noclock = fl & 4;
    s->open = true;
    s->default_fmt();
    if (fl & 8) s->start();
    return 0;
}
int kind(u32 g) { if (!gok(g)) return -1; u32 v = r32(g); return v == PID_V ? 0 : v == PID_A ? 1 : -1; }

#define M(name, n, ...) COM_M(MM, name, n, __VA_ARGS__)
#define S(name, n, ...) COM_M(MS, name, n, __VA_ARGS__)
#define X(name, n, ...) COM_M(Samp, name, n, __VA_ARGS__)
#define D(name, n, ...) COM_M(AData, name, n, __VA_ARGS__)
#define MS_BASE COM_UNK, \
    S(GetMultiMediaStream, 1, return out_id(o->s->owner, a[1]);), \
    S(GetInformation, 2, if (gok(a[1])) memcpy(MEM + a[1], MEM + guid_mem(o->k ? G_A : G_V), 16); put32(a[2], 0); return 0;), \
    COM_OK(SetSameFormat, 2), \
    S(AllocateSample, 2, return o->k ? u32(E_NOTIMPL_) : make_vsample(o, 0, 0, a[2]);), \
    S(CreateSharedSample, 3, put32(a[3], 0); return E_NOTIMPL_;), \
    COM_OK(SendEndOfStream, 1)
#define X_BASE COM_UNK, \
    X(GetMediaStream, 1, return out_id(o->ms, a[1]);), \
    X(GetSampleTimes, 3, p64(a[1], rt(o->t0)); p64(a[2], rt(o->t1)); p64(a[3], rt(o->s->now())); return 0;), \
    COM_NI(SetSampleTimes, 2), \
    X(Update, 4, return update(o, a[1], a[2], a[3], a[4]);), \
    X(CompletionStatus, 2, return comp_status(o, a[1], a[2]);)

void build() {
    if (vt_mm) return;
    vt_mm = com_vtable("IAMMultiMediaStream", {COM_UNK,
        M(GetInformation, 2, put32(a[1], o->s->noclock ? 2 : 3); put32(a[2], 0); return 0;),
        M(GetMediaStream, 2, NEEDP(2) int k = kind(a[1]); w32(a[2], 0); return k < 0 ? u32(MS_E_NOSTREAM) : out_id(o->s->stream[k], a[2]);),
        M(EnumMediaStreams, 2, NEEDP(2) u32 n = 0;
            for (u32 id : o->s->stream) if (id && n++ == a[1]) return out_id(id, a[2]);
            w32(a[2], 0); return 1;),
        M(GetState, 1, NEEDP(1) w32(a[1], o->s->run); return 0;),
        M(SetState, 1, if (a[1] > 1) return E_INVAL; if (a[1]) o->s->start(); else o->s->stop(); return 0;),
        M(GetTime, 1, NEEDP(1) p64(a[1], rt(o->s->now())); return 0;),
        M(GetDuration, 1, NEEDP(1) p64(a[1], rt(o->s->dur())); return 0;),
        M(Seek, 2, o->s->seek(i64(a, 1) / 1e7); return 0;),
        M(GetEndOfStreamEventHandle, 1, NEEDP(1) w32(a[1], o->s->eos); return 0;),
        M(Initialize, 3, if (a[1]) return E_INVAL; if (gok(a[3]) && !o->s->graph) { o->s->graph = a[3]; addref(a[3]); } return 0;),
        M(GetFilterGraph, 1, NEEDP(1)
            if (!o->s->graph) { GTmp g(4); if (u32 r = graph_create(guid_mem("56a868a9-0ad4-11ce-b03a-0020af0ba770"), g)) return r; o->s->graph = r32(g); }
            addref(o->s->graph); w32(a[1], o->s->graph); return 0;),
        M(GetFilter, 1, put32(a[1], 0); return E_NOIFACE;),
        M(AddMediaStream, 4,
            int k = kind(a[2]);
            if (k < 0) return MS_E_PURPOSE;
            if (o->s->stream[k]) return MS_E_DEFINED;
            put32(a[4], 0);
            if (k && (a[3] & 1)) { o->s->render_audio = true; return 0; }
            if (!k && gok(a[1]) && !o->s->dd) {
                GTmp d(4);
                if (!vcall(a[1], 0, {a[1], guid_mem("6c14db80-a733-11ce-a521-0020af0be560"), d})) o->s->dd = r32(d);
            }
            o->s->want[k] = true;
            add_stream(o->s, k);
            if (gok(a[4])) out_id(o->s->stream[k], a[4]);
            return 0;),
        M(OpenFile, 2, NEEDP(1) return open_file(o->s, wstr(a[1]), a[2]);),
        COM_NI(OpenMoniker, 3),
        M(Render, 1, if ((a[1] & 3) == 1) o->s->render_audio = true; return 0;)});

    vt_vs = com_vtable("IDirectDrawMediaStream", {MS_BASE,
        S(GetFormat, 4,
            if (gok(a[1])) o->s->desc(a[1]);
            put32(a[2], 0);
            if (gok(a[3])) o->s->desc(a[3]);
            put32(a[4], 0);
            return 0;),
        S(SetFormat, 2, NEEDP(1)
            if (r32(a[1] + 4) & 0x1000) {
                u32 p = a[1] + 72, bpp = r32(p + 12);
                if (bpp != 16 && bpp != 24 && bpp != 32) return MS_E_INCOMPAT;
                o->s->pf = {int(bpp), r32(p + 16), r32(p + 20), r32(p + 24)};
            }
            return 0;),
        S(GetDirectDraw, 1, NEEDP(1) o->s->ensure_dd(); addref(o->s->dd); w32(a[1], o->s->dd); return 0;),
        S(SetDirectDraw, 1, addref(a[1]); release(o->s->dd); o->s->dd = a[1]; return 0;),
        S(CreateSample, 4, return make_vsample(o, a[1], a[2], a[4]);),
        S(GetTimePerFrame, 1, NEEDP(1) p64(a[1], rt(1 / o->s->fps())); return 0;)});
    vt_vsamp = com_vtable("IDirectDrawStreamSample", {X_BASE,
        X(GetSurface, 2,
            if (gok(a[1])) { addref(o->surf); w32(a[1], o->surf); }
            if (gok(a[2])) { u32 r[4] = {u32(o->rc.x), u32(o->rc.y), u32(o->rc.x + o->rc.w), u32(o->rc.y + o->rc.h)}; memcpy(MEM + a[2], r, 16); }
            return 0;),
        X(SetRect, 1, NEEDP(1) o->rc = rd_rect(a[1]); return 0;)});

    vt_as = com_vtable("IAudioMediaStream", {MS_BASE,
        S(GetFormat, 1, NEEDP(1) store_fmt(MEM + a[1], o->s->pcm.fmt); return 0;),
        S(SetFormat, 1, Fmt f; return parse_gfmt(a[1], f) && f.rate == o->s->pcm.fmt.rate && f.ch == o->s->pcm.fmt.ch && f.bits == o->s->pcm.fmt.bits ? 0 : u32(MS_E_INCOMPAT);),
        S(CreateSample, 3, return make_asample(o, a[1], a[3]);)});
    vt_asamp = com_vtable("IAudioStreamSample", {X_BASE,
        X(GetAudioData, 1, NEEDP(1) addref(o->data); w32(a[1], o->data); return 0;)});
    vt_data = com_vtable("IAudioData", {COM_UNK,
        D(SetBuffer, 3,
            if (o->own) gfree(o->buf);
            o->own = !gok(a[2]); o->len = a[1]; o->actual = 0;
            o->buf = o->own ? galloc(std::max<u32>(a[1], 1)) : a[2];
            return 0;),
        D(GetInfo, 3, put32(a[1], o->len); put32(a[2], o->buf); put32(a[3], o->actual); return 0;),
        D(SetActual, 1, o->actual = std::min(a[1], o->len); return 0;),
        D(GetFormat, 1, NEEDP(1) store_fmt(MEM + a[1], o->fmt); return 0;),
        D(SetFormat, 1, return parse_gfmt(a[1], o->fmt) ? 0 : E_INVAL;)});
}
u32 hand_out(u32 o, u32 iid, u32 out) { u32 r = vcall(o, 0, {o, iid, out}); release(o); return r; }
}  // namespace

namespace {
static struct Reg { Reg() {
    com_register("49c47ce5-9ba4-11d0-8212-00c04fc32c45", [](u32 iid, u32 out) -> u32 {
        if (!gok(iid) || !gok(out)) return E_PTR;
        build();
        auto* m = new MM;
        u32 o = com_add(m, {vt_mm});
        m->s->owner = m->id;
        return hand_out(o, iid, out);
    });
    com_register("f2468580-af8a-11d0-8212-00c04fc32c45", [](u32 iid, u32 out) -> u32 {
        if (!gok(iid) || !gok(out)) return E_PTR;
        build();
        return hand_out(com_add(new AData, {vt_data}), iid, out);
    });
} } reg;
}  // namespace

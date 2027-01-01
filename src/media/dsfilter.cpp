// Minimal DirectShow plumbing so that renderer filters supplied by games (custom CBaseRenderer
// subclasses that draw video into textures) receive decoded frames.
#include "media.h"

using namespace med;

namespace {
constexpr u32 VFW_E_NOT_CONNECTED = 0x80040209,
              VFW_E_SAMPLE_TIME_NOT_SET = 0x80040249, VFW_E_MEDIA_TIME_NOT_SET = 0x80040251, VFW_E_NOT_COMMITTED = 0x80040211;
const char* G_VIDEO = "73646976-0000-0010-8000-00aa00389b71";
const char* G_VINFO = "05589f80-c356-11ce-bf01-00aa0055595a";
const char* G_MEMPIN = "56a8689d-0ad4-11ce-b03a-0020af0ba770";
struct Sub { const char* g; PixFmt pf; bool masks; };
const Sub subs[] = {
    {"e436eb7b-524f-11ce-9f53-0020af0ba770", {16, 0xF800, 0x7E0, 0x1F}, true},
    {"e436eb7c-524f-11ce-9f53-0020af0ba770", {16, 0x7C00, 0x3E0, 0x1F}, true},
    {"e436eb7e-524f-11ce-9f53-0020af0ba770", {32, 0xFF0000, 0xFF00, 0xFF}, false},
    {"e436eb7d-524f-11ce-9f53-0020af0ba770", {24, 0xFF0000, 0xFF00, 0xFF}, false},
};
u32 vt_alloc, vt_sample, vt_pin, vt_filter, vt_enum, vt_tenum;
void build();

u32 task_alloc(u32 n) { return call_api("ole32.dll", "CoTaskMemAlloc", {n}); }
bool fail(u32 r) { return s32(r) < 0; }
u32 qif(u32 o, const char* g) { GTmp r(4); return gok(o) && !fail(vcall(o, 0, {o, guid_mem(g), r})) ? r32(r) : 0; }

// ---- allocator and samples ----
struct Alloc : ComObj {
    u32 count = 0, size = 0, align = 1, prefix = 0;
    bool on = false;
    std::vector<u32> free_;
    ~Alloc() override;
    int query(u32 i) override { return i == 0x56A8689C ? 0 : -1; }
};
struct Sample : ComObj {
    u32 alloc, mem, size, len;
    s64 t0 = 0, t1 = 0;
    bool timed = false, sync = true, pre = false, disc = false;
    u32 off;
    Sample(Alloc* a) : alloc(a->id), mem(galloc(a->size + a->prefix + 64) + a->prefix), size(a->size), len(a->size), off(a->prefix) {}
    ~Sample() override { gfree(mem - off); }
    int query(u32 i) override { return i == 0x56A8689A ? 0 : -1; }
};
Alloc::~Alloc() { for (u32 s : free_) if (ComObj* o = com_get(s)) { o->refs = 1; release(s); } }
u32 sample_release(const Args& a) {
    auto* s = com_as<Sample>(a[0]);
    if (!s) return 0;
    if (s->refs > 1) return --s->refs;
    if (auto* al = static_cast<Alloc*>(com_by_id(s->alloc))) {
        s->refs = 0; al->free_.push_back(a[0]);
        release(al->ifs[0]);
        return 0;
    }
    return com_release(a);
}
u32 new_alloc() { build(); return com_add(new Alloc, {vt_alloc}); }

// ---- source side ----
struct Link {
    u32 graph = 0;        // COM id of the graph
    u32 filter = 0, pin = 0, mem = 0, alloc = 0;  // guest side
    u32 myfilter = 0, mypin = 0;                  // our COM ids
    u32 mt = galloc(72 + 100);
    PixFmt pf;
    int w = 0, h = 0;
    u32 size = 0;
    ~Link() { gfree(mt); }
    void set_type(const Sub& s, double fps) {
        pf = s.pf;
        u32 f = mt + 72, cb = s.masks ? 100 : 88;
        memset(MEM + mt, 0, 172);
        size = ((w * pf.bpp + 31) / 32) * 4 * h;
        memcpy(MEM + mt, MEM + guid_mem(G_VIDEO), 16);
        memcpy(MEM + mt + 16, MEM + guid_mem(s.g), 16);
        w32(mt + 32, 1); w32(mt + 40, size);
        memcpy(MEM + mt + 44, MEM + guid_mem(G_VINFO), 16);
        w32(mt + 64, cb); w32(mt + 68, f);
        w32(f + 8, w); w32(f + 12, h); w32(f + 24, w); w32(f + 28, h);
        wr<s64>(f + 40, s64(1e7 / fps));
        u32 b[13] = {40, u32(w), u32(h), 1u | u32(pf.bpp) << 16, s.masks ? 3u : 0u, size, 0, 0, 0, 0, pf.rm, pf.gm, pf.bm};
        memcpy(MEM + f + 48, b, cb - 48);
    }
    void copy_type(u32 d) {
        memcpy(MEM + d, MEM + mt, 72);
        u32 cb = r32(mt + 64), f = task_alloc(cb);
        memcpy(MEM + f, MEM + mt + 72, cb);
        w32(d + 68, f);
    }
};
using LinkP = std::shared_ptr<Link>;
u32 out_id(u32 id, u32 out) { ComObj* o = com_by_id(id); if (!o) { put32(out, 0); return VFW_E_NOT_CONNECTED; } return com_out(o, 0, out); }

struct Pin : ComObj {
    LinkP l;
    int query(u32 i) override { return i == 0x56A86891 ? 0 : -1; }
};
struct Filter : ComObj {
    LinkP l; u8 clsid[16] = {}; u32 st = 0;
    int query(u32 i) override { return i == 0x56A86895 || i == 0x56A86899 || i == 0x10C ? 0 : -1; }
};
struct EnumP : ComObj {
    u32 item = 0; bool done = false;
    int query(u32 i) override { return i == 0x56A86892 ? 0 : -1; }
};
struct EnumT : ComObj {
    LinkP l; bool done = false;
    int query(u32 i) override { return i == 0x89C31040 ? 0 : -1; }
};
#define AL(name, n, ...) COM_M(Alloc, name, n, __VA_ARGS__)
#define SM(name, n, ...) COM_M(Sample, name, n, __VA_ARGS__)
#define PN(name, n, ...) COM_M(Pin, name, n, __VA_ARGS__)
#define FL(name, n, ...) COM_M(Filter, name, n, __VA_ARGS__)
#define EP(name, n, ...) COM_M(EnumP, name, n, __VA_ARGS__)
#define ET(name, n, ...) COM_M(EnumT, name, n, __VA_ARGS__)

u32 enum_pins(u32 item, u32 out) { if (!gok(out)) return E_PTR; auto* e = new EnumP; e->item = item; w32(out, com_add(e, {vt_enum})); return 0; }
u32 enum_types(LinkP l, u32 out) { if (!gok(out)) return E_PTR; auto* e = new EnumT; e->l = l; w32(out, com_add(e, {vt_tenum})); return 0; }

void build() {
    if (vt_alloc) return;
    vt_alloc = com_vtable("IMemAllocator", {COM_UNK,
        AL(SetProperties, 2, NEEDP(1)
            o->count = std::clamp<u32>(r32(a[1]), 1, 64); o->size = r32(a[1] + 4); o->align = std::max<u32>(1, r32(a[1] + 8)); o->prefix = r32(a[1] + 12);
            if (gok(a[2])) memcpy(MEM + a[2], &o->count, 16);
            return 0;),
        AL(GetProperties, 1, NEEDP(1) memcpy(MEM + a[1], &o->count, 16); return 0;),
        AL(Commit, 0, o->on = true; return 0;),
        AL(Decommit, 0, o->on = false; return 0;),
        AL(GetBuffer, 4, NEEDP(1)
            if (!o->on) return VFW_E_NOT_COMMITTED;
            u32 s;
            if (!o->free_.empty()) { s = o->free_.back(); o->free_.pop_back(); }
            else s = com_add(new Sample(o), {vt_sample});
            auto* x = com_as<Sample>(s);
            x->refs = 1; x->len = x->size; x->timed = x->pre = x->disc = false; x->sync = true;
            if (gok(a[2]) && gok(a[3])) { x->t0 = rd<s64>(a[2]); x->t1 = rd<s64>(a[3]); x->timed = true; }
            o->refs++;
            w32(a[1], s);
            return 0;),
        COM_OK(ReleaseBuffer, 1)});
    vt_sample = com_vtable("IMediaSample", {{"QueryInterface", 2, com_qi}, {"AddRef", 0, com_addref}, {"Release", 0, sample_release},
        SM(GetPointer, 1, NEEDP(1) w32(a[1], o->mem); return 0;),
        SM(GetSize, 0, return o->size;),
        SM(GetTime, 2, if (!o->timed) return VFW_E_SAMPLE_TIME_NOT_SET; if (gok(a[1])) wr<s64>(a[1], o->t0); if (gok(a[2])) wr<s64>(a[2], o->t1); return 0;),
        SM(SetTime, 2, o->timed = gok(a[1]); if (o->timed) { o->t0 = rd<s64>(a[1]); o->t1 = gok(a[2]) ? rd<s64>(a[2]) : o->t0 + 1; } return 0;),
        SM(IsSyncPoint, 0, return !o->sync;), SM(SetSyncPoint, 1, o->sync = a[1]; return 0;),
        SM(IsPreroll, 0, return !o->pre;), SM(SetPreroll, 1, o->pre = a[1]; return 0;),
        SM(GetActualDataLength, 0, return o->len;),
        SM(SetActualDataLength, 1, if (a[1] > o->size) return 0x8004020D; o->len = a[1]; return 0;),
        SM(GetMediaType, 1, put32(a[1], 0); return 1;), COM_OK(SetMediaType, 1),
        SM(IsDiscontinuity, 0, return !o->disc;), SM(SetDiscontinuity, 1, o->disc = a[1]; return 0;),
        {"GetMediaTime", 2, [](const Args&) -> u32 { return VFW_E_MEDIA_TIME_NOT_SET; }}, COM_OK(SetMediaTime, 2)});
    vt_enum = com_vtable("IEnumPins", {COM_UNK,
        EP(Next, 3, NEEDP(2) put32(a[3], 0);
            if (!a[1]) return 0;
            if (o->done || !o->item || out_id(o->item, a[2])) return 1;
            o->done = true; put32(a[3], 1); return a[1] == 1 ? 0 : 1;),
        EP(Skip, 1, if (!a[1]) return 0; bool had = !o->done && o->item; o->done = true; return had && a[1] == 1 ? 0 : 1;),
        EP(Reset, 0, o->done = false; return 0;),
        EP(Clone, 1, return enum_pins(o->item, a[1]);)});
    vt_tenum = com_vtable("IEnumMediaTypes", {COM_UNK,
        ET(Next, 3, NEEDP(2) put32(a[3], 0);
            if (!a[1]) return 0;
            if (o->done) return 1;
            u32 t = task_alloc(72); o->l->copy_type(t); w32(a[2], t);
            o->done = true; put32(a[3], 1); return a[1] == 1 ? 0 : 1;),
        ET(Skip, 1, o->done = true; return a[1] > 1;),
        ET(Reset, 0, o->done = false; return 0;),
        ET(Clone, 1, return enum_types(o->l, a[1]);)});
    vt_pin = com_vtable("IPin", {COM_UNK,
        COM_NI(Connect, 2), {"ReceiveConnection", 2, [](const Args&) -> u32 { return E_UNEXP; }},
        COM_OK(Disconnect, 0),
        PN(ConnectedTo, 1, NEEDP(1) w32(a[1], o->l->pin); if (!o->l->pin) return VFW_E_NOT_CONNECTED; addref(o->l->pin); return 0;),
        PN(ConnectionMediaType, 1, NEEDP(1) o->l->copy_type(a[1]); return 0;),
        PN(QueryPinInfo, 1, NEEDP(1) out_id(o->l->myfilter, a[1]); w32(a[1] + 4, 1); putw(a[1] + 8, "Output", 128); return 0;),
        PN(QueryDirection, 1, NEEDP(1) w32(a[1], 1); return 0;),
        PN(QueryId, 1, NEEDP(1) u32 s = task_alloc(16); putw(s, "Output", 8); w32(a[1], s); return 0;),
        PN(QueryAccept, 1, return gok(a[1]) && !memcmp(MEM + a[1] + 16, MEM + o->l->mt + 16, 16) ? 0 : 1;),
        PN(EnumMediaTypes, 1, return enum_types(o->l, a[1]);),
        COM_NI(QueryInternalConnections, 2), COM_OK(EndOfStream, 0), COM_OK(BeginFlush, 0), COM_OK(EndFlush, 0), COM_OK(NewSegment, 6)});
    vt_filter = com_vtable("IBaseFilter", {COM_UNK,
        FL(GetClassID, 1, NEEDP(1) memcpy(MEM + a[1], o->clsid, 16); return 0;),
        FL(Stop, 0, o->st = 0; return 0;), FL(Pause, 0, o->st = 1; return 0;), FL(Run, 2, o->st = 2; return 0;),
        FL(GetState, 2, NEEDP(2) w32(a[2], o->st); return 0;),
        COM_OK(SetSyncSource, 1), FL(GetSyncSource, 1, put32(a[1], 0); return 1;),
        FL(EnumPins, 1, return enum_pins(o->l ? o->l->mypin : 0, a[1]);),
        FL(FindPin, 2, put32(a[2], 0); return o->l ? out_id(o->l->mypin, a[2]) : 0x80040216;),
        FL(QueryFilterInfo, 1, NEEDP(1) putw(a[1], "W98 Video Source", 128); w32(a[1] + 256, 0); if (o->l) out_id(o->l->graph, a[1] + 256); return 0;),
        COM_OK(JoinFilterGraph, 2), COM_NI(QueryVendorInfo, 1)});
}

struct GSink : Sink {
    LinkP l;
    double fps, dur, seg = 0;
    u32 st = 0;
    bool fresh = true;
    struct Q { Image img; double t = 0; bool have = false, eos = false, dead = false, busy = false; LinkP l; double fps, seg; bool fresh; };
    std::shared_ptr<Q> q = std::make_shared<Q>();

    void state(u32 s) override {
        if (s == st) return;
        u32 f = l->filter;
        if (s == 0) {
            q->have = q->eos = false;
            vcall(f, 4, {f});
            vcall(l->alloc, 6, {l->alloc});
            fresh = true;
        } else {
            if (st == 0) { vcall(l->alloc, 5, {l->alloc}); vcall(f, 5, {f}); }
            if (s == 2) vcall(f, 6, {f, 0, 0});
            else if (st == 2) vcall(f, 5, {f});
        }
        st = s;
    }
    void start() {
        q->l = l; q->fps = fps;
        // Receive() may block inside the guest renderer, so deliver on a fiber of its own.
        thread_create_host([q = q] {
            GTmp t(32);
            for (;;) {
                sched_wait([&] { return q->dead || q->have || q->eos; }, 0xFFFFFFFF);
                if (q->dead) return;
                Link& l = *q->l;
                q->busy = true;
                if (q->have) {
                    q->have = false;
                    s64 a = s64((q->t - q->seg) * 1e7), b = a + s64(1e7 / q->fps);
                    if (q->fresh) { q->fresh = false; vcall(l.pin, 17, {l.pin, 0, 0, 0xFFFFFFFF, 0x7FFFFFFF, 0, 0x3FF00000}); }
                    wr<s64>(t, a); wr<s64>(t + 8, b);
                    w32(t + 16, 0);
                    if (!fail(vcall(l.alloc, 7, {l.alloc, t + 16, t, t + 8, 4})) && r32(t + 16)) {
                        u32 s = r32(t + 16);
                        w32(t + 20, 0);
                        vcall(s, 3, {s, t + 20});
                        u32 p = r32(t + 20), cap = vcall(s, 4, {s});
                        if (gok(p) && cap >= l.size) {
                            int st = ((l.w * l.pf.bpp + 31) / 32) * 4;
                            Rect r{0, 0, l.w, l.h};
                            blit(q->img, r, MEM + p + (l.h - 1) * st, -st, l.w, l.h, r, l.pf);
                            vcall(s, 6, {s, t, t + 8});
                            vcall(s, 8, {s, 1});
                            vcall(s, 12, {s, l.size});
                            if (!q->dead) vcall(l.mem, 6, {l.mem, s});
                        }
                        release(s);
                    }
                } else if (q->eos) { q->eos = false; vcall(l.pin, 14, {l.pin}); }
                q->busy = false;
            }
        });
    }
    void push(const Image& img, double t) override {
        if (!st) return;
        if (fresh) { fresh = false; seg = t; q->fresh = true; q->seg = t; }
        q->img = img; q->t = t; q->have = true;
    }
    void eos() override { if (st) q->eos = true; }
    ~GSink() override {
        state(0);
        q->dead = true;
        sched_wait([q = q] { return !q->busy; }, 500);
        vcall(l->pin, 5, {l->pin});
        release(l->alloc); release(l->mem); release(l->pin); release(l->filter);
        l->pin = l->mem = l->alloc = l->filter = 0;
        for (u32 id : {l->mypin, l->myfilter}) if (ComObj* o = com_by_id(id)) release(o->ifs[0]);
    }
};
}  // namespace

std::unique_ptr<Sink> med::sink_connect(u32 filter, u32 graph, int w, int h, double fps, double dur) {
    build();
    GTmp o(64);
    if (fail(vcall(filter, 10, {filter, o})) || !r32(o)) return nullptr;
    u32 en = r32(o), pin = 0;
    while (!pin && !vcall(en, 3, {en, 1, o + 4, o + 8})) {
        u32 p = r32(o + 4);
        w32(o + 12, 1);
        vcall(p, 9, {p, o + 12});
        if (r32(o + 12) == 0) pin = p; else release(p);
    }
    release(en);
    if (!pin) return nullptr;
    u32 mem = qif(pin, G_MEMPIN);
    if (!mem) { release(pin); return nullptr; }

    auto l = std::make_shared<Link>();
    l->w = w; l->h = h; l->graph = com_get(graph)->id; l->filter = filter; l->pin = pin; l->mem = mem;
    auto* f = new Filter; f->l = l; com_add(f, {vt_filter}); l->myfilter = f->id;
    auto* p = new Pin; p->l = l; u32 mypin = com_add(p, {vt_pin}); l->mypin = p->id;
    bool ok = false;
    for (auto& s : subs) {
        l->set_type(s, fps);
        if (!fail(vcall(pin, 4, {pin, mypin, l->mt}))) { ok = true; break; }
    }
    if (ok) {
        w32(o, 0);
        if (fail(vcall(mem, 3, {mem, o})) || !r32(o)) w32(o, new_alloc());
        l->alloc = r32(o);
        u32 pr[4] = {3, l->size, 1, 0};
        memcpy(MEM + o.p + 16, pr, 16);
        ok = !fail(vcall(l->alloc, 3, {l->alloc, o + 16, o + 32})) && !fail(vcall(mem, 4, {mem, l->alloc, 0}));
        if (!ok) { vcall(pin, 5, {pin}); release(l->alloc); }
    }
    if (!ok) {
        logf("dshow: cannot connect to the game's renderer filter");
        l->pin = 0;
        release(mem); release(pin); release(mypin); release(f->ifs[0]);
        return nullptr;
    }
    addref(filter);
    vcall(filter, 8, {filter, 0});  // no clock: render on arrival, pacing is ours
    auto s = std::make_unique<GSink>();
    s->l = l; s->fps = fps; s->dur = dur;
    s->start();
    TRACE("dshow: feeding guest renderer (%d bpp)", l->pf.bpp);
    return s;
}

namespace {
struct Reg { Reg() {
    com_register("1e651cc0-b199-11d0-8212-00c04fc32c45", [](u32 iid, u32 out) -> u32 {
        u32 o = new_alloc(); u32 r = vcall(o, 0, {o, iid, out}); release(o); return r;
    });
    // Codec filters some games add by hand before RenderFile; the graph decodes by itself.
    for (const char* c : {"feb50740-7bef-11ce-9bd9-0000e202599c", "4a2286e0-7bef-11ce-9bd9-0000e202599c"})
        com_register(c, [c](u32 iid, u32 out) -> u32 {
            build();
            auto* f = new Filter; memcpy(f->clsid, MEM + guid_mem(c), 16);
            u32 o = com_add(f, {vt_filter}); u32 r = vcall(o, 0, {o, iid, out}); release(o); return r;
        });
    // Keep these off the native quartz.
    for (const char* c : {"060af76c-68dd-11d0-8fc1-00c04fd9189d", "e436ebb2-524f-11ce-9f53-0020af0ba770", "cda42200-bd88-11d0-bd4e-00a0c911ce86"})
        com_register(c, [](u32, u32 out) -> u32 { put32(out, 0); return 0x80040154; });
} } reg;
}  // namespace

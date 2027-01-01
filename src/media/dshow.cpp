// DirectShow / ActiveMovie filter graph. Files that cannot be decoded "play" with zero length,
// so games waiting for completion carry on.
#include "media.h"

using namespace med;
// Claiming these keeps unhandled classes from loading the native DirectShow stack.
BUILTIN_DLL(quartz, "quartz.dll")
BUILTIN_DLL(amstream, "amstream.dll")

namespace {
enum { I_GRAPH, I_CTL, I_EVT, I_WIN, I_AUD, I_VID, I_POS, I_SEEK, I_FILT, I_SINK, I_N };
const char* TF_TIME = "7b785574-8c82-11cf-bc0c-00aa00ac74f6";
const char* TF_FRAME = "7b785570-8c82-11cf-bc0c-00aa00ac74f6";
u32 vt[I_N], vt_enum;

struct Graph : ComObj {
    std::shared_ptr<Player> pl;
    bool loaded = false, done = false, frames = false;
    u32 state = 0;  // 0 stopped, 1 paused, 2 running
    double stop_at = -1, rate = 1, preroll = 0;
    u32 ev = ev_new();
    std::deque<u32> events;
    u32 nhwnd = 0, nmsg = 0, ndata = 0, nflags = 0;
    s32 vol = 0, bal = 0;
    u32 owner = 0, drain = 0, style = 0xCF0000, exstyle = 0, autoshow = 0xFFFFFFFF, wstate = 1, bgpal = 0, visible = 0, border = 0, full = 0, hidecur = 0;
    Rect win, src, dst;
    bool win_set = false, src_set = false, dst_set = false;
    std::string caption;
    std::vector<u32> filters;  // guest filters
    std::unique_ptr<Sink> sink;
    ~Graph() override { unload(); for (u32 f : filters) drop(f); ev_free(ev); }
    void drop(u32 f) { vcall(f, 13, {f, 0, 0}); release(f); }
    int query(u32 i) override {
        switch (i) {
            case 0x56A8689F: case 0x56A868A9: case 0x36B73882: return I_GRAPH;
            case 0x56A868B1: case 0x20400: return I_CTL;
            case 0x56A868B6: case 0x56A868C0: return I_EVT;
            case 0x56A868B4: return I_WIN;
            case 0x56A868B3: return I_AUD;
            case 0x56A868B5: case 0x329BB360: return I_VID;
            case 0x56A868B2: return I_POS;
            case 0x36B73880: return I_SEEK;
            case 0x56A86899: case 0x10C: return I_FILT;
            case 0x56A868A2: return I_SINK;
        }
        return -1;
    }
    void unload() { sink.reset(); if (pl) { pl->on_tick_ = nullptr; pl->pause(); pl->show(false); pl.reset(); } }
    double dur() { return pl ? pl->length() : 0; }
    double pos() { return pl ? pl->pos() : 0; }
    double end() { return stop_at >= 0 ? std::min(stop_at, dur()) : dur(); }
    int vw() { return pl && pl->width() ? pl->width() : 320; }
    int vh() { return pl && pl->height() ? pl->height() : 240; }
    double fps() { return pl && pl->fps() > 0 ? pl->fps() : 25; }
    s64 to_t(double s) { return frames ? s64(s * fps() + 0.5) : s64(s * 1e7); }
    double from_t(s64 t) { return frames ? t / fps() : t / 1e7; }

    void post(u32 e) {
        events.push_back(e);
        event_set(ev);
        if (nhwnd && !(nflags & 1)) post_message(nhwnd, nmsg, 0, ndata);
    }
    void poll() {
        if (state == 2 && !done && pos() + 1e-4 >= end()) {
            done = true;
            if (pl) pl->pause();
            if (sink) sink->eos();
            post(1);
        }
    }
    void apply_gain() { if (pl) pl->gain(db_gain(vol - std::max(bal, 0)), db_gain(vol + std::min(bal, 0))); }
    void apply_win() {
        if (!pl) return;
        Rect r = win;
        if (dst_set) { r.x += dst.x; r.y += dst.y; r.w = dst.w; r.h = dst.h; }
        bool placed = owner && (win_set || dst_set) && r.w > 0 && r.h > 0;
        pl->target(owner, placed ? &r : nullptr, full || !owner);
    }
    void load(const std::string& path) {
        unload();
        pl = any_player(path);
        if (!pl) logf("dshow: cannot play '%s', skipping", path.c_str());
        else {
            TRACE("dshow: playing '%s'", path.c_str());
            pl->on_tick_ = [this] { feed(); poll(); };
            pl->speed(rate);
            if (pl->has_video()) for (u32 f : filters) if ((sink = sink_connect(f, ifs[0], vw(), vh(), fps(), dur()))) { pl->out = false; break; }
        }
        loaded = true; done = false; stop_at = -1; state = 0;
        events.clear(); ev_reset(ev);
        if (!win_set) win = {0, 0, vw(), vh()};
        if (!src_set) src = {0, 0, vw(), vh()};
        if (!dst_set) dst = {0, 0, vw(), vh()};
        apply_gain(); apply_win();
    }
    void feed(bool force = false) {
        if (sink && pl && (pl->on || force) && (pl->mv->at(pl->pos()) || force)) sink->push(pl->mv->frame, pl->pos());
    }
    void run() {
        if (state == 2) return;
        state = 2; done = false;
        if (sink) { sink->state(2); feed(true); }
        if (autoshow) visible = 0xFFFFFFFF;
        if (pl) { apply_win(); pl->show(visible != 0); pl->play(); }
        poll();
    }
    void halt(u32 st) {
        state = st;
        if (sink) { sink->state(st); if (st == 1) feed(true); }
        if (pl) {
            pl->pause();
            if (st == 1 && autoshow) { visible = 0xFFFFFFFF; apply_win(); pl->show(true); pl->redraw(); }
        }
    }
    void seek(double t) {
        done = false;
        if (pl) { pl->seek(t); if (state == 2) pl->play(); else if (state == 1) pl->redraw(); }
    }
    void set_rate(double r) { if (r > 0 && std::isfinite(r)) { rate = r; if (pl) pl->speed(r); } }
};

struct Enum : ComObj { int query(u32 i) override { return i == 0x56A86893 ? 0 : -1; } };

constexpr u32 E_OUTOFMEM = 0x8007000E;
bool wait_event(Graph* g, u32 ms) {
    u32 id = g->id;
    auto has = [id] { auto* g = static_cast<Graph*>(com_by_id(id)); if (!g) return true; g->poll(); return !g->events.empty(); };
    // An infinite wait on a graph that isn't running would hang the caller forever.
    if (ms == 0xFFFFFFFF && g->state != 2) ms = 0;
    return sched_wait(has, ms) && com_by_id(id);
}
int tfmt(u32 g) { u32 v = r32(g); return v == 0x7B785574 ? 0 : v == 0x7B785570 ? 1 : -1; }
u32 bstr(const std::string& s) {
    u32 w = gwstr(s); bool ok;
    u32 b = call_api("oleaut32.dll", "SysAllocString", {w}, &ok);
    if (!ok) { b = galloc(4 + 2 * u32(s.size()) + 2); w32(b, 2 * u32(s.size())); b += 4; putw(b, s, u32(s.size()) + 1); }
    gfree(w);
    return b;
}
u32 putd(u32 p, double v) { if (!gok(p)) return E_PTR; wr<double>(p, v); return 0; }
u32 put64(u32 p, s64 v) { if (!gok(p)) return E_PTR; wr<s64>(p, v); return 0; }
u32 puti(u32 p, u32 v) { if (!gok(p)) return E_PTR; w32(p, v); return 0; }
u32 get4(const Args& a, Rect r) { put32(a[1], r.x); put32(a[2], r.y); put32(a[3], r.w); put32(a[4], r.h); return 0; }
Rect arg4(const Args& a) { return {a.i(1), a.i(2), a.i(3), a.i(4)}; }

#define G(name, n, ...) COM_M(Graph, name, n, __VA_ARGS__)
#define DISP COM_UNK, G(GetTypeInfoCount, 1, return puti(a[1], 0);), COM_NI(GetTypeInfo, 3), COM_NI(GetIDsOfNames, 5), COM_NI(Invoke, 8)
#define PUT(name, f) G(put_##name, 1, o->f = a[1]; return 0;)
#define GET(name, f) G(get_##name, 1, return puti(a[1], o->f);)
#define PROP(name, f) PUT(name, f), GET(name, f)
#define WPUT(name, f) G(put_##name, 1, o->f = a.i(1); o->win_set = true; o->apply_win(); return 0;), GET(name, f)
#define SPUT(name, f) G(put_##name, 1, o->f = a.i(1); o->src_set = true; return 0;), GET(name, f)
#define DPUT(name, f) G(put_##name, 1, o->f = a.i(1); o->dst_set = true; o->apply_win(); return 0;), GET(name, f)

void build() {
    if (vt[0]) return;
    vt_enum = com_vtable("IEnumFilters", {COM_UNK,
        {"Next", 3, [](const Args& a) -> u32 { put32(a[3], 0); return 1; }},
        {"Skip", 1, [](const Args& a) -> u32 { return a[1] ? 1 : 0; }},
        COM_OK(Reset, 0),
        {"Clone", 1, [](const Args& a) -> u32 { NEEDP(1) w32(a[1], com_add(new Enum, {vt_enum})); return 0; }}});

    vt[I_GRAPH] = com_vtable("IGraphBuilder", {COM_UNK,
        G(AddFilter, 2, NEEDP(1)
            if (com_get(a[1])) return 0;
            addref(a[1]);
            o->filters.push_back(a[1]);
            vcall(a[1], 13, {a[1], o->ifs[I_GRAPH], a[2]});
            return 0;),
        G(RemoveFilter, 1,
            if (std::erase(o->filters, a[1])) { o->sink.reset(); o->drop(a[1]); }
            return 0;),
        G(EnumFilters, 1, NEEDP(1) w32(a[1], com_add(new Enum, {vt_enum})); return 0;),
        G(FindFilterByName, 2, put32(a[2], 0); return 0x80040216;),
        COM_OK(ConnectDirect, 3), COM_OK(Reconnect, 1), COM_OK(Disconnect, 1), COM_OK(SetDefaultSyncSource, 0),
        COM_OK(Connect, 2), COM_OK(Render, 1),
        G(RenderFile, 2, NEEDP(1) o->load(wstr(a[1])); return 0;),
        G(AddSourceFilter, 3, put32(a[3], 0); return 0x80040241;),
        COM_OK(SetLogFile, 1), COM_OK(Abort, 0), COM_OK(ShouldOperationContinue, 0),
        G(AddSourceFilterForMoniker, 4, put32(a[4], 0); return E_NOTIMPL_;),
        COM_OK(ReconnectEx, 2), COM_OK(RenderEx, 3)});

    vt[I_CTL] = com_vtable("IMediaControl", {DISP,
        G(Run, 0, o->run(); return 0;),
        G(Pause, 0, o->halt(1); return 0;),
        G(Stop, 0, o->halt(0); return 0;),
        G(GetState, 2, o->poll(); return puti(a[2], o->state);),
        G(RenderFile, 1, NEEDP(1) o->load(wstr(a[1])); return 0;),
        G(AddSourceFilter, 2, put32(a[2], 0); return E_NOTIMPL_;),
        G(get_FilterCollection, 1, put32(a[1], 0); return E_NOTIMPL_;),
        G(get_RegFilterCollection, 1, put32(a[1], 0); return E_NOTIMPL_;),
        G(StopWhenReady, 0, o->halt(0); return 0;)});

    vt[I_EVT] = com_vtable("IMediaEventEx", {DISP,
        G(GetEventHandle, 1, return puti(a[1], o->ev);),
        G(GetEvent, 4, NEEDP(1)
            if (!wait_event(o, a[4])) return E_ABORT_;
            w32(a[1], o->events.front()); o->events.pop_front();
            put32(a[2], 0); put32(a[3], 0);
            if (o->events.empty()) ev_reset(o->ev);
            return 0;),
        G(WaitForCompletion, 2, NEEDP(2)
            if (o->state != 2 && !o->done) { w32(a[2], 0); return 0x80040227; }
            u32 id = o->id;
            auto fin = [id] { auto* g = static_cast<Graph*>(com_by_id(id)); if (!g) return true; g->poll(); return g->done || g->state != 2; };
            bool r = sched_wait(fin, a[1]);
            if (!com_by_id(id)) return E_ABORT_;
            w32(a[2], r && o->done ? 1 : 0);
            return r ? 0 : E_ABORT_;),
        COM_OK(CancelDefaultHandling, 1), COM_OK(RestoreDefaultHandling, 1), COM_OK(FreeEventParams, 3),
        G(SetNotifyWindow, 3, o->nhwnd = a[1]; o->nmsg = a[2]; o->ndata = a[3];
            if (o->nhwnd && !o->events.empty()) post_message(o->nhwnd, o->nmsg, 0, o->ndata);
            return 0;),
        G(SetNotifyFlags, 1, o->nflags = a[1]; return 0;),
        G(GetNotifyFlags, 1, return puti(a[1], o->nflags);)});

    vt[I_AUD] = com_vtable("IBasicAudio", {DISP,
        G(put_Volume, 1, if (a.i(1) < -10000 || a.i(1) > 0) return E_INVAL; o->vol = a.i(1); o->apply_gain(); return 0;), GET(Volume, vol),
        G(put_Balance, 1, if (a.i(1) < -10000 || a.i(1) > 10000) return E_INVAL; o->bal = a.i(1); o->apply_gain(); return 0;), GET(Balance, bal)});

    vt[I_WIN] = com_vtable("IVideoWindow", {DISP,
        G(put_Caption, 1, o->caption = wstr(a[1]); return 0;),
        G(get_Caption, 1, return puti(a[1], bstr(o->caption));),
        PROP(WindowStyle, style), PROP(WindowStyleEx, exstyle), PROP(AutoShow, autoshow), PROP(WindowState, wstate), PROP(BackgroundPalette, bgpal),
        G(put_Visible, 1, o->visible = a[1]; if (o->pl) { o->apply_win(); o->pl->show(a[1] != 0); if (a[1]) o->pl->redraw(); } return 0;), GET(Visible, visible),
        WPUT(Left, win.x), WPUT(Width, win.w), WPUT(Top, win.y), WPUT(Height, win.h),
        G(put_Owner, 1, o->owner = a[1]; o->apply_win(); return 0;), GET(Owner, owner),
        PROP(MessageDrain, drain), GET(BorderColor, border), PUT(BorderColor, border),
        GET(FullScreenMode, full), G(put_FullScreenMode, 1, o->full = a[1]; o->apply_win(); return 0;),
        COM_OK(SetWindowForeground, 1), COM_OK(NotifyOwnerMessage, 4),
        G(SetWindowPosition, 4, o->win = arg4(a); o->win_set = true; o->apply_win(); return 0;),
        G(GetWindowPosition, 4, return get4(a, o->win);),
        G(GetMinIdealImageSize, 2, put32(a[1], o->vw()); put32(a[2], o->vh()); return 0;),
        G(GetMaxIdealImageSize, 2, put32(a[1], o->vw()); put32(a[2], o->vh()); return 0;),
        G(GetRestorePosition, 4, return get4(a, o->win);),
        G(HideCursor, 1, o->hidecur = a[1]; return 0;),
        G(IsCursorHidden, 1, return puti(a[1], o->hidecur);)});

    vt[I_VID] = com_vtable("IBasicVideo2", {DISP,
        G(get_AvgTimePerFrame, 1, return putd(a[1], 1 / o->fps());),
        G(get_BitRate, 1, return puti(a[1], 0);), G(get_BitErrorRate, 1, return puti(a[1], 0);),
        G(get_VideoWidth, 1, return puti(a[1], o->vw());), G(get_VideoHeight, 1, return puti(a[1], o->vh());),
        SPUT(SourceLeft, src.x), SPUT(SourceWidth, src.w), SPUT(SourceTop, src.y), SPUT(SourceHeight, src.h),
        DPUT(DestinationLeft, dst.x), DPUT(DestinationWidth, dst.w), DPUT(DestinationTop, dst.y), DPUT(DestinationHeight, dst.h),
        G(SetSourcePosition, 4, o->src = arg4(a); o->src_set = true; return 0;),
        G(GetSourcePosition, 4, return get4(a, o->src);),
        G(SetDefaultSourcePosition, 0, o->src = {0, 0, o->vw(), o->vh()}; o->src_set = false; return 0;),
        G(SetDestinationPosition, 4, o->dst = arg4(a); o->dst_set = true; o->apply_win(); return 0;),
        G(GetDestinationPosition, 4, return get4(a, o->dst);),
        G(SetDefaultDestinationPosition, 0, o->dst = {0, 0, o->vw(), o->vh()}; o->dst_set = false; o->apply_win(); return 0;),
        G(GetVideoSize, 2, put32(a[1], o->vw()); put32(a[2], o->vh()); return 0;),
        G(GetVideoPaletteEntries, 4, put32(a[3], 0); return E_NOTIMPL_;),
        G(GetCurrentImage, 2, NEEDP(1)
            if (!o->pl || !o->pl->has_video()) return E_UNEXP;
            Movie& m = *o->pl->mv;
            u32 n = 40 + m.w * m.h * 4;
            if (!gok(a[2])) { w32(a[1], n); return 0; }
            if (r32(a[1]) < n) return E_OUTOFMEM;
            m.at(o->pos());
            make_bih(MEM + a[2], m.w, m.h, PixFmt{});
            blit(m.frame, {0, 0, m.w, m.h}, MEM + a[2] + 40 + (m.h - 1) * m.w * 4, -m.w * 4, m.w, m.h, {0, 0, m.w, m.h}, PixFmt{});
            return 0;),
        G(IsUsingDefaultSource, 0, return o->src_set;),
        G(IsUsingDefaultDestination, 0, return o->dst_set;),
        G(GetPreferredAspectRatio, 2, put32(a[1], o->vw()); put32(a[2], o->vh()); return 0;)});

    vt[I_POS] = com_vtable("IMediaPosition", {DISP,
        G(get_Duration, 1, return putd(a[1], o->dur());),
        G(put_CurrentPosition, 2, o->seek(dbl(a, 1)); return 0;),
        G(get_CurrentPosition, 1, o->poll(); return putd(a[1], o->pos());),
        G(get_StopTime, 1, return putd(a[1], o->end());),
        G(put_StopTime, 2, o->stop_at = dbl(a, 1); return 0;),
        G(get_PrerollTime, 1, return putd(a[1], o->preroll);),
        G(put_PrerollTime, 2, o->preroll = dbl(a, 1); return 0;),
        G(put_Rate, 2, o->set_rate(dbl(a, 1)); return 0;),
        G(get_Rate, 1, return putd(a[1], o->rate);),
        G(CanSeekForward, 1, return puti(a[1], 0xFFFFFFFF);),
        G(CanSeekBackward, 1, return puti(a[1], 0xFFFFFFFF);)});

    vt[I_SEEK] = com_vtable("IMediaSeeking", {COM_UNK,
        G(GetCapabilities, 1, return puti(a[1], 0x3F);),
        G(CheckCapabilities, 1, NEEDP(1) u32 c = r32(a[1]); w32(a[1], c & 0x3F); return !(c & 0x3F) ? E_FAIL_ : (c & ~0x3Fu) ? 1 : 0;),
        G(IsFormatSupported, 1, NEEDP(1) return tfmt(a[1]) >= 0 ? 0 : 1;),
        G(QueryPreferredFormat, 1, NEEDP(1) memcpy(MEM + a[1], MEM + guid_mem(TF_TIME), 16); return 0;),
        G(GetTimeFormat, 1, NEEDP(1) memcpy(MEM + a[1], MEM + guid_mem(o->frames ? TF_FRAME : TF_TIME), 16); return 0;),
        G(IsUsingTimeFormat, 1, NEEDP(1) return tfmt(a[1]) == int(o->frames) ? 0 : 1;),
        G(SetTimeFormat, 1, NEEDP(1) int f = tfmt(a[1]); if (f < 0) return E_INVAL; o->frames = f; return 0;),
        G(GetDuration, 1, return put64(a[1], o->to_t(o->dur()));),
        G(GetStopPosition, 1, return put64(a[1], o->to_t(o->end()));),
        G(GetCurrentPosition, 1, o->poll(); return put64(a[1], o->to_t(o->pos()));),
        G(ConvertTimeFormat, 5, NEEDP(1)
            int t = gok(a[2]) ? tfmt(a[2]) : o->frames, s = gok(a[5]) ? tfmt(a[5]) : o->frames;
            if (t < 0 || s < 0) return E_INVAL;
            double sec = s ? i64(a, 3) / o->fps() : i64(a, 3) / 1e7;
            return put64(a[1], t ? s64(sec * o->fps() + 0.5) : s64(sec * 1e7));),
        G(SetPositions, 4,
            double c = o->pos();
            if (gok(a[1]) && (a[2] & 3)) { c = o->from_t(rd<s64>(a[1])) + ((a[2] & 3) == 2 ? c : 0); o->seek(c); c = o->pos(); }
            if (gok(a[3]) && (a[4] & 3)) {
                double v = o->from_t(rd<s64>(a[3]));
                o->stop_at = (a[4] & 3) == 1 ? v : (a[4] & 3) == 2 ? o->end() + v : c + v;
            }
            if ((a[2] & 8) && gok(a[1])) wr<s64>(a[1], o->to_t(o->pos()));
            if ((a[4] & 8) && gok(a[3])) wr<s64>(a[3], o->to_t(o->end()));
            return 0;),
        G(GetPositions, 2, o->poll(); put64(a[1], o->to_t(o->pos())); put64(a[2], o->to_t(o->end())); return 0;),
        G(GetAvailable, 2, put64(a[1], 0); put64(a[2], o->to_t(o->dur())); return 0;),
        G(SetRate, 2, o->set_rate(dbl(a, 1)); return 0;),
        G(GetRate, 1, return putd(a[1], o->rate);),
        G(GetPreroll, 1, return put64(a[1], 0);)});

    vt[I_FILT] = com_vtable("IMediaFilter", {COM_UNK,
        G(GetClassID, 1, NEEDP(1) memcpy(MEM + a[1], MEM + guid_mem("e436ebb3-524f-11ce-9f53-0020af0ba770"), 16); return 0;),
        G(Stop, 0, o->halt(0); return 0;),
        G(Pause, 0, o->halt(1); return 0;),
        G(Run, 2, o->run(); return 0;),
        G(GetState, 2, o->poll(); return puti(a[2], o->state);),
        COM_OK(SetSyncSource, 1),
        G(GetSyncSource, 1, put32(a[1], 0); return 1;)});
    // Completion is tracked by the graph itself.
    vt[I_SINK] = com_vtable("IMediaEventSink", {COM_UNK, COM_OK(Notify, 3)});
}
}  // namespace

u32 med::graph_create(u32 iid, u32 out) {
    if (!gok(iid) || !gok(out)) return E_PTR;
    build();
    auto* g = new Graph;
    u32 o = com_add(g, {vt[0], vt[1], vt[2], vt[3], vt[4], vt[5], vt[6], vt[7], vt[8], vt[9]});
    u32 r = vcall(o, 0, {o, iid, out});
    release(o);
    return r;
}
namespace {
static struct Reg { Reg() {
    for (const char* c : {"e436ebb3-524f-11ce-9f53-0020af0ba770", "e436ebb8-524f-11ce-9f53-0020af0ba770", "a3ecbc41-581a-4476-b693-a63340462d8b"})
        com_register(c, [](u32 iid, u32 out) { return graph_create(iid, out); });
} } reg;
}  // namespace

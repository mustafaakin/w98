// In-runtime self test for the media module, driven by tests/media/run.sh.
// Only registered when W98_MEDIA_TEST is set.
#include "media.h"
#include <sstream>

using namespace med;

namespace {
int fails;
#define CHECK(x) do { if (!(x)) { logf("FAIL %s:%d: %s", __FILE__, __LINE__, #x); fails++; } } while (0)
u32 V(const char* n, std::initializer_list<u32> a) { return call_api("msvfw32.dll", n, a); }
u32 A(const char* n, std::initializer_list<u32> a) { return call_api("avifil32.dll", n, a); }
u32 Wm(const char* n, std::initializer_list<u32> a) { return call_api("winmm.dll", n, a); }
std::string outdir;

std::string mci(const std::string& s, u32* err = nullptr) {
    u32 c = gstrdup(s); GTmp o(256);
    u32 r = Wm("mciSendStringA", {c, o, 256, 0});
    gfree(c);
    if (err) *err = r; else if (r) { logf("FAIL mci '%s' -> %u", s.c_str(), r); fails++; }
    return gstr(o);
}
u32 qi(u32 o, const char* g) { GTmp r(4); return vcall(o, 0, {o, guid_mem(g), r}) ? 0 : r32(r); }
u32 create(const char* c, const char* i) { GTmp r(4); return call_api("ole32.dll", "CoCreateInstance", {guid_mem(c), 0, 1, guid_mem(i), r}) ? 0 : r32(r); }
bool varied(const Image& im) { for (u32 c : im.px) if (c != im.px[0]) return true; return false; }
std::string base(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }

void test_movie(const std::string& path) {
    auto m = movie_open(path);
    CHECK(m);
    if (!m) return;
    logf("movie %s: %dx%d %.2ffps %.2fs audio=%u/%u", path.c_str(), m->w, m->h, m->fps, m->dur, m->has_audio() ? m->audio.fmt.rate : 0, m->audio.fmt.ch);
    CHECK(m->dur > 0);
    if (!m->has_video()) return;
    u64 t0 = now_us();
    int n = std::min(60, int(m->dur * m->fps));
    for (int i = 0; i < n; i++) m->at(i / m->fps + 1e-3);
    logf("  decoded %d frames in %.0f ms", n, (now_us() - t0) / 1000.0);
    int k = std::min(int(m->dur * m->fps) - 1, std::max(n, int(m->dur * m->fps / 3)));
    m->at(k / m->fps + 1e-3);
    CHECK(varied(m->frame));
    save_png(outdir + "/" + base(path) + "." + std::to_string(k) + ".png", m->frame.px.data(), m->w, m->h);
    CHECK(m->at(0) || k == 0);
    m->at(k / m->fps + 1e-3);
    CHECK(m->cur == k);
}

void test_avi(const std::string& path) {
    u32 p = gstrdup(path); GTmp o(256), info(256);
    A("AVIFileInit", {});
    if (A("AVIFileOpenA", {o, p, 0x20, 0})) { CHECK(!"AVIFileOpen"); return; }
    u32 f = r32(o);
    CHECK(!A("AVIFileInfoA", {f, info, 108}) && r32(info + 12) >= 1);
    CHECK(!A("AVIFileGetStream", {f, o, fourcc("vids"), 0}));
    u32 s = r32(o);
    CHECK(!A("AVIStreamInfoA", {s, info, 140}));
    u32 len = A("AVIStreamLength", {s}), handler = r32(info + 4), sugg = r32(info + 40);
    CHECK(len > 1 && len == r32(info + 32));
    CHECK(A("AVIStreamTimeToSample", {s, A("AVIStreamSampleToTime", {s, len / 2})}) == len / 2);
    CHECK(!A("AVIStreamReadFormat", {s, 0, 0, o}));
    GTmp fmt(r32(o) + 1100);
    CHECK(!A("AVIStreamReadFormat", {s, 0, fmt, o}));
    GTmp buf(sugg + 4096);
    // VCM, plain and extended.
    u32 hic = V("ICOpen", {fourcc("vidc"), handler, 2});
    if (!hic) hic = V("ICLocate", {fourcc("vidc"), handler, fmt, 0, 2});
    if (hic) {
        GTmp ii(568), out(1100);
        CHECK(V("ICGetInfo", {hic, ii, 568}) > 0);
        logf("  codec %s", wstr(ii + 56).c_str());
        CHECK(V("ICGetDisplayFormat", {hic, fmt, out, 16, 0, 0}) == hic);
        Dib d; CHECK(dib_parse_g(out, d));
        GTmp bits(d.stride() * d.h + 65536);
        CHECK(!V("ICSendMessage", {hic, ICM_BEGIN, fmt, out}));
        for (u32 i = 0; i < std::min<u32>(len, 10); i++) {
            CHECK(!A("AVIStreamRead", {s, i, 1, buf, sugg, o, 0}));
            w32(fmt + 20, r32(o));
            CHECK(s32(V("ICDecompress", {hic, i ? 0x08000000u : 0u, fmt, buf, out, bits})) >= 0);
        }
        V("ICSendMessage", {hic, ICM_END, 0, 0});
        GTmp ex(52);
        u32 v[13] = {0, fmt, buf, out, bits, 0, 0, u32(d.w), u32(d.h), 0, 0, u32(d.w), u32(d.h)};
        memcpy(MEM + ex.p, v, 52);
        CHECK(!V("ICSendMessage", {hic, 0x403C, ex, 52}));
        A("AVIStreamRead", {s, 0, 1, buf, sugg, o, 0}); w32(fmt + 20, r32(o));
        CHECK(s32(V("ICSendMessage", {hic, 0x403E, ex, 52})) >= 0);
        V("ICSendMessage", {hic, 0x403F, 0, 0});
        V("ICClose", {hic});
    } else CHECK(r32(fmt + 16) == 0);
    u32 g = A("AVIStreamGetFrameOpen", {s, 1});
    CHECK(g);
    if (g) {
        u32 fr = A("AVIStreamGetFrame", {g, len / 3});
        CHECK(fr && r32(fr) == 40);
        if (fr) {
            u32 dd = V("DrawDibOpen", {});
            CHECK(V("DrawDibDraw", {dd, 0, 0, 0, u32(-1), u32(-1), fr, 0, 0, 0, r32(fr + 4), r32(fr + 8), 0}));
            V("DrawDibClose", {dd});
        }
        CHECK(A("AVIStreamGetFrame", {g, 0}));
        A("AVIStreamGetFrameClose", {g});
    }
    if (!A("AVIFileGetStream", {f, o, fourcc("auds"), 0})) {
        u32 as = r32(o);
        CHECK(!A("AVIStreamRead", {as, 0, u32(-1), 0, 0, o, o + 4}) && r32(o) > 0);
        u32 n = r32(o); GTmp b(n);
        CHECK(!A("AVIStreamRead", {as, 0, u32(-1), b, n, o, o + 4}) && r32(o) == n);
        A("AVIStreamRelease", {as});
    }
    CHECK(!A("AVIStreamRelease", {s}) && !A("AVIFileRelease", {f}));
    A("AVIFileExit", {});
    gfree(p);
}

void test_mci(const std::string& path, u32 hwnd) {
    mci("open \"" + path + "\" alias mov style child parent " + std::to_string(hwnd));
    CHECK(atoi(mci("status mov window handle").c_str()) != 0);
    int w = 0, h = 0; sscanf(mci("where mov source").c_str(), "%*d %*d %d %d", &w, &h);
    CHECK(w > 0 && h > 0);
    mci("put mov destination at 0 0 640 480");
    mci("set mov time format milliseconds");
    mci("setaudio mov volume to 500");
    mci("play mov window notify");
    sched_sleep(400);
    CHECK(mci("status mov mode") == "playing");
    CHECK(atoi(mci("status mov position").c_str()) > 200);
    std::vector<u32> px; int cw, ch;
    if (host_capture(px, cw, ch)) save_png(outdir + "/mci.png", px.data(), cw, ch); else CHECK(!"no frame presented");
    mci("pause mov"); CHECK(mci("status mov mode") == "paused");
    int len = atoi(mci("status mov length").c_str());
    mci("play mov from " + std::to_string(std::max(0, len - 200)) + " fullscreen wait");
    CHECK(mci("status mov mode") == "stopped");
    mci("close mov");
    // MCIWnd
    u32 p = gstrdup(path);
    u32 mw = V("MCIWndCreateA", {hwnd, 0, 0x50000000, p});
    CHECK(mw);
    auto sm = [&](u32 m, u32 wp = 0, u32 lp = 0) { return call_api("user32.dll", "SendMessageA", {mw, m, wp, lp}); };
    CHECK(sm(0x400 + 100) && sm(0x400 + 104) > 0);
    CHECK(!sm(0x806) && sm(0x400 + 106) == 526);
    CHECK(!sm(0x808));
    call_api("user32.dll", "DestroyWindow", {mw});
    gfree(p);
}

void test_dshow(const std::string& path, u32 hwnd) {
    u32 g = create("e436ebb3-524f-11ce-9f53-0020af0ba770", "56a868a9-0ad4-11ce-b03a-0020af0ba770");
    CHECK(g); if (!g) return;
    u32 ctl = qi(g, "56a868b1-0ad4-11ce-b03a-0020af0ba770"), ev = qi(g, "56a868c0-0ad4-11ce-b03a-0020af0ba770"),
        win = qi(g, "56a868b4-0ad4-11ce-b03a-0020af0ba770"), au = qi(g, "56a868b3-0ad4-11ce-b03a-0020af0ba770"),
        pos = qi(g, "56a868b2-0ad4-11ce-b03a-0020af0ba770"), sk = qi(g, "36b73880-c2c8-11cf-8b46-00805f6cef60"),
        bv = qi(g, "56a868b5-0ad4-11ce-b03a-0020af0ba770");
    CHECK(ctl && ev && win && au && pos && sk && bv);
    u32 w = gwstr(path); GTmp o(32);
    CHECK(!vcall(g, 13, {g, w, 0}));
    CHECK(!vcall(win, 29, {win, hwnd}) && !vcall(win, 39, {win, 0, 0, 640, 480}));
    CHECK(!vcall(au, 7, {au, u32(-600)}));
    CHECK(!vcall(bv, 34, {bv, o, o + 4}) && r32(o) > 0);
    CHECK(!vcall(ev, 7, {ev, o})); u32 h = r32(o);
    CHECK(!vcall(sk, 10, {sk, o})); s64 dur = rd<s64>(o);
    CHECK(dur > 0);
    wr<s64>(o, std::max<s64>(0, dur - 3000000));
    CHECK(!vcall(sk, 14, {sk, o, 1, 0, 0}));
    CHECK(!vcall(ctl, 7, {ctl}));
    CHECK(call_api("kernel32.dll", "WaitForSingleObject", {h, 3000}) == 0);
    CHECK(!vcall(ev, 8, {ev, o, o + 4, o + 8, 0}) && r32(o) == 1);
    CHECK(vcall(ev, 8, {ev, o, o + 4, o + 8, 0}) == E_ABORT_);
    CHECK(!vcall(pos, 9, {pos, o}) && rd<double>(o) > 0);
    CHECK(!vcall(ctl, 9, {ctl}));
    // Unknown files complete at once.
    u32 bad = gwstr("D:\\nothing.xyz");
    CHECK(!vcall(g, 13, {g, bad, 0}) && !vcall(ctl, 7, {ctl}));
    CHECK(!vcall(ev, 9, {ev, 1000, o}) && r32(o) == 1);
    for (u32 i : {ctl, ev, win, au, pos, sk, bv}) release(i);
    CHECK(vcall(g, 2, {g}) == 0);
    gfree(w); gfree(bad);
}

void test_amstream(const std::string& path) {
    GTmp o(128);
    call_api("ddraw.dll", "DirectDrawCreate", {0, o, 0});
    u32 dd = r32(o);
    u32 mm = create("49c47ce5-9ba4-11d0-8212-00c04fc32c45", "bebe595c-9a6f-11d0-8fde-00c04fd9189d");
    CHECK(mm); if (!mm) return;
    u32 pv = guid_mem("a35ff56a-9fda-11d0-8fdf-00c04fd9189d"), pa = guid_mem("a35ff56b-9fda-11d0-8fdf-00c04fd9189d");
    CHECK(!vcall(mm, 12, {mm, 0, 0, 0}));
    CHECK(!vcall(mm, 15, {mm, dd, pv, 0, 0}) && !vcall(mm, 15, {mm, 0, pa, 1, 0}));
    u32 w = gwstr(path);
    CHECK(!vcall(mm, 16, {mm, w, 0}));
    CHECK(!vcall(mm, 4, {mm, pv, o})); u32 ms = r32(o);
    u32 vs = qi(ms, "f4104fce-9a70-11d0-8fde-00c04fd9189d");
    CHECK(vs && !vcall(vs, 9, {vs, o, 0, 0, 0}) && r32(o + 12) > 0);
    CHECK(!vcall(vs, 13, {vs, 0, 0, 0, o})); u32 smp = r32(o);
    CHECK(!vcall(smp, 8, {smp, o, o + 16})); u32 surf = r32(o);
    CHECK(!vcall(mm, 9, {mm, o})); s64 dur = rd<s64>(o);
    s64 at = std::max<s64>(0, dur - 2500000);
    CHECK(!vcall(mm, 10, {mm, u32(at), u32(at >> 32)}));
    CHECK(!vcall(mm, 7, {mm, 1}));
    int n = 0; u32 r; u64 t0 = now_us();
    while ((r = vcall(smp, 6, {smp, 0, 0, 0, 0})) == 0 && n < 100) n++;
    CHECK(r == 0x40003 && n > 0);
    logf("  amstream: %d frames in %.0f ms", n, (now_us() - t0) / 1000.0);
    for (u32 i : {surf, smp, vs, ms}) release(i);
    CHECK(vcall(mm, 2, {mm}) == 0);
    gfree(w);
}

// A stand-in for a game-supplied renderer filter.
int got_frames, got_eos, got_state; u32 f_pin, f_mem, f_enum;
u32 f_one(const Args&) { return 1; }
u32 f_ok(const Args&) { return 0; }
void test_sink(const std::string& path) {
#define U {"QI", 2, [](const Args& a) -> u32 { w32(a[2], r32(a[1]) == 0x56A8689D ? f_mem : a[0]); return 0; }}, {"AddRef", 0, f_one}, {"Release", 0, f_one}
    u32 ve = com_vtable("tEnum", {U, {"Next", 3, [](const Args& a) -> u32 { w32(a[2], f_pin); return 0; }}});
    u32 vm = com_vtable("tMem", {U, {"GetAllocator", 1, [](const Args& a) -> u32 { w32(a[1], 0); return E_FAIL_; }}, {"Notify", 2, f_ok}, {"Req", 1, f_ok},
        {"Receive", 1, [](const Args& a) -> u32 { GTmp o(4); vcall(a[1], 3, {a[1], o}); if (r32(o) && vcall(a[1], 11, {a[1]}) == 160 * 120 * 2) got_frames++; return 0; }}});
    u32 vp = com_vtable("tPin", {U, {"Connect", 2, f_ok}, {"ReceiveConnection", 2, f_ok}, {"Disconnect", 0, f_ok}, {"ConnectedTo", 1, f_ok},
        {"CMT", 1, f_ok}, {"Info", 1, f_ok}, {"Dir", 1, [](const Args& a) -> u32 { w32(a[1], 0); return 0; }}, {"Id", 1, f_ok}, {"Accept", 1, f_ok},
        {"Enum", 1, f_ok}, {"Int", 2, f_ok}, {"EOS", 0, [](const Args&) -> u32 { got_eos++; return 0; }}, {"BF", 0, f_ok}, {"EF", 0, f_ok}, {"Seg", 6, f_ok}});
    u32 vf = com_vtable("tFilter", {U, {"Cls", 1, f_ok}, {"Stop", 0, [](const Args&) -> u32 { got_state = 0; return 0; }},
        {"Pause", 0, [](const Args&) -> u32 { got_state = 1; return 0; }}, {"Run", 2, [](const Args&) -> u32 { got_state = 2; return 0; }},
        {"State", 2, f_ok}, {"Sync", 1, f_ok}, {"GetSync", 1, f_ok}, {"EnumPins", 1, [](const Args& a) -> u32 { w32(a[1], f_enum); return 0; }},
        {"Find", 2, f_ok}, {"Info", 1, f_ok}, {"Join", 2, f_ok}});
    f_enum = com_new(ve, 0); f_mem = com_new(vm, 0); f_pin = com_new(vp, 0);
    u32 g = create("e436ebb3-524f-11ce-9f53-0020af0ba770", "56a868a9-0ad4-11ce-b03a-0020af0ba770");
    CHECK(!vcall(g, 3, {g, com_new(vf, 0), 0}));
    u32 w = gwstr(path);
    CHECK(!vcall(g, 13, {g, w, 0}));
    u32 ctl = qi(g, "56a868b1-0ad4-11ce-b03a-0020af0ba770"), ev = qi(g, "56a868b6-0ad4-11ce-b03a-0020af0ba770"), sk = qi(g, "36b73880-c2c8-11cf-8b46-00805f6cef60");
    GTmp o(16);
    wr<s64>(o, 15000000); vcall(sk, 14, {sk, o, 1, 0, 0});
    vcall(ctl, 7, {ctl});
    CHECK(got_state == 2);
    CHECK(!vcall(ev, 9, {ev, 3000, o}));
    sched_sleep(50);
    CHECK(got_frames > 3 && got_eos == 1);
    vcall(ctl, 9, {ctl}); CHECK(got_state == 0);
    for (u32 i : {ctl, ev, sk}) release(i);
    CHECK(vcall(g, 2, {g}) == 0);
    gfree(w);
}

u32 run(const Args&) {
    outdir = getenv("W98_MEDIA_TEST");
    u32 cls = gstrdup("t");
    u32 hwnd = call_api("user32.dll", "CreateWindowExA", {0, cls, cls, 0x90000000, 0, 0, 640, 480, 0, 0, 0, 0});
    std::istringstream in(cfg.args);
    std::string f; bool first = true;
    while (std::getline(in, f, '|')) {
        if (f.empty()) continue;
        std::string l = lower(f);
        if (l.ends_with(".mid")) {
            mci("open \"" + f + "\" alias song"); mci("play song"); sched_sleep(1500);
            CHECK(mci("status song mode") == "playing"); mci("close song");
            continue;
        }
        test_movie(f);
        if (l == "d:\\t\\a.mpg") test_sink(f);
        if (l.ends_with(".avi")) test_avi(f);
        if (first) { first = false; test_mci(f, hwnd); test_dshow(f, hwnd); test_amstream(f); }
    }
    logf("media selftest: %d failures", fails);
    return fails ? 1 : 0;
}
struct Reg { Reg() { if (getenv("W98_MEDIA_TEST")) api_def("winmm.dll", "W98MediaTest", 0, run); } } reg;
}  // namespace

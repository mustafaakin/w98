// Tests for MIDI, mixer, MCI file devices, msacm32 and DirectSound extras. Included by test.cpp.
static std::map<std::string, std::function<u32(u32, u32)>>& comcls() { static std::map<std::string, std::function<u32(u32, u32)>> m; return m; }
void com_register(const std::string& c, std::function<u32(u32, u32)> f) { comcls()[c] = f; }
void builtin_dll(const std::string&) {}
u8 g_keys[256];

static int peak(int ms_) {
    FILE* f = fopen(getenv("W98_WAV"), "rb"); CHECK(f);
    int n = 44100 * ms_ / 1000; std::vector<s16> b(2 * n);
    fseek(f, -4 * n, SEEK_END); CHECK(fread(b.data(), 4, n, f) == size_t(n)); fclose(f);
    int p = 0; for (s16 v : b) p = std::max(p, abs(int(v)));
    return p;
}
static std::vector<u8> make_mid() {
    // 96 ppqn, 120 bpm: one beat = 0.5 s. Note held for two beats.
    std::vector<u8> t = {0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20, 0, 0xC0, 19, 0, 0x90, 60, 110, 0x81, 0x40, 60, 0, 0, 0xFF, 0x2F, 0};
    std::vector<u8> d = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, u8(t.size())};
    d.insert(d.end(), t.begin(), t.end());
    return d;
}

static void test_midi() {
    CHECK(W("midiOutGetNumDevs") == 1);
    CHECK(!W("midiOutGetDevCapsA", {0xFFFFFFFF, S, 52}) && (r32(S + 48) & 8));
    CHECK(!W("midiOutOpen", {S, 0xFFFFFFFF, 0x200, 0, 0x10000}));
    u32 h = r32(S);
    CHECK(msgs.back().m == 0x3C7);
    CHECK(!W("midiOutShortMsg", {h, 19 << 8 | 0xC0}));
    CHECK(!W("midiOutShortMsg", {h, 0x90 | 60 << 8 | 120 << 16}));
    ms(100); CHECK(peak(50) > 300);
    CHECK(!W("midiOutSetVolume", {h, 0})); ms(20); CHECK(peak(10) == 0);
    W("midiOutSetVolume", {h, 0xFFFFFFFF});
    u32 hd = galloc(64), sx = galloc(8);
    const u8 gm[] = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7}; memcpy(MEM + sx, gm, 6);
    w32(hd, sx); w32(hd + 4, 6);
    CHECK(W("midiOutLongMsg", {h, hd, 64}) == 64);
    CHECK(!W("midiOutPrepareHeader", {h, hd, 64}) && !W("midiOutLongMsg", {h, hd, 64}));
    CHECK((r32(hd + 16) & 1) && msgs.back().m == 0x3C9);
    ms(20); CHECK(peak(10) == 0);
    W("midiOutShortMsg", {h, 0x99 | 38 << 8 | 120 << 16}); ms(50); CHECK(peak(50) > 100);
    CHECK(!W("midiOutReset", {h}) && !W("midiOutClose", {h}));

    // midiStream
    w32(S + 4, 0xFFFFFFFF);
    CHECK(!W("midiStreamOpen", {S, S + 4, 1, 0x200, 0, 0x10000}));
    h = r32(S);
    w32(S + 8, 8); w32(S + 12, 100);
    CHECK(!W("midiStreamProperty", {h, S + 8, 0x80000001}));
    u32 ev[] = {0, 0, 0x01000000 | 100000,  // 100 ticks = 100 ms
                0, 0, 19 << 8 | 0xC0,
                50, 0, 0x40000000 | 0x90 | 64 << 8 | 120 << 16,
                100, 0, 0x80 | 64 << 8};
    u32 buf = galloc(sizeof ev); memcpy(MEM + buf, ev, sizeof ev);
    memset(MEM + hd, 0, 64); w32(hd, buf); w32(hd + 4, sizeof ev); w32(hd + 8, sizeof ev);
    W("midiOutPrepareHeader", {h, hd, 64});
    msgs.clear();
    CHECK(!W("midiStreamOut", {h, hd, 64}));
    ms(100); CHECK(msgs.empty() && peak(50) == 0);  // starts paused
    CHECK(!W("midiStreamRestart", {h}));
    ms(60); CHECK(msgs.size() == 1 && msgs[0].m == 0x3CA && r32(hd + 28) == 24);
    w32(S, 0x20); CHECK(!W("midiStreamPosition", {h, S, 12})); NEAR(r32(S + 4), 60, 2);
    ms(50); CHECK(peak(40) > 300);
    W("midiStreamPause", {h}); ms(200); CHECK(msgs.size() == 1);
    W("midiStreamRestart", {h}); ms(50);
    CHECK(msgs.size() == 2 && msgs[1].m == 0x3C9 && msgs[1].l == hd && (r32(hd + 16) & 1));
    CHECK(!W("midiStreamOut", {h, hd, 64}) && !W("midiStreamStop", {h}) && (r32(hd + 16) & 1));
    CHECK(!W("midiStreamClose", {h}));
    CHECK(W("midiInGetNumDevs") == 0 && W("waveInGetNumDevs") == 0);
}

static void test_mixer() {
    CHECK(W("mixerGetNumDevs") == 1 && !W("mixerOpen", {S, 0, 0, 0, 0}));
    u32 h = r32(S), l = galloc(168), lc_ = galloc(24), c = galloc(148), d = galloc(24);
    CHECK(!W("mixerGetDevCapsA", {h, S, 48}) && r32(S + 44) == 1);
    w32(l, 168); w32(l + 24, 0x1008);
    CHECK(!W("mixerGetLineInfoA", {h, l, 0x80000003}) && r32(l + 36) == 2);
    w32(lc_, 24); w32(lc_ + 4, r32(l + 12)); w32(lc_ + 8, 0x50030001); w32(lc_ + 12, 1); w32(lc_ + 16, 148); w32(lc_ + 20, c);
    CHECK(!W("mixerGetLineControlsA", {h, lc_, 0x80000002}) && r32(c + 104) == 65535);
    w32(d, 24); w32(d + 4, r32(c + 4)); w32(d + 8, 1); w32(d + 16, 4); w32(d + 20, S);
    CHECK(!W("mixerGetControlDetailsA", {h, d, 0x80000000}) && r32(S) == 65535);
    fs["long.wav"] = make_wav(22050, 22050, 8000);
    CHECK(W("PlaySoundA", {gstrdup("long.wav"), 0, 0x20001}));
    w32(S, 32768); CHECK(!W("mixerSetControlDetails", {h, d, 0x80000000}));
    ms(20); NEAR(level().first, 4000, 3);
    w32(S, 65535); W("mixerSetControlDetails", {h, d, 0x80000000});
    w32(d + 4, 2); w32(S, 1); W("mixerSetControlDetails", {h, d, 0});  // master mute
    ms(20); CHECK(level().first == 0);
    w32(S, 0); W("mixerSetControlDetails", {h, d, 0});
    W("PlaySoundA", {0, 0, 0});
    w32(l + 24, 0x1003); CHECK(W("mixerGetLineInfoA", {h, l, 3}) == 1024);
    CHECK(!W("mixerClose", {h}));
}

static void test_mcifile() {
    fs["song.mid"] = make_mid();
    fs["half.wav"] = make_wav(22050, 11025, 5000);
    CHECK(mci("open half.wav alias w") != "");
    CHECK(W("mciGetDeviceIDA", {gstrdup("w")}) != 0);
    CHECK(mci("status w length") == "500");
    mci("set w time format samples"); CHECK(mci("status w length") == "11025");
    msgs.clear();
    mci("play w notify"); ms(100);
    CHECK(mci("status w mode") == "playing"); NEAR(level().first, 5000, 2);
    NEAR(atoi(mci("status w position").c_str()), 2205, 30);
    mci("pause w"); ms(100); CHECK(mci("status w mode") == "paused");
    CHECK(msgs.size() == 1 && msgs[0].w == 4);
    msgs.clear();
    mci("play w notify"); ms(450);
    CHECK(msgs.size() == 1 && msgs[0].w == 1 && mci("status w mode") == "stopped");
    mci("seek w to start"); CHECK(mci("status w position") == "0");
    mci("close w");

    u32 p = galloc(32);
    w32(p + 8, gstrdup("sequencer")); w32(p + 12, gstrdup("song.mid"));
    CHECK(!W("mciSendCommandA", {0, 0x803, 0x2200, p}));
    u32 id = r32(p + 4);
    auto st = [&](u32 item) { w32(p + 8, item); CHECK(!W("mciSendCommandA", {id, 0x814, 0x100, p})); return r32(p + 4); };
    CHECK(st(1) == 1000 && st(0x4002) == 120 && st(0x400A) == 1216);
    w32(p, 0x300); w32(p + 4, 0); msgs.clear();
    CHECK(!W("mciSendCommandA", {id, 0x806, 5, p}));
    ms(300); CHECK(st(4) == 526 && peak(100) > 300);
    ms(800); CHECK(st(4) == 525 && msgs.size() == 1 && msgs[0].w == 1 && msgs[0].l == id);
    w32(p + 4, 0x4001); CHECK(!W("mciSendCommandA", {id, 0x80D, 0x400, p}) && st(1) == 8);
    CHECK(!W("mciSendCommandA", {0xFFFFFFFF, 0x804, 0, 0}));
    CHECK(W("mciSendCommandA", {id, 0x808, 0, 0}) == 257);
    u64 t = now_us();
    mci("play half.wav wait"); CHECK(now_us() - t >= 490000);
    mci("close all");
    strcpy((char*)MEM + S + 256, "open cdaudio shareable wait");
    CHECK(!W("mciSendStringA", {S + 256, S + 256, 128, 0}) && atoi(gstr(S + 256)) > 0);
    strcpy((char*)MEM + S + 256, "status cdaudio type track 2 wait");
    CHECK(!W("mciSendStringA", {S + 256, S + 256, 128, 0}) && !strcmp(gstr(S + 256), "audio"));
    mci("close all");
    mci("open avivideo"); CHECK(mci("capability avivideo has video") == "true"); mci("close avivideo");
}

static u32 AC(const char* n, std::vector<u32> a) { u32 f = api_find("msacm32.dll", n); CHECK(f); return invoke(f, a); }
static void acm_run(u32 sf, u32 df, u32 src, u32 n, u32& out, u32& made) {
    CHECK(!AC("acmStreamOpen", {S, 0, sf, df, 0, 0, 0, 0}));
    u32 h = r32(S);
    CHECK(!AC("acmStreamSize", {h, n, S, 0}));
    u32 cap = r32(S), hd = galloc(84); out = galloc(cap);
    w32(hd, 84); w32(hd + 12, src); w32(hd + 16, n); w32(hd + 28, out); w32(hd + 32, cap);
    CHECK(AC("acmStreamConvert", {h, hd, 0}) == 514);
    CHECK(!AC("acmStreamPrepareHeader", {h, hd, 0}) && !AC("acmStreamConvert", {h, hd, 0x14}));
    CHECK(r32(hd + 20) == n && (r32(hd + 4) & 0x10000));
    made = r32(hd + 36);
    CHECK(!AC("acmStreamUnprepareHeader", {h, hd, 0}) && !AC("acmStreamClose", {h, 0}));
}
static void test_acm() {
    CHECK(!AC("acmMetrics", {0, 50, S}) && r32(S) == 50);
    u32 pf = fmt(22050, 2, 16);
    const int N = 22050;
    u32 src = galloc(N * 4);
    for (int i = 0; i < N; i++) { w16(src + 4 * i, s16(8000 * sin(i * 0.05))); w16(src + 4 * i + 2, s16(6000 * sin(i * 0.03))); }
    for (u32 tag : {2u, 0x11u, 6u, 7u}) {
        u32 cf = galloc(50), of = galloc(50); w16(cf, tag);
        CHECK(!AC("acmFormatSuggest", {0, pf, cf, 50, 0x10000}) && r16(cf) == tag);
        u32 spb = tag == 2 || tag == 0x11 ? r16(cf + 18) : 1;
        u32 n = N / spb * spb * 4, enc, en, dec, dn;
        acm_run(pf, cf, src, n, enc, en);
        CHECK(en == N / spb * r16(cf + 12));
        CHECK(!AC("acmFormatSuggest", {0, cf, of, 50, 0}) && r16(of) == 1 && r16(of + 14) == 16);
        acm_run(cf, of, enc, en, dec, dn);
        CHECK(dn == n);
        double err = 0;
        for (u32 i = 0; i < n / 2; i++) err += abs(rd<s16>(dec + 2 * i) - rd<s16>(src + 2 * i));
        CHECK(err / (n / 2) < 600);
    }
    u32 o, n;
    acm_run(pf, fmt(44100, 1, 8), src, 4000, o, n);
    NEAR(n, 2000, 2);
    int cnt = 0;
    CHECK(!AC("acmDriverEnum", {callback([&](std::vector<u32>) { cnt++; return 1u; }), 0, 0}) && cnt == 4);
}

static void test_dsextra() {
    CHECK(D("DirectSoundCaptureCreate", {0, S, 0}) == 0x88780078);
    CHECK(D("DirectSoundCreate8", {0, S, 0}) == 0);
    u32 ds = r32(S);
    CHECK(qi(ds, 0xC50A7E93) == ds); M(ds, RELEASE);
    CHECK(!M(ds, 11, {S}) && r32(S) == 0);
    u32 b = mkbuf(ds, 0x10, 4000, fmt(22050, 1, 16));
    u32 ks = qi(b, 0x31EFAC30); CHECK(ks);
    w32(S, 7); CHECK(s32(M(ks, 5, {galloc(16), 1, S})) < 0 && r32(S) == 0);
    CHECK(s32(M(ks, 4, {galloc(16), 1, 0, 0, S, 4})) < 0);
    M(ks, RELEASE); M(b, RELEASE); CHECK(M(ds, RELEASE) == 0);
    u32 g = galloc(16); w32(g, 0x279AFA83);
    CHECK(!comcls()["47d4d946-62e8-11cf-93bc-444553540000"](g, S));
    ds = r32(S); CHECK(!M(ds, 10, {0}) && M(ds, 10, {0}) != 0); M(ds, RELEASE);
}

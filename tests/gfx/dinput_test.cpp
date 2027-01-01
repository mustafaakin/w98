// DirectInput 7/8, joystick and force feedback tests.
#include "rtstub.h"
int g_mx, g_my;
void padmap_init() {}
void padmap_joy_polled() {}

enum { QI, ADDREF, RELEASE, CREATE, ENUM, STATUS, CP, INIT, FIND, CREATEEX };
enum { CAPS = 3, ENUMOBJ, GETPROP, SETPROP, ACQ, UNACQ, STATE, DATA, FMT, EVENT, COOP, OBJINFO, DEVINFO, DCP, DINIT,
       CREATEFX, ENUMFX, FXINFO, FFSTATE, FFCMD, ENUMCREATED, ESCAPE, POLL, SEND, ENUMFILE, WRITEFILE, BUILDMAP, SETMAP, IMGINFO };
enum { FXINIT = 3, FXGUID, FXGET, FXSET, FXSTART, FXSTOP, FXSTATUS, FXDL, FXUNLOAD };

static u32 M(u32 o, int i, std::initializer_list<u32> a = {}) {
    std::vector<u32> v{o}; v.insert(v.end(), a);
    return invoke(r32(r32(o) + 4 * i), v.data(), v.size());
}
static u32 G(u32 g) { return put({g, 0, 0, 0}); }
static u32 out;
static u32 got() { u32 v = r32(out); w32(out, 0); return v; }

static std::vector<u32> seen;
static u32 cb_dev, cb_obj, cb_fx;
static u32 prop(u32 obj, u32 how, u32 a, u32 b = 0) { return put({24, 16, obj, how, a, b}); }

// c_dfDIJoystick-like format
static u32 joyfmt() {
    u32 gx = G(0xA36D02E0), gy = G(0xA36D02E1), gz = G(0xA36D02E2);
    std::vector<u32> e = {gx, 0, 0x80FFFF03, 0x100, gy, 4, 0x80FFFF03, 0x100, gz, 8, 0x80FFFF03, 0x100};
    for (u32 i = 0; i < 4; i++) e.insert(e.end(), {0, 32 + 4 * i, 0x80FFFF10, 0});
    for (u32 i = 0; i < 32; i++) e.insert(e.end(), {0, 48 + i, 0x80FFFF0C, 0});
    return put({24, 16, 1, 80, u32(e.size() / 4), put(e.data(), e.size() * 4)});
}

static void test_joy(u32 d) {
    u32 c = galloc(44); w32(c, 44);
    CHECK(!M(d, CAPS, {c}) && (r32(c + 4) & 0x100) && r32(c + 12) == 2 && r32(c + 16) == 10 && r32(c + 20) == 1);
    seen.clear(); CHECK(!M(d, ENUMOBJ, {cb_obj, 0, 0x01000003}) && seen.size() == 2);
    CHECK(!M(d, FMT, {joyfmt()}));
    CHECK(!M(d, SETPROP, {4, prop(0, 0, u32(-1000), 1000)}));
    CHECK(!M(d, SETPROP, {1, prop(0, 0, 16)}));
    u32 s = galloc(80);
    CHECK(M(d, STATE, {80, s}) == 0x8007000c);
    CHECK(!M(d, ACQ));
    g_pad = {true, 1, -0.5f, 1 | 0x800};
    CHECK(!M(d, POLL) && !M(d, STATE, {80, s}));
    CHECK(s32(r32(s)) == 1000 && s32(r32(s + 4)) == -500 && r32(s + 8) == 0);
    CHECK(r32(s + 32) == 9000 && r32(s + 36) == ~0u && r8(s + 48) == 0x80 && r8(s + 49) == 0);
    u32 buf = galloc(20 * 16), n = put({16});
    CHECK(!M(d, DATA, {20, buf, n, 0}) && r32(n) == 4);
    // triggers as pedals
    g_pad = {true, 0, 0, 0x2000};
    M(d, STATE, {80, s});
    CHECK(s32(r32(s + 4)) == -1000 && r8(s + 57) == 0x80 && r32(s + 32) == ~0u);
    // deadzone
    CHECK(!M(d, SETPROP, {5, prop(0, 1, 2000)}));
    u32 p = prop(0, 1, 0);
    CHECK(!M(d, GETPROP, {5, p}) && r32(p + 16) == 2000);
    g_pad = {true, 0.1f, 0, 0};
    M(d, STATE, {80, s}); CHECK(r32(s) == 0);
    g_pad = {true, 0.6f, 0, 0};
    M(d, STATE, {80, s}); CHECK(abs(s32(r32(s)) - 500) <= 1);
    g_pad = {true, 0, 0, 0};

    // force feedback
    seen.clear(); CHECK(!M(d, ENUMFX, {cb_fx, 0, 0}) && seen.size() == 11);
    seen.clear(); CHECK(!M(d, ENUMFX, {cb_fx, 0, 4}) && seen.size() == 4);
    u32 info = galloc(292); w32(info, 292);
    CHECK(!M(d, FXINFO, {info, G(0x13541C27)}) && (r32(info + 20) & 0xff) == 4 && !strcmp(gstr(info + 32), "Spring"));
    u32 eff = put({56, 0x12, 500000, 0, 8000, ~0u, 0, 2, put({0, 4}), put({100, 200}), 0, 4, put({5000}), 0});
    CHECK(!M(d, CREATEFX, {G(0x13541C20), eff, out, 0}));
    u32 fx = got(); REQUIRE(fx);
    u32 g = galloc(16);
    CHECK(!M(fx, FXGUID, {g}) && r32(g) == 0x13541C20);
    u32 back = put({56, 0, 0, 0, 0, 0, 0, 2, galloc(8), galloc(8), 0, 4, galloc(4), 0});
    CHECK(!M(fx, FXGET, {back, 0x3ff}) && r32(back + 16) == 8000 && r32(r32(back + 36) + 4) == 200 && r32(r32(back + 48)) == 5000);
    u32 st = galloc(4);
    CHECK(!M(fx, FXSTART, {1, 0}) && !M(fx, FXSTATUS, {st}) && r32(st) == 1);
    tick(600);
    CHECK(!M(fx, FXSTATUS, {st}) && r32(st) == 0);
    w32(eff + 8, ~0u);
    CHECK(!M(fx, FXSET, {eff, 0x20000001}) && !M(fx, FXSTATUS, {st}) && r32(st) == 1);
    CHECK(!M(d, FFSTATE, {st}) && (r32(st) & 0x50) == 0x50 && !(r32(st) & 3));
    CHECK(!M(d, FFCMD, {2}) && !M(fx, FXSTATUS, {st}) && r32(st) == 0);
    CHECK(!M(fx, FXDL) && !M(fx, FXSTOP) && !M(fx, FXUNLOAD) && !M(fx, RELEASE));
    CHECK(!M(d, UNACQ));
}

int main() {
    rt_init();
    out = galloc(4);
    cb_dev = api_thunk("cb", 2, [](const Args& a) -> u32 { seen.push_back(r32(a[0] + 36)); return 1; });
    cb_obj = api_thunk("cb", 2, [](const Args& a) -> u32 { seen.push_back(r32(a[0] + 24)); return 1; });
    cb_fx = api_thunk("cb", 2, [](const Args& a) -> u32 { seen.push_back(r32(a[0] + 20)); return 1; });
    g_game.controls = "race";
    init_dinput();

    // DirectInput 7
    CHECK(!call("DirectInputCreateEx", {0, 0x700, G(0x9A4CB684), out, 0}));
    u32 di = got(); REQUIRE(di);
    g_pad = {true, 0, 0, 0};
    seen.clear(); M(di, ENUM, {4, cb_dev, 0, 1}); CHECK(seen.empty());
    g_game.joystick = true;
    M(di, ENUM, {4, cb_dev, 0, 1}); CHECK(seen.size() == 1 && (seen[0] & 0xff) == 4);
    seen.clear(); M(di, ENUM, {0, cb_dev, 0, 0x100}); CHECK(seen.size() == 1);
    CHECK(!M(di, CREATEEX, {G(0x6F1D2B70), G(0x57D7C6BC), out, 0}));
    u32 d = got(); REQUIRE(d);
    test_joy(d);
    CHECK(!M(d, QI, {G(0x5944E682), out}) && got() == d);
    CHECK(M(di, CREATEEX, {G(0x6F1D2B70), G(0x1234), out, 0}) == 0x80004002);

    // keyboard via CoCreateInstance, wide
    auto& cc = classes["25e609e0-b259-11cf-bfc7-444553540000"];
    REQUIRE(cc);
    CHECK(!cc(G(0x89521361), out));
    di = got();
    CHECK(!M(di, INIT, {0, 0x500}));
    CHECK(!M(di, CREATE, {G(0x6F1D2B61), out, 0}));
    u32 k = got();
    u32 info = galloc(1100); w32(info, 1100);
    CHECK(!M(k, DEVINFO, {info}) && r16(info + 40) == 'K' && r16(info + 560) == 'K');
    CHECK(M(k, CREATEFX, {G(0x13541C20), 0, out, 0}) != 0);

    // DirectInput 8
    CHECK(call("DirectInput8Create", {0, 0x800, G(0x89521360), out, 0}) == 0x80004002);
    CHECK(!call("DirectInput8Create", {0, 0x800, G(0xBF798030), out, 0}));
    u32 d8 = got(); REQUIRE(d8);
    seen.clear(); M(d8, ENUM, {0, cb_dev, 0, 1});
    CHECK(seen.size() == 3 && (seen[0] & 0xff) == 0x12 && (seen[1] & 0xff) == 0x13 && (seen[2] & 0xff) == 0x15);
    seen.clear(); M(d8, ENUM, {4, cb_dev, 0, 1}); CHECK(seen.size() == 1);
    seen.clear(); M(d8, ENUM, {0x15, cb_dev, 0, 1}); CHECK(seen.size() == 1);
    CHECK(!M(d8, CREATE, {G(0x6F1D2B70), out, 0}));
    d = got(); REQUIRE(d);
    test_joy(d);

    // action map
    u32 acts = galloc(80);
    w32(acts, 77); w32(acts + 4, 0x01008a01);
    w32(acts + 40, 88); w32(acts + 44, 0xFF004401);
    u32 af = galloc(400);
    w32(af, 328); w32(af + 4, 40); w32(af + 8, 8); w32(af + 12, 2); w32(af + 16, acts);
    w32(af + 40, 8); w32(af + 44, u32(-100)); w32(af + 48, 100);
    CHECK(!M(d, BUILDMAP, {af, 0, 0}) && r32(acts + 36) && r32(acts + 76));
    CHECK(!M(d, SETMAP, {af, 0, 0}) && !M(d, ACQ));
    g_pad = {true, -1, 0, 1};
    u32 buf = galloc(160), n = put({8});
    CHECK(!M(d, DATA, {20, buf, n, 0}) && r32(n) == 2 && s32(r32(buf + 4)) == -100 && r32(buf + 16) == 77 && r32(buf + 36) == 88);
    g_pad = {true, 0, 0, 0};
    seen.clear();
    u32 cbs = api_thunk("cb", 5, [](const Args& a) -> u32 { seen.push_back(a[1]); return 1; });
    CHECK(!M(d8, 9, {0, af, cbs, 0, 0x4000}) && seen.size() == 3);

    // mouse
    CHECK(!M(d8, CREATE, {G(0x6F1D2B60), out, 0}));
    u32 m = got();
    M(m, ACQ); dinput_mouse(5, -3, -1, false); dinput_mouse(0, 0, 0, true);
    u32 s = galloc(16);
    CHECK(!M(m, STATE, {16, s}) && r32(s) == 5 && s32(r32(s + 4)) == -3 && r8(s + 12) == 0x80);
    CHECK(!M(d8, RELEASE));
    return rt_done("dinput");
}

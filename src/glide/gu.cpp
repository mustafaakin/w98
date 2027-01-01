// Glide utility layer.
#include "glide.h"
#include <cctype>
#include <cstdio>

using namespace gl;

// ---- presets ----
GLAPI(guAlphaSource, 1, 4) {
    switch (a[0]) {
    case 0: alpha_combine(CF_LOCAL, 0, LOC_CONST, OTH_CONST, false); break;
    case 1: alpha_combine(CF_LOCAL, 0, LOC_ITER, OTH_CONST, false); break;
    case 2: alpha_combine(CF_SCALE_OTHER, FAC_ONE, LOC_CONST, OTH_TEX, false); break;
    case 3: alpha_combine(CF_SCALE_OTHER, FAC_LOCAL, LOC_ITER, OTH_TEX, false); break;
    }
    return 0;
}
GLAPI(guColorCombineFunction, 1, 4) {
    enum { SO = CF_SCALE_OTHER, SL = CF_SCALE_OTHER_ADD_LOCAL, SA = CF_SCALE_OTHER_ADD_LOCAL_ALPHA, I = LOC_ITER, C = LOC_CONST, T = OTH_TEX, N = OTH_CONST };
    static const u8 tab[17][5] = {
        {CF_ZERO, 0, C, N}, {CF_LOCAL, 0, C, N}, {CF_LOCAL, 0, I, N}, {CF_LOCAL, 0, I, N},
        {SO, FAC_ONE, C, T}, {SO, FAC_LOCAL, C, T}, {SO, FAC_LOCAL, I, T}, {SO, FAC_LOCAL, I, T},
        {SA, FAC_LOCAL, I, T}, {SO, FAC_LOCAL_ALPHA, C, T}, {SL, FAC_LOCAL_ALPHA, I, T}, {SL, FAC_ONE, I, T},
        {CF_SCALE_OTHER_MINUS_LOCAL, FAC_ONE, I, T}, {CF_BLEND, FAC_TEX_ALPHA, C, OTH_ITER},
        {SL, FAC_LOCAL_ALPHA, I, T}, {SA, FAC_LOCAL, I, T}, {CF_ZERO, 0, C, N, 1},
    };
    G.s.delta0 = a[0] == 3 || a[0] == 7;
    if (a[0] < 17) { auto* e = tab[a[0]]; color_combine(e[0], e[1], e[2], e[3], e[4]); }
    return 0;
}
static void tc_fn(int tmu, u32 f) {
    static const u8 tab[11][3] = {
        {CF_ZERO, 0}, {CF_LOCAL, 0}, {CF_SCALE_OTHER, FAC_ONE}, {CF_SCALE_OTHER_ADD_LOCAL, FAC_ONE},
        {CF_SCALE_OTHER, FAC_LOCAL}, {CF_SCALE_OTHER_MINUS_LOCAL, FAC_ONE}, {CF_BLEND, 0xc}, {CF_BLEND, 4},
        {CF_BLEND, 0xd}, {CF_BLEND, 5}, {CF_ZERO, 0, 1},
    };
    if (f < 11) tex_combine(tmu, tab[f][0], tab[f][1], tab[f][0], tab[f][1], tab[f][2], tab[f][2]);
}
GLAPI(grTexCombineFunction, 2, 8) { tc_fn(a.i(0), a[1]); return 0; }
GLAPI(guTexCombineFunction, 2, 8) { tc_fn(a.i(0), a[1]); return 0; }

// ---- fog ----
static float fogw(int i) { return float(pow(2.0, 3.0 + (i >> 2))) / (8 - (i & 3)); }
static u8 fogb(float f) { return f > 0 ? u8(std::min(f, 1.f) * 255.f) : 0; }
// The real function returns in x87 st(0); ApiFn can only return the float bits in EAX.
static struct FogStub {
    FogStub() {
        glide2_def("_guFogTableIndexToW@4", 1, [](const Args& a) -> u32 { float f = fogw(a.i(0)); u32 u; memcpy(&u, &f, 4); return u; });
    }
} fog_stub;
GLAPI(guFogGenerateExp, 2, 8) {
    if (!gok(a[0])) return 0;
    float d = a.f(1), sc = 1.f / (1.f - expf(-d * fogw(63)));
    for (int i = 0; i < 64; i++) w8(a[0] + i, fogb((1.f - expf(-d * fogw(i))) * sc));
    return 0;
}
GLAPI(guFogGenerateExp2, 2, 8) {
    if (!gok(a[0])) return 0;
    float d = a.f(1), m = d * fogw(63), sc = 1.f / (1.f - expf(-m * m));
    for (int i = 0; i < 64; i++) { float p = d * fogw(i); w8(a[0] + i, fogb((1.f - expf(-p * p)) * sc)); }
    return 0;
}
GLAPI(guFogGenerateLinear, 3, 12) {
    if (!gok(a[0])) return 0;
    float n = a.f(1), f = a.f(2);
    for (int i = 0; i < 64; i++) w8(a[0] + i, fogb((std::min(fogw(i), 65535.f) - n) / (f - n)));
    return 0;
}

// ---- misc ----
GLAPI(guEndianSwapWords, 1, 4) { return a[0] >> 16 | a[0] << 16; }
GLAPI(guEndianSwapBytes, 1, 4) { return __builtin_bswap16(u16(a[0])); }
GLAPI(guEncodeRLE16, 4, 16) {
    u32 n = a[2] * a[3], out = 0;
    if (!gok(a[1]) || n > (1 << 24)) return 0;
    for (u32 i = 0; i < n;) {
        u16 c = r16(a[1] + 2 * i);
        u32 len = 1;
        while (i + len < n && len < 0x7fff && r16(a[1] + 2 * (i + len)) == c) len++;
        if (gok(a[0])) w32(a[0] + out, len << 16 | c);
        out += 4; i += len;
    }
    return out;
}
GLAPI(guTexCreateColorMipMap, 0, 0) {
    static const u16 cs[9] = {0xF800, 0x07e0, 0x001F, 0xFFFF, 0, 0xF800, 0x07e0, 0x001f, 0xFFFF};
    u32 p = galloc(2 * 87381), o = p;
    if (p) for (int l = 0; l < 9; l++) for (int i = 0; i < (256 >> l) * (256 >> l); i++, o += 2) w16(o, cs[l]);
    return p;
}
GLAPI(guMovieStart, 0, 0) { return 0; }
GLAPI(guMovieStop, 0, 0) { return 0; }
GLAPI(guMovieSetName, 1, 4) { return 0; }

// ---- gu texture manager ----
enum { M_SST, M_VALID, M_W, M_H, M_ASP, M_DATA, M_FMT, M_MIP, M_MAG, M_MIN, M_CS, M_CT, M_TLOD, M_TMODE, M_BIAS, M_SMALL, M_LARGE, M_TMU, M_EO, M_BASE, M_TRI };
constexpr u32 MSIZE = 196, MAXM = 1024;
static u32 g_mm, g_nmm, g_free[NTMU];

void gl::gu_reset() {
    g_nmm = 0;
    for (int i = 0; i < NTMU; i++) { g_free[i] = 0; G.s.tmu[i].mmid = ~0u; }
    if (g_mm) memset(gptr(g_mm), 0, MSIZE * MAXM);
}
static u32 mm(u32 id) { return id < g_nmm ? g_mm + id * MSIZE : 0; }
static u32 mf(u32 m, int f) { return r32(m + 4 * f); }
static void ms(u32 m, int f, u32 v) { w32(m + 4 * f, v); }
static GrTexInfo minfo(u32 m) { return {s32(mf(m, M_SMALL)), s32(mf(m, M_LARGE)), s32(mf(m, M_ASP)), s32(mf(m, M_FMT)), mf(m, M_DATA)}; }
static u32 mstart(u32 m) {
    GrTexInfo i = minfo(m);
    return mf(m, M_BASE) - tex_base(0, i.large_lod, i.aspect, i.format, mf(m, M_EO));
}

GLAPI(guTexMemReset, 0, 0) { gu_reset(); return 0; }
GLAPI(guTexMemQueryAvail, 1, 4) { return a[0] < NTMU ? TEXMEM - g_free[a[0]] : 0; }
GLAPI(guTexGetCurrentMipMap, 1, 4) { return a[0] < NTMU ? G.s.tmu[a[0]].mmid : ~0u; }
GLAPI(guTexGetMipMapInfo, 1, 4) { return mm(a[0]); }
GLAPI(guTexAllocateMemory, 15, 60) {
    u32 tmu = a[0], eo = a[1] & 3;
    u32 need = tex_mem_required(a.i(6), a.i(7), a.i(8), a.i(4), eo);
    if (tmu >= NTMU || !eo || !tex_valid(a.i(6), a.i(7), a.i(8), a.i(4)) || g_nmm >= MAXM) return ~0u;
    if (g_free[tmu] < 0x200000 && g_free[tmu] + need > 0x200000) g_free[tmu] = 0x200000;
    if (TEXMEM - g_free[tmu] < need) return ~0u;
    if (!g_mm && !(g_mm = galloc(MSIZE * MAXM))) return ~0u;
    u32 id = g_nmm++, m = mm(id);
    memset(gptr(m), 0, MSIZE);
    ms(m, M_VALID, 1); ms(m, M_W, a[2]); ms(m, M_H, a[3]); ms(m, M_ASP, a[8]); ms(m, M_FMT, a[4]); ms(m, M_MIP, a[5]);
    ms(m, M_MAG, a[12]); ms(m, M_MIN, a[11]); ms(m, M_CS, a[9]); ms(m, M_CT, a[10]);
    float b = a.f(13);
    ms(m, M_BIAS, std::isfinite(b) ? int((std::clamp(b, -8.f, 7.75f) + .125f) / .25f) & 63 : 0);
    ms(m, M_SMALL, a[6]); ms(m, M_LARGE, a[7]); ms(m, M_TMU, tmu); ms(m, M_EO, eo);
    ms(m, M_BASE, tex_base(g_free[tmu], a.i(7), a.i(8), a.i(4), eo)); ms(m, M_TRI, a[14]);
    g_free[tmu] += need;
    return id;
}
GLAPI(guTexChangeAttributes, 12, 48) {
    u32 m = mm(a[0]);
    if (!m) return 0;
    static const int f[11] = {M_W, M_H, M_FMT, M_MIP, M_SMALL, M_LARGE, M_ASP, M_CS, M_CT, M_MIN, M_MAG};
    for (int i = 0; i < 11; i++) if (a.i(i + 1) != -1) ms(m, f[i], a[i + 1]);
    return 1;
}
static u32 dl_level(u32 m, int lod, u32 src) {
    GrTexInfo i = minfo(m);
    if (!tex_valid(i.small_lod, i.large_lod, i.aspect, i.format) || lod < i.large_lod || lod > i.small_lod || !gok(src)) return src;
    tex_download_level(mf(m, M_TMU), mstart(m), lod, i.large_lod, i.aspect, i.format, mf(m, M_EO), MEM + src, 0, 255);
    G.dirty = true;
    return src + tex_host_size(lod, i.aspect, i.format);
}
GLAPI(guTexDownloadMipMap, 3, 12) {
    u32 m = mm(a[0]);
    if (!m) return 0;
    ms(m, M_DATA, a[1]);
    GrTexInfo i = minfo(m);
    if ((i.format == TF_YIQ || i.format == TF_AYIQ) && gok(a[2])) memcpy(gptr(m + 84), gptr(a[2]), 112);
    u32 src = a[1];
    if (tex_valid(i.small_lod, i.large_lod, i.aspect, i.format))
        for (int l = i.large_lod; l <= i.small_lod; l++) src = dl_level(m, l, src);
    return 0;
}
GLAPI(guTexDownloadMipMapLevel, 3, 12) {
    u32 m = mm(a[0]);
    if (m && gok(a[2])) w32(a[2], dl_level(m, a.i(1), r32(a[2])));
    return 0;
}
static void gu_source(u32 id) {
    u32 m = mm(id);
    if (!m) return;
    GrTexInfo i = minfo(m);
    u32 tmu = mf(m, M_TMU);
    if (tmu >= NTMU || !tex_valid(i.small_lod, i.large_lod, i.aspect, i.format)) return;
    TmuState& t = G.s.tmu[tmu];
    tex_source(tmu, mstart(m), mf(m, M_EO), i);
    t.mmid = id;
    t.mip = mf(m, M_MIP); t.lodblend = mf(m, M_TRI) != 0;
    t.minf = mf(m, M_MIN) == 1; t.magf = mf(m, M_MAG) == 1;
    t.clamp_s = mf(m, M_CS) == 1; t.clamp_t = mf(m, M_CT) == 1;
    int b = mf(m, M_BIAS) & 63;
    t.lodbias = (b & 32 ? b - 64 : b) / 4.f;
    t.ncc = 0;
    if (i.format == TF_YIQ || i.format == TF_AYIQ) { t.ncc = tmu; tex_table(tmu, MEM + m + 84, 0, 11); }
}
GLAPI(guTexSource, 1, 4) { gu_source(a[0]); return 0; }

// ---- multipass helpers, mapped onto the two TMUs ----
static u32 g_mp[2] = {~0u, ~0u}, g_mpf;
GLAPI(guMPInit, 0, 0) { g_mp[0] = g_mp[1] = ~0u; g_mpf = 0; return 0; }
GLAPI(guMPTexCombineFunction, 1, 4) { g_mpf = a[0]; return 0; }
GLAPI(guMPTexSource, 2, 8) { if (a[0] < 2) g_mp[a[0]] = a[1]; return 0; }
GLAPI(guMPDrawTriangle, 3, 12) {
    static const u8 map[7] = {3, 4, 6, 7, 8, 9, 5};
    if (!gok(a[0]) || !gok(a[1]) || !gok(a[2])) return 0;
    gu_source(g_mp[0]); gu_source(g_mp[1]);
    tc_fn(0, map[g_mpf < 7 ? g_mpf : 0]); tc_fn(1, 1);
    GrVertex v[3];
    for (int i = 0; i < 3; i++) load_vtx(a[i], v[i]);
    draw_tri(v[0], v[1], v[2]);
    return 0;
}

// ---- .3df loader ----
struct F3 { std::vector<u8> d; size_t o = 0; int sm, lg, asp, fmt, w, h; u32 size; bool ok = true;
    u32 be(int n) { u32 v = 0; while (n--) { if (o >= d.size()) { ok = false; return 0; } v = v << 8 | d[o++]; } return v; } };
static int lod_of(int n) { for (int l = 0; l < 9; l++) if (n == 256 >> l) return l; return -1; }
static bool f3_open(u32 name, F3& f) {
    if (!gok(name) || !vfs_load(gstr(name), f.d)) return false;
    for (int n = 0; n < 4; f.o++) { if (f.o >= f.d.size() || f.o > 200) return false; if (f.d[f.o] == '\n') n++; }
    std::string hdr(f.d.begin(), f.d.begin() + f.o);
    char ver[16], fmt[16]; int sm, lg, aw, ah;
    if (sscanf(hdr.c_str(), "3df v%15s %15s lod range: %i %i aspect ratio: %i %i", ver, fmt, &sm, &lg, &aw, &ah) != 6) return false;
    for (char* p = fmt; *p; p++) *p = toupper((u8)*p);
    static const struct { const char* n; int f; } tab[] = {{"I8", 3}, {"A8", 2}, {"AI44", 4}, {"YIQ", 1}, {"RGB332", 0}, {"RGB565", 10},
        {"ARGB8332", 8}, {"ARGB1555", 11}, {"AYIQ8422", 9}, {"ARGB4444", 12}, {"AI88", 13}, {"P8", 5}, {"AP88", 14}};
    f.fmt = f.asp = -1;
    for (auto& e : tab) if (!strcmp(e.n, fmt)) f.fmt = e.f;
    for (int i = 0; i < 4 && f.asp < 0; i++) if ((aw << i) == ah) f.asp = 3 + i;
    for (int i = 0; i < 4 && f.asp < 0; i++) if ((ah << i) == aw) f.asp = 3 - i;
    f.sm = lod_of(sm); f.lg = lod_of(lg);
    if (!tex_valid(f.sm, f.lg, f.asp, f.fmt)) return false;
    tex_dims(f.lg, f.asp, f.w, f.h);
    f.size = 0;
    for (int l = f.lg; l <= f.sm; l++) f.size += tex_host_size(l, f.asp, f.fmt);
    return true;
}
GLAPI(gu3dfGetInfo, 2, 8) {
    F3 f;
    if (!gok(a[1]) || !f3_open(a[0], f)) return 0;
    u32 h[6] = {u32(f.w), u32(f.h), u32(f.sm), u32(f.lg), u32(f.asp), u32(f.fmt)};
    memcpy(gptr(a[1]), h, 24);
    w32(a[1] + 1052, f.size);
    return 1;
}
GLAPI(gu3dfLoad, 2, 8) {
    F3 f;
    if (!gok(a[1]) || !f3_open(a[0], f)) return 0;
    u32 tab = a[1] + 24, dst = r32(a[1] + 1048);
    if (!gok(dst)) return 0;
    if (f.fmt == TF_YIQ || f.fmt == TF_AYIQ) {
        for (int i = 0; i < 16; i++) w8(tab + i, f.be(2));
        for (int i = 0; i < 4; i++) w32(tab + 64 + 4 * i, r32(tab + 4 * i));
        for (int i = 0; i < 8; i++) {
            u32 p = 0;
            for (int c = 0; c < 3; c++) { u32 v = f.be(2) & 0x1ff; w16(tab + 16 + 2 * (i * 3 + c), v); p = p << 9 | v; }
            w32(tab + 80 + 4 * i, p);
        }
    } else if (f.fmt == TF_P8 || f.fmt == TF_AP88)
        for (int i = 0; i < 256; i++) w32(tab + 4 * i, f.be(4));
    if (!f.ok || f.d.size() - f.o < f.size) return 0;
    if (f.fmt >= 8) for (u32 i = 0; i < f.size; i += 2) w16(dst + i, f.be(2));
    else memcpy(gptr(dst), &f.d[f.o], f.size);
    return 1;
}

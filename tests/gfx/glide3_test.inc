// Glide 3 tests, included by test.cpp.
static u32 invoke(const Api& f, std::initializer_list<u32> args) {
    if (int(args.size()) != f.n) fatal("%s takes %d args", f.full.c_str(), f.n);
    int i = 0;
    for (u32 v : args) w32(SP + 4 * i++, v);
    return f.fn(Args{nullptr, SP});
}
static u32 g3(const char* n, std::initializer_list<u32> args = {}) {
    auto it = apis3().find(n);
    if (it == apis3().end()) fatal("no glide3 export %s", n);
    return invoke(it->second, args);
}
static u32 g3s(const char* s) { return put(s, strlen(s) + 1); }
static u32 g3ext(const char* n, std::initializer_list<u32> args) {
    u32 t = g3("grGetProcAddress", {g3s(n)});
    REQUIRE(t >= TRAP_BASE);
    return invoke(thunks[(t - TRAP_BASE) / 4], args);
}
static s32 g3get(u32 p, int i = 0, u32 len = 4) { REQUIRE(g3("grGet", {p, len, SCR}) == len); return r32(SCR + 4 * i); }
static void g3swap() { g3("grBufferSwap", {0}); capture(); }

struct V3 { float x, y, z, q; u32 c; float s, t; };
static void layout3() {
    g3("grReset", {0x29});
    g3("grVertexLayout", {1, 0, 1}); g3("grVertexLayout", {2, 8, 1}); g3("grVertexLayout", {4, 12, 1});
    g3("grVertexLayout", {0x30, 16, 1}); g3("grVertexLayout", {0x40, 20, 1});
}
static void arr3(u32 mode, std::vector<V3> v) {
    memcpy(MEM + VB, v.data(), v.size() * sizeof(V3));
    g3("grDrawVertexArrayContiguous", {mode, u32(v.size()), VB, sizeof(V3)});
}
static void rect3(float x, float y, float w, float h, u32 c, float s1 = 256, float t1 = 256, float z = 0) {
    arr3(5, {{x, y, z, 1, c, 0, 0}, {x + w, y, z, 1, c, s1, 0}, {x + w, y + h, z, 1, c, s1, t1}, {x, y + h, z, 1, c, 0, t1}});
}
static void flat3() { g3("grColorCombine", {1, 0, 0, 2, 0}); g3("grAlphaCombine", {1, 0, 0, 2, 0}); }
static void decal3() { g3("grColorCombine", {3, 8, 1, 1, 0}); g3("grAlphaCombine", {3, 8, 1, 1, 0}); }
static u32 tex3(int sm, int lg, int asp, int fmt, const void* d, u32 n, u32 addr = 0) {
    u32 i = tinfo(sm, lg, asp, fmt, put(d, n));
    g3("grTexDownloadMipMap", {0, addr, 3, i});
    g3("grTexSource", {0, addr, 3, i});
    return i;
}

static void test_glide3() {
    cfg.scale = 1; cfg.msaa = 1;
    std::istringstream in("_grAADrawTriangle@24 _grAlphaBlendFunction@16 _grAlphaCombine@20 _grAlphaControlsITRGBLighting@4 _grAlphaTestFunction@4 _grAlphaTestReferenceValue@4 _grBufferClear@12 _grBufferSwap@4 _grChromakeyMode@4 _grChromakeyValue@4 _grClipWindow@16 _grColorCombine@20 _grColorMask@8 _grConstantColorValue@4 _grCoordinateSpace@4 _grCullMode@4 _grDepthBiasLevel@4 _grDepthBufferFunction@4 _grDepthBufferMode@4 _grDepthMask@4 _grDepthRange@8 _grDisable@4 _grDisableAllEffects@0 _grDitherMode@4 _grDrawLine@8 _grDrawPoint@4 _grDrawTriangle@12 _grDrawVertexArray@12 _grDrawVertexArrayContiguous@16 _grEnable@4 _grErrorSetCallback@4 _grFinish@0 _grFlush@0 _grFogColorValue@4 _grFogMode@4 _grFogTable@4 _grGet@12 _grGetProcAddress@4 _grGetString@4 _grGlideGetState@4 _grGlideGetVertexLayout@4 _grGlideInit@0 _grGlideSetState@4 _grGlideSetVertexLayout@4 _grGlideShutdown@0 _grLfbConstantAlpha@4 _grLfbConstantDepth@4 _grLfbLock@24 _grLfbReadRegion@28 _grLfbUnlock@8 _grLfbWriteColorFormat@4 _grLfbWriteColorSwizzle@8 _grLfbWriteRegion@36 _grLoadGammaTable@16 _grQueryResolutions@8 _grRenderBuffer@4 _grReset@4 _grSelectContext@4 _grSplash@20 _grSstOrigin@4 _grSstSelect@4 _grSstWinClose@4 _grSstWinOpen@28 _grTexCalcMemRequired@16 _grTexClampMode@12 _grTexCombine@28 _grTexDetailControl@16 _grTexDownloadMipMap@16 _grTexDownloadMipMapLevel@32 _grTexDownloadMipMapLevelPartial@40 _grTexDownloadTable@8 _grTexDownloadTablePartial@16 _grTexFilterMode@12 _grTexLodBiasValue@8 _grTexMaxAddress@4 _grTexMinAddress@4 _grTexMipMapMode@12 _grTexMultibase@8 _grTexMultibaseAddress@20 _grTexNCCTable@4 _grTexSource@16 _grTexTextureMemRequired@8 _grVertexLayout@12 _grViewport@16 _gu3dfGetInfo@8 _gu3dfLoad@8 _guFogGenerateExp2@8 _guFogGenerateExp@8 _guFogGenerateLinear@12 _guFogTableIndexToW@4 _guGammaCorrectionRGB@12");
    for (std::string s; in >> s;) {
        auto it = apis3().find(s.substr(1, s.find('@') - 1));
        CHECK(it != apis3().end() && it->second.full == s);
    }
    g3("grGlideInit");
    CHECK(g3get(0x0f) == 1 && g3get(0x13) == 2 && g3get(0x0a) == 256 && g3get(0x04) == 64);
    CHECK(g3get(0x27, 1, 8) == 0xffff && g3get(0x28, 0, 8) == 0xffff);
    CHECK(g3("grGet", {0x0f, 2, SCR}) == 0);
    CHECK(!strcmp(gstr(g3("grGetString", {0xa2})), "Glide"));
    CHECK(strstr(gstr(g3("grGetString", {0xa0})), "PALETTE6666"));
    CHECK(g3("grGetProcAddress", {g3s("grNope")}) == 0);
    g3ext("guQueryResolutionXYExt", {8, SCR, SCR + 4});
    CHECK(r32(SCR) == 800 && r32(SCR + 4) == 600);
    s32 q[4] = {7, -1, 2, 1};
    u32 qp = put(q, 16);
    CHECK(g3("grQueryResolutions", {qp, 0}) == 16);
    CHECK(g3("grQueryResolutions", {qp, SCR}) == 16 && r32(SCR) == 7 && r32(SCR + 12) == 1);

    u32 ctx = g3("grSstWinOpen", {0, 7, 0, 0, 0, 2, 1});
    REQUIRE(ctx);
    CHECK(g3("grSelectContext", {ctx}));
    CHECK(g3get(0x26, 2, 16) == 640);
    layout3(); flat3();
    g3("grBufferClear", {0, 255, 0xffff});

    // primitive types
    rect3(10, 10, 50, 50, 0xffff0000);
    arr3(4, {{100, 10, 0, 1, 0xff00ff00}, {150, 10, 0, 1, 0xff00ff00}, {100, 60, 0, 1, 0xff00ff00}});
    arr3(7, {{150, 60, 0, 1, 0xff00ff00}});
    arr3(6, {{200, 10, 0, 1, 0xff0000ff}, {250, 10, 0, 1, 0xff0000ff}, {200, 60, 0, 1, 0xff0000ff}});
    V3 pv[3] = {{300, 10, 0, 1, 0xffffffff}, {350, 10, 0, 1, 0xffffffff}, {300, 60, 0, 1, 0xffffffff}};
    u32 pb = put(pv, sizeof pv), pl[3] = {pb, pb + 28, pb + 56};
    g3("grDrawVertexArray", {3, 3, put(pl, 12)});
    arr3(2, {{400, 20.5f, 0, 1, 0xffffff00}, {450, 20.5f, 0, 1, 0xffffff00}});
    arr3(0, {{500.5f, 20.5f, 0, 1, 0xff00ffff}});
    CHECK(g3get(0x17) == 1 && g3get(0x1e) == 1);
    // float colors
    u32 lay = galloc(128);
    g3("grGlideGetVertexLayout", {lay});
    g3("grVertexLayout", {0x20, 8, 1}); g3("grVertexLayout", {0x10, 20, 1}); g3("grVertexLayout", {2, 0, 0}); g3("grVertexLayout", {4, 0, 0});
    float fv[3][6] = {{10, 100, 255, 128, 0, 255}, {60, 100, 255, 128, 0, 255}, {10, 150, 255, 128, 0, 255}};
    u32 fb = put(fv, sizeof fv);
    g3("grDrawTriangle", {fb, fb + 24, fb + 48});
    g3("grGlideSetVertexLayout", {lay});
    // strip winding: both triangles survive culling
    g3("grCullMode", {1});
    arr3(4, {{100, 100, 0, 1, 0xff00ff00}, {150, 100, 0, 1, 0xff00ff00}, {100, 150, 0, 1, 0xff00ff00}, {150, 150, 0, 1, 0xff00ff00}});
    g3("grCullMode", {0});
    g3swap();
    PX(30, 30, 0xff0000); PX(110, 20, 0x00ff00); PX(145, 55, 0x00ff00); PX(210, 20, 0x0000ff);
    PX(310, 20, 0xffffff); PX(420, 20, 0xffff00); PX(500, 20, 0x00ffff); PX(20, 110, 0xff8000);
    PX(105, 105, 0x00ff00); PX(145, 145, 0x00ff00);

    // textures: 16x8, left red, right blue
    g3("grBufferClear", {0, 255, 0xffff});
    g3("grTexCombine", {0, 1, 0, 1, 0, 0, 0});
    decal3();
    CHECK(g3("grTexCalcMemRequired", {8, 8, 0, 10}) == 0x20000);
    CHECK(g3("grTexCalcMemRequired", {4, 4, 1, 5}) == 128);
    std::vector<u16> t(128);
    for (int i = 0; i < 128; i++) t[i] = (i & 15) < 8 ? 0xf800 : 0x001f;
    tex3(4, 4, 1, 10, t.data(), 256);
    rect3(0, 0, 64, 32, 0xffffffff, 256, 128);
    g3("grTexClampMode", {0, 2, 1});
    rect3(100, 0, 128, 32, 0xffffffff, 512, 128);
    g3("grTexClampMode", {0, 1, 1});
    g3ext("grTexChromaRangeExt", {0, 0xff0000, 0xff0000, 0});
    g3ext("grTexChromaModeExt", {0, 1});
    rect3(300, 0, 64, 32, 0xffffffff, 256, 128);
    g3ext("grTexChromaModeExt", {0, 0});
    g3ext("grChromaRangeExt", {0x0000f0, 0x0000ff, 0});
    g3ext("grChromaRangeModeExt", {1});
    rect3(400, 0, 64, 32, 0xffffffff, 256, 128);
    g3ext("grChromaRangeModeExt", {0});
    // palette with alpha
    std::vector<u32> pal(256, 0x8000ff00);
    g3("grTexDownloadTable", {3, put(pal.data(), 1024)});
    std::vector<u8> p8(64, 7);
    tex3(3, 3, 0, 5, p8.data(), 64, 0x1000);
    g3("grAlphaBlendFunction", {1, 5, 4, 0});
    rect3(0, 100, 50, 50, 0xffffffff);
    g3("grAlphaBlendFunction", {4, 0, 4, 0});
    // partial level
    std::vector<u16> row(16, 0xffff);
    CHECK(g3("grTexDownloadMipMapLevelPartial", {0, 0, 4, 4, 1, 10, 3, put(row.data(), 32), 0, 0}));
    g3("grTexSource", {0, 0, 3, tinfo(4, 4, 1, 10, 0)});
    rect3(100, 100, 64, 64, 0xffffffff, 256, 128);
    g3swap();
    PX(10, 10, 0xff0000); PX(50, 10, 0x0000ff);
    PX(110, 10, 0xff0000); PX(150, 10, 0x0000ff); PX(170, 10, 0x0000ff); PX(220, 10, 0xff0000);
    PX(310, 10, 0); PX(350, 10, 0x0000ff); PX(410, 10, 0xff0000); PX(450, 10, 0);
    PX(20, 120, 0x008000); PX(110, 103, 0xffffff); PX(110, 130, 0xff0000);

    // clip coordinates
    g3("grBufferClear", {0, 255, 0xffff});
    g3("grCoordinateSpace", {1});
    g3("grVertexLayout", {3, 12, 1}); g3("grVertexLayout", {4, 0, 0});
    g3("grViewport", {100, 100, 200, 100});
    g3("grDepthRange", {F(0), F(1)});
    arr3(5, {{-2, -2, 0, 2, 0xffffffff, 0, 0}, {2, -2, 0, 2, 0xffffffff, 1, 0}, {2, 2, 0, 2, 0xffffffff, 1, 1}, {-2, 2, 0, 2, 0xffffffff, 0, 1}});
    flat3();
    g3("grViewport", {0, 0, 640, 480});
    // one vertex behind the eye: must be clipped, not flipped
    arr3(6, {{-0.5f, 0.5f, 0, 1, 0xff00ff00}, {0.5f, 0.5f, 0, 1, 0xff00ff00}, {0, 0.5f, -3, -1, 0xff00ff00}});
    g3swap();
    PX(150, 190, 0xff0000); PX(250, 190, 0x0000ff); PX(90, 150, 0); PX(320, 300, 0);
    g3("grCoordinateSpace", {0});
    layout3();

    // depth + state save
    g3("grDepthBufferMode", {1}); g3("grDepthMask", {1}); g3("grDepthBufferFunction", {1});
    g3("grBufferClear", {0, 255, 0xffff});
    u32 st = galloc(g3get(6));
    g3("grGlideGetState", {st});
    rect3(0, 0, 50, 50, 0xffff0000, 0, 0, 1000);
    g3("grDepthBufferMode", {0});
    g3("grGlideSetState", {st});
    rect3(0, 0, 50, 50, 0xff00ff00, 0, 0, 2000);
    g3("grDepthBufferMode", {0});

    // fog coordinate
    std::vector<u8> fog(64, 255);
    g3("grFogTable", {put(fog.data(), 64)});
    g3("grFogColorValue", {0x0000ff});
    g3("grVertexLayout", {5, 8, 1});
    g3("grFogMode", {1});
    rect3(100, 0, 50, 50, 0xffff0000, 0, 0, 0.5f);
    g3("grFogMode", {4});
    rect3(200, 0, 50, 50, 0xffff0000);
    g3("grFogMode", {0});

    // LFB
    std::vector<u16> lfb(100, 0xf800);
    u32 lb = put(lfb.data(), 200);
    CHECK(g3("grLfbWriteRegion", {1, 300, 0, 0, 10, 10, 0, 20, lb}));
    g3("grConstantColorValue", {0xff00ff00});
    g3("grColorCombine", {1, 0, 1, 2, 0});
    CHECK(g3("grLfbWriteRegion", {1, 320, 0, 0, 10, 10, 1, 20, lb}));
    g3swap();
    PX(20, 20, 0xff0000); PX(120, 20, 0x0000ff); PX(220, 20, 0x0000ff); PX(305, 5, 0xff0000); PX(325, 5, 0x00ff00);

    std::vector<u32> ramp(256);
    for (int i = 0; i < 256; i++) ramp[i] = i;
    u32 rp = put(ramp.data(), 1024);
    g3("grLoadGammaTable", {256, rp, rp, rp});
    g3("guGammaCorrectionRGB", {F(1), F(1), F(1)});
    CHECK(g3("grSstWinClose", {ctx}));
    printf("glide3 tests done\n");
}

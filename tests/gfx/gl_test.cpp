// OpenGL tests: drives opengl32 through its registered exports.
#include "rtstub.h"
#include "gl/glenum.h"
#include "gl/glhooks.h"
#include <cmath>

Module* mod_find(const std::string&) { return nullptr; }
u32 mod_proc(Module*, const std::string&) { return 0; }
bool user_client_rect(u32, int& x, int& y, int& w, int& h) { x = y = 0; w = 320; h = 240; return true; }

struct A {
    u32 v[2]; int n = 1;
    A(int x) { v[0] = x; } A(unsigned x) { v[0] = x; }
    A(float f) { memcpy(v, &f, 4); }
    A(double d) { memcpy(v, &d, 8); n = 2; }
};
static u32 gl(const char* n, std::initializer_list<A> args = {}) {
    std::vector<u32> v;
    for (auto& a : args) for (int i = 0; i < a.n; i++) v.push_back(a.v[i]);
    u32 t = api_find("opengl32.dll", n);
    if (!t) { static std::map<std::string, u32> m; t = m[n]; if (!t) t = m[n] = call("wglGetProcAddress", {gstrdup(n)}); }
    if (!t) fatal("no %s", n);
    return invoke(t, v.data(), v.size());
}
static u32 Fv(std::initializer_list<float> v) { return put(v.begin(), v.size() * 4); }
static u32 S;
static int geti(u32 p, int i = 0) { gl("glGetIntegerv", {p, S}); return r32(S + 4 * i); }
static float getf(u32 p, int i = 0) { gl("glGetFloatv", {p, S}); return rf(S + 4 * i); }
static u32 px(int x, int y) { gl("glReadPixels", {x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, S + 512}); u32 c = r32(S + 512); return (c & 255) << 16 | (c & 0xff00) | (c >> 16 & 255); }
static void expect(int line, int x, int y, u32 want, int tol = 3) {
    g_checks++;
    u32 got = px(x, y);
    for (int i = 0; i < 24; i += 8) if (abs(int(got >> i & 255) - int(want >> i & 255)) > tol) {
        g_fails++; fprintf(stderr, "line %d: pixel(%d,%d) = %06x, want %06x\n", line, x, y, got, want); return;
    }
}
#define PX(x, y, c) expect(__LINE__, x, y, c)
static void color(u32 c, int a = 255) { gl("glColor4ub", {c >> 16 & 255, c >> 8 & 255, c & 255, a}); }
static void rect(float x, float y, float w, float h, float z = 0, float s1 = 1, float t1 = 1) {
    gl("glBegin", {GL_QUADS});
    float q[4][4] = {{x, y, 0, 0}, {x + w, y, s1, 0}, {x + w, y + h, s1, t1}, {x, y + h, 0, t1}};
    for (auto& v : q) {
        gl("glTexCoord2f", {v[2], v[3]});
        gl("glMultiTexCoord2fARB", {GL_TEXTURE1, v[2], v[3]});
        gl("glVertex3f", {v[0], v[1], z});
    }
    gl("glEnd");
}
static void clear() { gl("glClearColor", {0.f, 0.f, 0.f, 1.f}); gl("glClear", {GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT}); }
static void ortho() {
    gl("glMatrixMode", {GL_PROJECTION}); gl("glLoadIdentity"); gl("glOrtho", {0., 320., 0., 240., -10., 10.});
    gl("glMatrixMode", {GL_MODELVIEW}); gl("glLoadIdentity");
}
static u32 mktex(int w, int h, u32 ifmt, u32 fmt, u32 type, u32 data) {
    gl("glGenTextures", {1, S}); u32 t = r32(S);
    gl("glBindTexture", {GL_TEXTURE_2D, t});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST});
    gl("glTexImage2D", {GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, data});
    return t;
}
static u32 solid(u32 rgba) { return mktex(1, 1, GL_RGBA, GL_RGBA, GL_UNSIGNED_BYTE, put({rgba})); }

static void test_basic() {
    ortho();
    gl("glClearColor", {0.2f, 0.4f, 0.6f, 1.f}); gl("glClear", {GL_COLOR_BUFFER_BIT});
    PX(5, 5, 0x336699);
    color(0xff0000); rect(10, 10, 20, 20);
    PX(20, 20, 0xff0000); PX(20, 220, 0x336699);
    color(0x00ff00); gl("glRecti", {40, 10, 60, 30}); PX(50, 20, 0x00ff00);
    // matrices
    gl("glPushMatrix"); gl("glTranslatef", {100.f, 0.f, 0.f}); gl("glScaled", {2., 2., 1.});
    CHECK(getf(GL_MODELVIEW_MATRIX, 12) == 100 && geti(GL_MODELVIEW_STACK_DEPTH) == 2);
    color(0x0000ff); rect(0, 10, 10, 10);
    gl("glPopMatrix");
    PX(115, 35, 0x0000ff);
    gl("glPushMatrix"); gl("glTranslatef", {200.f, 100.f, 0.f}); gl("glRotatef", {90.f, 0.f, 0.f, 1.f});
    color(0xffff00); rect(0, 0, 40, 10); gl("glPopMatrix");
    PX(195, 130, 0xffff00); PX(205, 105, 0x336699);
    // blend, alpha test, scissor, mask
    clear();
    gl("glEnable", {GL_BLEND}); gl("glBlendFunc", {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
    color(0xffffff, 128); rect(0, 0, 50, 50); gl("glDisable", {GL_BLEND});
    PX(25, 25, 0x808080);
    gl("glEnable", {GL_ALPHA_TEST}); gl("glAlphaFunc", {GL_GREATER, 0.5f});
    color(0xff0000, 100); rect(60, 0, 20, 20); color(0x00ff00, 200); rect(90, 0, 20, 20);
    gl("glDisable", {GL_ALPHA_TEST});
    PX(70, 10, 0); PX(100, 10, 0x00ff00);
    gl("glEnable", {GL_SCISSOR_TEST}); gl("glScissor", {0, 100, 20, 20});
    color(0xffffff); rect(0, 90, 50, 50); gl("glDisable", {GL_SCISSOR_TEST});
    PX(10, 110, 0xffffff); PX(30, 110, 0); PX(10, 95, 0);
    gl("glColorMask", {0, 1, 0, 1}); rect(60, 100, 20, 20); gl("glColorMask", {1, 1, 1, 1});
    PX(70, 110, 0x00ff00);
    // depth
    gl("glEnable", {GL_DEPTH_TEST});
    color(0xff0000); rect(100, 100, 40, 40, 5); color(0x00ff00); rect(100, 100, 40, 40, -5);
    PX(120, 120, 0xff0000);
    gl("glReadPixels", {120, 120, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, S});
    CHECK(fabsf(rf(S) - 0.25f) < 0.01f);
    gl("glDisable", {GL_DEPTH_TEST});
    // culling
    gl("glEnable", {GL_CULL_FACE});
    color(0xffffff); rect(200, 100, 20, 20); rect(260, 100, -20, 20);
    gl("glDisable", {GL_CULL_FACE});
    PX(210, 110, 0xffffff); PX(250, 110, 0);
    // stencil
    gl("glEnable", {GL_STENCIL_TEST});
    gl("glStencilFunc", {GL_ALWAYS, 1, 255}); gl("glStencilOp", {GL_KEEP, GL_KEEP, GL_REPLACE});
    gl("glColorMask", {0, 0, 0, 0}); rect(0, 180, 20, 20); gl("glColorMask", {1, 1, 1, 1});
    gl("glStencilFunc", {GL_EQUAL, 1, 255}); rect(0, 170, 60, 60); gl("glDisable", {GL_STENCIL_TEST});
    PX(10, 190, 0xffffff); PX(40, 190, 0);
    // lines, points, flat shading, wireframe
    gl("glLineWidth", {4.f});
    gl("glBegin", {GL_LINES}); gl("glVertex2i", {100, 200}); gl("glVertex2i", {160, 200}); gl("glEnd");
    PX(130, 200, 0xffffff);
    gl("glPointSize", {6.f}); gl("glBegin", {GL_POINTS}); gl("glVertex2d", {200., 200.}); gl("glEnd");
    PX(201, 201, 0xffffff);
    gl("glShadeModel", {GL_FLAT});
    gl("glBegin", {GL_TRIANGLES}); color(0xff0000); gl("glVertex2i", {220, 150}); gl("glVertex2i", {300, 150}); color(0x0000ff); gl("glVertex2i", {220, 230}); gl("glEnd");
    gl("glShadeModel", {GL_SMOOTH});
    PX(225, 155, 0x0000ff);
    // attrib stack
    gl("glPushAttrib", {GL_ALL_ATTRIB_BITS}); gl("glEnable", {GL_BLEND}); gl("glBlendFunc", {GL_ONE, GL_ONE}); gl("glPopAttrib");
    CHECK(!gl("glIsEnabled", {GL_BLEND}) && geti(GL_BLEND_SRC) == GL_SRC_ALPHA);
    // clip plane
    clear();
    double pl[4] = {1, 0, 0, -160};
    gl("glClipPlane", {GL_CLIP_PLANE0, put(pl, 32)}); gl("glEnable", {GL_CLIP_PLANE0});
    color(0xffffff); rect(0, 0, 320, 240); gl("glDisable", {GL_CLIP_PLANE0});
    PX(100, 100, 0); PX(200, 100, 0xffffff);
    // partial clear
    gl("glEnable", {GL_SCISSOR_TEST}); gl("glScissor", {200, 100, 10, 10}); clear(); gl("glDisable", {GL_SCISSOR_TEST});
    PX(205, 105, 0); PX(215, 105, 0xffffff);
    CHECK(gl("glGetError") == 0);
}

static void test_arrays_lists() {
    ortho(); clear();
    struct V { u8 c[4]; float x, y; } v[4] = {{{255, 0, 0, 255}, 0, 0}, {{255, 0, 0, 255}, 50, 0}, {{255, 0, 0, 255}, 50, 50}, {{255, 0, 0, 255}, 0, 50}};
    u32 p = put(v, sizeof v);
    gl("glInterleavedArrays", {GL_C4UB_V2F, 0, p});
    gl("glDrawArrays", {GL_QUADS, 0, 4});
    PX(25, 25, 0xff0000);
    u16 ix[6] = {0, 1, 2, 0, 2, 3};
    gl("glTranslatef", {100.f, 0.f, 0.f});
    gl("glLockArraysEXT", {0, 4});
    CHECK(geti(GL_ARRAY_ELEMENT_LOCK_COUNT_EXT) == 4);
    gl("glDrawRangeElementsEXT", {GL_TRIANGLES, 0, 3, 6, GL_UNSIGNED_SHORT, put(ix, 12)});
    gl("glUnlockArraysEXT");
    PX(125, 25, 0xff0000);
    gl("glTranslatef", {100.f, 0.f, 0.f});
    u32 l = gl("glGenLists", {2});
    gl("glNewList", {l, GL_COMPILE}); gl("glDrawElements", {GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, put(ix, 12)}); gl("glEndList");
    memset(MEM + p, 0, sizeof v);
    gl("glDisableClientState", {GL_VERTEX_ARRAY}); gl("glDisableClientState", {GL_COLOR_ARRAY});
    PX(225, 25, 0);
    gl("glCallList", {l});
    PX(225, 25, 0xff0000);
    gl("glLoadIdentity");
    gl("glNewList", {l + 1, GL_COMPILE_AND_EXECUTE});
    color(0x00ff00); gl("glTranslatef", {0.f, 100.f, 0.f}); gl("glRectf", {0.f, 0.f, 20.f, 20.f});
    gl("glEndList");
    PX(10, 110, 0x00ff00);
    gl("glListBase", {l}); u8 one = 1;
    gl("glCallLists", {1, GL_UNSIGNED_BYTE, put(&one, 1)});
    PX(10, 210, 0x00ff00);
    gl("glDeleteLists", {l, 2}); CHECK(!gl("glIsList", {l}));
    CHECK(gl("glGetError") == 0);
}

static void test_tex() {
    ortho(); clear(); color(0xffffff);
    gl("glEnable", {GL_TEXTURE_2D});
    // 2x2: bottom red green, top blue white
    u32 t = mktex(2, 2, GL_RGBA, GL_RGBA, GL_UNSIGNED_BYTE, put({0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff}));
    CHECK(gl("glIsTexture", {t}) && geti(GL_TEXTURE_BINDING_2D) == int(t));
    rect(0, 0, 40, 40);
    PX(10, 10, 0xff0000); PX(30, 10, 0x00ff00); PX(10, 30, 0x0000ff); PX(30, 30, 0xffffff);
    gl("glTexSubImage2D", {GL_TEXTURE_2D, 0, 1, 1, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, put({0xffffff00})});
    rect(50, 0, 40, 40); PX(80, 30, 0xffff00);
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT});
    rect(100, 0, 80, 40, 0, 2); PX(150, 10, 0x00ff00); PX(170, 10, 0xff0000);
    // env modes
    solid(0x80808080);
    color(0x804020);
    rect(0, 50, 20, 20); PX(10, 60, 0x402010);
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE}); rect(20, 50, 20, 20); PX(30, 60, 0x808080);
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD}); rect(40, 50, 20, 20); PX(50, 60, 0xffc0a0);
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE});
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_MODULATE});
    gl("glTexEnvf", {GL_TEXTURE_ENV, GL_RGB_SCALE, 2.f}); rect(60, 50, 20, 20); PX(70, 60, 0x804020);
    gl("glTexEnvf", {GL_TEXTURE_ENV, GL_RGB_SCALE, 1.f});
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_INTERPOLATE});
    gl("glTexEnvfv", {GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, Fv({0, 0, 0, 0})});
    rect(80, 50, 20, 20); PX(90, 60, 0x804020);
    gl("glTexEnvi", {GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE});
    // multitexture
    solid(0xffffffff);
    gl("glActiveTextureARB", {GL_TEXTURE1}); gl("glEnable", {GL_TEXTURE_2D}); solid(0xff00ff00);
    color(0xffffff); rect(100, 50, 20, 20); PX(110, 60, 0x00ff00);
    gl("glDisable", {GL_TEXTURE_2D}); gl("glActiveTextureARB", {GL_TEXTURE0});
    // packed and luminance formats
    u16 c565 = 0xf800; mktex(1, 1, GL_RGB, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, put(&c565, 2)); rect(120, 50, 20, 20); PX(130, 60, 0xff0000);
    u16 c4444 = 0x00ff; mktex(1, 1, GL_RGBA, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, put(&c4444, 2)); rect(140, 50, 20, 20); PX(150, 60, 0x0000ff);
    u8 lum = 0x40; mktex(1, 1, 1, GL_LUMINANCE, GL_UNSIGNED_BYTE, put(&lum, 1)); rect(160, 50, 20, 20); PX(170, 60, 0x404040);
    // paletted
    u8 idx[2] = {0, 1};
    gl("glGenTextures", {1, S}); gl("glBindTexture", {GL_TEXTURE_2D, r32(S)});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST}); gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST});
    gl("glColorTableEXT", {GL_TEXTURE_2D, GL_RGBA, 2, GL_RGBA, GL_UNSIGNED_BYTE, put({0xff0000ff, 0xff00ff00})});
    gl("glTexImage2D", {GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, 2, 1, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, put(idx, 2)});
    rect(0, 100, 40, 20); PX(10, 110, 0xff0000); PX(30, 110, 0x00ff00);
    gl("glColorSubTableEXT", {GL_TEXTURE_2D, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, put({0xffff0000})});
    rect(50, 100, 40, 20); PX(80, 110, 0x0000ff);
    gl("glColorTableEXT", {GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGBA, 2, GL_RGBA, GL_UNSIGNED_BYTE, put({0xffffffff, 0xffffffff})});
    gl("glEnable", {GL_SHARED_TEXTURE_PALETTE_EXT}); rect(100, 100, 40, 20); gl("glDisable", {GL_SHARED_TEXTURE_PALETTE_EXT});
    PX(110, 110, 0xffffff);
    // s3tc
    gl("glGenTextures", {1, S}); gl("glBindTexture", {GL_TEXTURE_2D, r32(S)});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST});
    gl("glCompressedTexImage2DARB", {GL_TEXTURE_2D, 0, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, 4, 4, 0, 8, put({0x0000f800, 0})});
    rect(150, 100, 20, 20); PX(160, 110, 0xff0000);
    // generated mipmaps
    std::vector<u32> big(64 * 64);
    for (int i = 0; i < 64 * 64; i++) big[i] = (i ^ i >> 6) & 1 ? 0xffffffff : 0xff000000;
    gl("glGenTextures", {1, S}); gl("glBindTexture", {GL_TEXTURE_2D, r32(S)});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_GENERATE_MIPMAP, 1});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR});
    gl("glTexImage2D", {GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, put(big.data(), big.size() * 4)});
    rect(200, 100, 4, 4); expect(__LINE__, 201, 101, 0x808080, 12);
    gl("glGetTexLevelParameteriv", {GL_TEXTURE_2D, 3, GL_TEXTURE_WIDTH, S}); CHECK(r32(S) == 8);
    // texgen + texture matrix
    gl("glBindTexture", {GL_TEXTURE_2D, t});
    gl("glTexParameteri", {GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT});
    gl("glTexGeni", {GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR}); gl("glTexGenfv", {GL_S, GL_OBJECT_PLANE, Fv({1 / 40.f, 0, 0, 0})});
    gl("glEnable", {GL_TEXTURE_GEN_S});
    gl("glMatrixMode", {GL_TEXTURE}); gl("glTranslatef", {0.5f, 0.f, 0.f}); gl("glMatrixMode", {GL_MODELVIEW});
    gl("glTexCoord2f", {0.f, 0.25f});
    gl("glBegin", {GL_QUADS}); gl("glVertex2i", {0, 150}); gl("glVertex2i", {40, 150}); gl("glVertex2i", {40, 170}); gl("glVertex2i", {0, 170}); gl("glEnd");
    gl("glDisable", {GL_TEXTURE_GEN_S});
    gl("glMatrixMode", {GL_TEXTURE}); gl("glLoadIdentity"); gl("glMatrixMode", {GL_MODELVIEW});
    PX(10, 160, 0x00ff00); PX(30, 160, 0xff0000);
    // copy from framebuffer
    gl("glCopyTexImage2D", {GL_TEXTURE_2D, 0, GL_RGB, 0, 0, 32, 32, 0});
    rect(100, 150, 32, 32); PX(105, 155, 0xff0000); PX(125, 155, 0x00ff00);
    gl("glDisable", {GL_TEXTURE_2D});
    // pixels
    gl("glRasterPos2i", {200, 150}); gl("glPixelZoom", {4.f, 4.f});
    gl("glDrawPixels", {2, 1, GL_RGBA, GL_UNSIGNED_BYTE, put({0xff0000ff, 0xffff0000})});
    gl("glPixelZoom", {1.f, 1.f});
    PX(201, 152, 0xff0000); PX(206, 152, 0x0000ff);
    color(0x00ff00); gl("glRasterPos2i", {250, 150});
    u8 bm[4] = {0xf0, 0, 0, 0};
    gl("glBitmap", {8, 1, 0.f, 0.f, 8.f, 0.f, put(bm, 4)});
    PX(251, 150, 0x00ff00); PX(256, 150, 0);
    CHECK(fabsf(getf(GL_CURRENT_RASTER_POSITION) - 258) < 0.01f);
    CHECK(gl("glGetError") == 0);
}

static void test_light_fog() {
    ortho(); clear();
    gl("glEnable", {GL_LIGHTING}); gl("glEnable", {GL_LIGHT0});
    gl("glLightModelfv", {GL_LIGHT_MODEL_AMBIENT, Fv({0, 0, 0, 1})});
    gl("glMaterialfv", {GL_FRONT_AND_BACK, GL_DIFFUSE, Fv({1, 0.5f, 0, 1})});
    gl("glNormal3f", {0.f, 0.f, 1.f}); rect(0, 0, 40, 40); PX(20, 20, 0xff8000);
    gl("glNormal3f", {0.f, 0.866f, 0.5f}); rect(50, 0, 40, 40); PX(70, 20, 0x804000);
    gl("glEnable", {GL_COLOR_MATERIAL}); color(0x0000ff); gl("glNormal3f", {0.f, 0.f, 1.f});
    rect(100, 0, 40, 40); PX(120, 20, 0x0000ff);
    gl("glDisable", {GL_COLOR_MATERIAL});
    gl("glLightfv", {GL_LIGHT0, GL_POSITION, Fv({220, 20, 10, 1})});
    gl("glMaterialfv", {GL_FRONT, GL_DIFFUSE, Fv({1, 1, 1, 1})});
    rect(215, 15, 10, 10); CHECK((px(220, 20) & 255) > 200);
    gl("glDisable", {GL_LIGHTING});
    gl("glEnable", {GL_FOG}); gl("glFogi", {GL_FOG_MODE, GL_LINEAR});
    gl("glFogf", {GL_FOG_START, 0.f}); gl("glFogf", {GL_FOG_END, 8.f}); gl("glFogfv", {GL_FOG_COLOR, Fv({0, 0, 1, 1})});
    color(0xff0000); rect(0, 100, 40, 40, -4); PX(20, 120, 0x800080);
    gl("glFogi", {GL_FOG_MODE, GL_EXP}); gl("glFogf", {GL_FOG_DENSITY, 0.1733f});
    rect(50, 100, 40, 40, -4); PX(70, 120, 0x800080);
    gl("glDisable", {GL_FOG});
    // perspective
    gl("glMatrixMode", {GL_PROJECTION}); gl("glLoadIdentity"); gl("glFrustum", {-1., 1., -1., 1., 1., 100.});
    gl("glMatrixMode", {GL_MODELVIEW}); gl("glLoadIdentity");
    clear(); color(0xffffff); rect(-5, -5, 10, 10, -10);
    PX(160, 120, 0xffffff); PX(70, 120, 0); PX(90, 120, 0xffffff);
    CHECK(gl("glGetError") == 0);
}

int main(int argc, char** argv) {
    rt_init();
    cfg.root = argc > 1 ? argv[1] : ".";
    cfg.scale = 1; cfg.msaa = 1;
    host_init("gl test", true);
    S = galloc(1024);
    struct Spec { const char *dll, *name; int ord, n; };
    static const Spec specs[] = {
#include "apispec.inc"
    };
    for (auto& s : specs) if (!strcmp(s.dll, "opengl32.dll")) {
        auto i = apimap().find(std::string("opengl32.dll!") + s.name);
        if (i == apimap().end()) fprintf(stderr, "missing %s\n", s.name);
        CHECK(i != apimap().end());
        if (i != apimap().end()) { int n = apis()[(i->second - TRAP_BASE) / 4].n; if (n != s.n) fprintf(stderr, "%s: %d args, spec %d\n", s.name, n, s.n); CHECK(n == s.n); }
    }
    u32 pfd = galloc(40); w16(pfd, 40); w32(pfd + 4, 0x25); w8(pfd + 9, 32); w8(pfd + 23, 24);
    u32 f = ogl_choose_pixel_format(1, pfd);
    CHECK(f >= 1);
    u32 d = galloc(40);
    CHECK(ogl_describe_pixel_format(1, f, 40, d) >= f && r8(d + 9) == 32 && (r32(d + 4) & 0x25) == 0x25);
    CHECK(ogl_set_pixel_format(1, f, d) && ogl_get_pixel_format(1) == f);
    u32 ctx = call("wglCreateContext", {1});
    REQUIRE(ctx && call("wglMakeCurrent", {1, ctx}));
    CHECK(call("wglGetCurrentContext") == ctx && geti(GL_VIEWPORT, 2) == 320);
    CHECK(strstr(gstr(gl("glGetString", {GL_EXTENSIONS})), "GL_ARB_multitexture"));
    CHECK(call("wglGetProcAddress", {gstrdup("glNope")}) == 0);
    CHECK(geti(GL_MAX_TEXTURE_UNITS) >= 2);
    gl("wglSwapIntervalEXT", {0});
    test_basic(); test_arrays_lists(); test_tex(); test_light_fog();
    CHECK(ogl_swap_buffers(1));
    std::vector<u32> img; int w, h;
    REQUIRE(host_capture(img, w, h));
    CHECK(w == 320 && h == 240 && (img[120 * 320 + 160] & 0xffffff) == 0xffffff);
    // shared context
    u32 t = solid(~0u), c2 = call("wglCreateContext", {1});
    CHECK(call("wglShareLists", {ctx, c2}) && call("wglMakeCurrent", {1, c2}) && gl("glIsTexture", {t}));
    call("wglDeleteContext", {c2}); call("wglDeleteContext", {ctx});
    // scaled + multisampled
    cfg.scale = 2; cfg.msaa = 4;
    ctx = call("wglCreateContext", {1});
    REQUIRE(call("wglMakeCurrent", {1, ctx}));
    test_basic();
    call("wglDeleteContext", {ctx});
    return rt_done("gl");
}

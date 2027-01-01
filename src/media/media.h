// Internal interface of the media module (VfW, AVI, MPEG, DirectShow).
#pragma once
#include "core.h"
#include "audio/audio.h"

namespace med {
using namespace aud;

inline std::string fcc_str(u32 f) { char b[5] = {}; memcpy(b, &f, 4); return b; }
inline u32 fcc_up(u32 f) { u32 r = 0; for (int i = 0; i < 32; i += 8) { u32 c = (f >> i) & 255; r |= (c >= 'a' && c <= 'z' ? c - 32 : c) << i; } return r; }

// ---- installable drivers (driver.cpp) ----
u32 drv_open(const std::string& name, const std::string& section, u32 param, u32 proc = 0);
u32 drv_send(u32 h, u32 msg, u32 a, u32 b);
u32 drv_close(u32 h, u32 a = 0, u32 b = 0);
std::string drv_lookup(const std::string& alias, const std::string& section = "drivers32");

// ---- pixel formats ----
struct PixFmt {
    int bpp = 32;
    u32 rm = 0xFF0000, gm = 0xFF00, bm = 0xFF;
    bool operator==(const PixFmt& o) const { return bpp == o.bpp && rm == o.rm && gm == o.gm && bm == o.bm; }
};
struct Image { int w = 0, h = 0; std::vector<u32> px; void size(int W, int H) { w = W; h = H; px.assign(size_t(W) * H, 0xFF000000); } };

struct Dib {
    int w = 0, h = 0, bpp = 0;
    bool topdown = false;
    u32 comp = 0, size = 0;
    PixFmt pf;
    u32 pal[256] = {};
    int ncol = 0;
    int stride() const { return ((w * bpp + 31) / 32) * 4; }
    bool rgb() const { return comp == 0 || comp == 3; }
};
bool dib_parse(const u8* bi, size_t avail, Dib& d);
bool dib_parse_g(u32 bi, Dib& d);
void dib_to_image(const Dib& d, const u8* bits, Image& out);
void make_bih(u8* bi, int w, int h, const PixFmt& pf, bool topdown = false);  // 40 bytes (+12 for 565)
u32 bih_size(const PixFmt& pf);
// Write a (scaled) image into a destination surface. `dst` points at the top-left pixel row; pitch may be negative.
void blit(const Image& src, Rect sr, u8* dst, int pitch, int dw, int dh, Rect dr, const PixFmt& pf);
const u32* pal332();

// ---- software codecs ----
struct SoftCodec {
    virtual ~SoftCodec() {}
    virtual bool decode(const u8* d, u32 n) = 0;
    Image img;
};
bool soft_supported(const Dib& d);
std::unique_ptr<SoftCodec> soft_open(const Dib& d);

// ---- VCM (vfw.cpp) ----
u32 ic_open(u32 type, u32 handler, u32 mode);
u32 ic_locate(u32 type, u32 handler, u32 in, u32 out, u32 mode);
u32 ic_send(u32 hic, u32 msg, u32 a, u32 b);
u32 ic_close(u32 hic);
u32 ic_decompress(u32 hic, u32 fl, u32 in, u32 src, u32 out, u32 dst);
constexpr u32 ICM_GET_FORMAT = 0x400A, ICM_QUERY = 0x400B, ICM_BEGIN = 0x400C, ICM_DECOMP = 0x400D, ICM_END = 0x400E;

// Decoder producing either BGRA images or a caller-chosen DIB.
struct Decoder {
    virtual ~Decoder() {}
    virtual bool decode(const u8* d, u32 n, bool key) = 0;
    virtual const Image& image() = 0;
};
std::unique_ptr<Decoder> decoder_open(const std::vector<u8>& fmt, u32 handler);

// ---- AVI ----
struct AviChunk { u64 off; u32 size, flags, id; u32 sample; };
struct AviStream {
    u32 type = 0, handler = 0, flags = 0, scale = 1, rate = 1, start = 0, length = 0, init = 0, sugg = 0, quality = 0, ssize = 0;
    u16 prio = 0, lang = 0;
    s16 rc[4] = {};
    std::vector<u8> fmt;
    std::string name;
    std::vector<AviChunk> idx;
    u32 samples = 0;
    double fps() const { return scale ? double(rate) / scale : 0; }
};
struct Avi {
    VFile* f = nullptr;
    u64 fsize = 0;
    u32 us_frame = 0, maxbps = 0, flags = 0, frames = 0, sugg = 0, w = 0, h = 0;
    std::vector<AviStream> st;
    ~Avi() { if (f) vfs_close(f); }
    bool read(u64 off, void* d, u32 n);
    int find(u32 type, int n = 0) const;
};
std::shared_ptr<Avi> avi_open(const std::string& path);
bool avi_audio(Avi& a, int s, Wav& out);
bool decode_audio(const u8* fmt, u32 fn, const u8* d, size_t n, Wav& out);

// ---- movies ----
struct Movie {
    int w = 0, h = 0;
    double fps = 0, dur = 0;
    Wav audio;
    Image frame;
    int cur = -1;
    virtual ~Movie() {}
    // Decode the frame shown at time t. Returns true if `frame` changed.
    virtual bool at(double t) { return false; }
    bool has_video() const { return w > 0; }
    bool has_audio() const { return !audio.pcm.empty(); }
};
std::unique_ptr<Movie> movie_open(const std::string& path);
std::unique_ptr<Movie> mpeg_open(std::vector<u8>&& data);
bool mpeg_audio(const u8* d, size_t n, Wav& out);

// ---- output ----
struct Screen {
    u32 hwnd = 0;
    Rect dst;       // in client coordinates; w == 0 means whole client
    bool full = false, visible = true;
    void draw(const Image& img, u32 dc = 0);
    void clear();
    ~Screen() { clear(); }
};
void draw_to_dc(u32 dc, const Image& img, Rect sr, Rect dr);
bool client_rect(u32 hwnd, Rect& r);

// Self-clocked player around a Movie.
struct Player : Media {
    std::unique_ptr<Movie> mv;
    MediaP snd;
    Screen scr;
    bool on = false, out = true;
    double base = 0, rate = 1;
    std::function<void()> on_tick_;
    u64 t0 = 0;
    explicit Player(std::unique_ptr<Movie> m);
    double length() override { return mv->dur; }
    double pos() override;
    void play() override;
    void pause() override;
    void seek(double t) override;
    void gain(float l, float r) override { if (snd) snd->gain(l, r); }
    void speed(double r) override;
    bool has_audio() override { return snd != nullptr; }
    bool has_video() override { return mv->has_video(); }
    int width() override { return mv->w; }
    int height() override { return mv->h; }
    double fps() override { return mv->fps; }
    Fmt audio_fmt() override { return mv->audio.fmt; }
    void tick() override;
    void target(u32 hwnd, const Rect* dst, bool fullscreen) override;
    void show(bool v) override;
    void redraw(u32 dc = 0) override;
};
std::shared_ptr<Player> player_open(const std::string& path);

// ---- COM helpers ----
constexpr u32 S_OK_ = 0, S_FALSE_ = 1, E_NOIFACE = 0x80004002, E_NOTIMPL_ = 0x80004001, E_INVAL = 0x80070057, E_PTR = 0x80004003,
              E_FAIL_ = 0x80004005, E_ABORT_ = 0x80004004, E_UNEXP = 0x8000FFFF;
inline double dbl(const Args& a, int i) { return rd<double>(a.sp + 4 * i); }
inline s64 i64(const Args& a, int i) { return rd<s64>(a.sp + 4 * i); }
inline u32 vcall(u32 o, int i, std::initializer_list<u32> args) { return guest_call(r32(r32(o) + 4 * i), args); }
inline void addref(u32 o) { if (gok(o)) vcall(o, 1, {o}); }
inline void release(u32 o) { if (gok(o)) vcall(o, 2, {o}); }
u32 guid_mem(const char* s);  // cached guest GUID
struct GTmp { u32 p; GTmp(u32 n) : p(galloc(n)) {} ~GTmp() { gfree(p); } GTmp(const GTmp&) = delete; operator u32() const { return p; } };

// Opens any playable file (video, WAV or MIDI) as a Player.
std::shared_ptr<Player> any_player(const std::string& path);
u32 graph_create(u32 iid, u32 out);
// Feeds decoded frames to a renderer filter the guest added to a graph (dsfilter.cpp).
struct Sink {
    virtual ~Sink() {}
    virtual void state(u32 st) = 0;  // 0 stop, 1 pause, 2 run
    virtual void push(const Image& img, double t) = 0;
    virtual void eos() = 0;
};
std::unique_ptr<Sink> sink_connect(u32 filter, u32 graph, int w, int h, double fps, double dur);
// COM object with one or more interfaces sharing a refcount.
struct ComObj {
    u32 id = 0, refs = 1;
    std::vector<u32> ifs;
    virtual ~ComObj() {}
    virtual int query(u32 iid) = 0;  // interface index or -1
};
u32 com_add(ComObj* o, std::initializer_list<u32> vts);
ComObj* com_get(u32 o);
ComObj* com_by_id(u32 id);
template <class T> T* com_as(u32 o) { return static_cast<T*>(com_get(o)); }
u32 com_qi(const Args& a);
u32 com_addref(const Args& a);
u32 com_release(const Args& a);
u32 com_out(ComObj* o, int i, u32 out);
u32 ev_new();
void ev_reset(u32 h);
void ev_free(u32 h);
inline u32 m_ok(const Args&) { return 0; }
inline u32 m_noimpl(const Args&) { return E_NOTIMPL_; }
#define COM_UNK {"QueryInterface", 2, com_qi}, {"AddRef", 0, com_addref}, {"Release", 0, com_release}
#define COM_M(T, name, n, ...) {#name, n, [](const Args& a) -> u32 { T* o = com_as<T>(a[0]); if (!o) return E_UNEXP; (void)o; __VA_ARGS__ }}
#define COM_OK(name, n) {#name, n, m_ok}
#define COM_NI(name, n) {#name, n, m_noimpl}
#define NEEDP(i) if (!gok(a[i])) return E_PTR;
}  // namespace med

// Neural 2x upscaler: ArtCNN C4F16 (MIT, (c) 2024 Joao Chrisostomo), executed with Metal compute.
// Architecture: conv3x3(1->16), 4x [conv3x3(16->16) + ReLU], conv3x3(16->16) + skip, conv3x3(16->4), depth-to-space.
// The network doubles luma; chroma comes from a bilinear upsample of the source.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "hostint.h"
#include <mach-o/dyld.h>
#include <cstdio>
#include <map>

namespace hgfx {

static const char* kModel = "models/ArtCNN_C4F16.onnx";

// ---- minimal ONNX protobuf reader (graph initializers only) ----
struct PB {
    const u8 *p, *e;
    bool more() const { return p < e; }
    u64 var() {
        u64 v = 0;
        for (int s = 0; p < e && s < 64; s += 7) {
            u8 b = *p++;
            v |= u64(b & 0x7f) << s;
            if (!(b & 0x80)) break;
        }
        return v;
    }
    PB sub() {
        u64 n = var();
        if (n > u64(e - p)) n = e - p;
        PB r{p, p + n};
        p += n;
        return r;
    }
    void skip(int wt) {
        switch (wt) {
        case 0: var(); break;
        case 1: p += std::min<ptrdiff_t>(8, e - p); break;
        case 2: sub(); break;
        case 5: p += std::min<ptrdiff_t>(4, e - p); break;
        default: p = e;
        }
    }
};
struct Tensor { std::vector<u64> dims; std::vector<float> data; };

static std::map<std::string, Tensor> read_onnx(const std::vector<u8>& buf) {
    std::map<std::string, Tensor> out;
    PB m{buf.data(), buf.data() + buf.size()};
    while (m.more()) {
        u64 k = m.var();
        if (k != ((7 << 3) | 2)) { m.skip(k & 7); continue; }
        PB g = m.sub();
        while (g.more()) {
            u64 gk = g.var();
            if (gk != ((5 << 3) | 2)) { g.skip(gk & 7); continue; }
            PB t = g.sub();
            Tensor ten;
            std::string name;
            while (t.more()) {
                u64 tk = t.var();
                int f = int(tk >> 3), wt = tk & 7;
                if (f == 1 && wt == 0) ten.dims.push_back(t.var());
                else if (f == 1 && wt == 2) { PB s = t.sub(); while (s.more()) ten.dims.push_back(s.var()); }
                else if (f == 8 && wt == 2) { PB s = t.sub(); name.assign((const char*)s.p, s.e - s.p); }
                else if ((f == 9 || f == 4) && wt == 2) {
                    PB s = t.sub();
                    ten.data.resize((s.e - s.p) / 4);
                    memcpy(ten.data.data(), s.p, ten.data.size() * 4);
                } else if (f == 4 && wt == 5 && t.e - t.p >= 4) {
                    float v; memcpy(&v, t.p, 4); t.p += 4; ten.data.push_back(v);
                } else t.skip(wt);
            }
            out[name] = std::move(ten);
        }
    }
    return out;
}

static const char* kSrc = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct P { int w, h, relu, skip; };
constant float3 LW = float3(0.299, 0.587, 0.114);

static inline int2 cl(int2 c, constant P& p) { return clamp(c, int2(0), int2(p.w - 1, p.h - 1)); }

kernel void conv_in(texture2d<float> src [[texture(0)]], device half4* dst [[buffer(0)]],
                    constant half4* wt [[buffer(1)]], constant half4* bias [[buffer(2)]],
                    constant P& p [[buffer(3)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= p.w || int(g.y) >= p.h) return;
    half4 a0 = bias[0], a1 = bias[1], a2 = bias[2], a3 = bias[3];
    for (int t = 0; t < 9; t++) {
        int2 c = cl(int2(g) + int2(t % 3 - 1, t / 3 - 1), p);
        half y = half(dot(src.read(uint2(c)).rgb, LW));
        a0 += wt[t * 4] * y; a1 += wt[t * 4 + 1] * y; a2 += wt[t * 4 + 2] * y; a3 += wt[t * 4 + 3] * y;
    }
    int o = (int(g.y) * p.w + int(g.x)) * 4;
    dst[o] = a0; dst[o + 1] = a1; dst[o + 2] = a2; dst[o + 3] = a3;
}

// 16 -> 16 conv. Each thread produces two horizontally adjacent pixels.
kernel void conv_mid(device const half4* src [[buffer(0)]], device half4* dst [[buffer(1)]],
                     constant half4* wt [[buffer(2)]], constant half4* bias [[buffer(3)]],
                     constant P& p [[buffer(4)]], device const half4* skip [[buffer(5)]],
                     uint2 g [[thread_position_in_grid]]) {
    int x0 = int(g.x) * 2, y = int(g.y);
    if (x0 >= p.w || y >= p.h) return;
    half4 a[4], b[4];
    for (int i = 0; i < 4; i++) a[i] = b[i] = bias[i];
    for (int dy = 0; dy < 3; dy++) {
        int yy = clamp(y + dy - 1, 0, p.h - 1) * p.w;
        half4 row[4][4];
        for (int k = 0; k < 4; k++) {
            int o = (yy + clamp(x0 + k - 1, 0, p.w - 1)) * 4;
            for (int i = 0; i < 4; i++) row[k][i] = src[o + i];
        }
        for (int dx = 0; dx < 3; dx++) {
            constant half4* w = wt + (dy * 3 + dx) * 64;
            for (int i = 0; i < 4; i++) {
                half4 va = row[dx][i], vb = row[dx + 1][i];
                for (int c = 0; c < 4; c++) {
                    constant half4* wc = w + (i * 4 + c) * 4;
                    half sa = va[c], sb = vb[c];
                    for (int j = 0; j < 4; j++) { a[j] = fma(wc[j], half4(sa), a[j]); b[j] = fma(wc[j], half4(sb), b[j]); }
                }
            }
        }
    }
    int o = (y * p.w + x0) * 4;
    for (int i = 0; i < 4; i++) {
        half4 ra = a[i], rb = b[i];
        if (p.relu) { ra = max(ra, half4(0)); rb = max(rb, half4(0)); }
        if (p.skip) { ra += skip[o + i]; if (x0 + 1 < p.w) rb += skip[o + 4 + i]; }
        dst[o + i] = ra;
        if (x0 + 1 < p.w) dst[o + 4 + i] = rb;
    }
}

kernel void conv_out(device const half4* src [[buffer(0)]], constant half4* wt [[buffer(1)]],
                     constant half4* bias [[buffer(2)]], constant P& p [[buffer(3)]],
                     texture2d<float> img [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]],
                     uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= p.w || int(g.y) >= p.h) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::pixel);
    half4 a = bias[0];
    for (int t = 0; t < 9; t++) {
        int2 c = cl(int2(g) + int2(t % 3 - 1, t / 3 - 1), p);
        int o = (c.y * p.w + c.x) * 4;
        for (int i = 0; i < 4; i++) {
            half4 v = src[o + i];
            for (int k = 0; k < 4; k++) a = fma(wt[t * 16 + i * 4 + k], half4(v[k]), a);
        }
    }
    for (int i = 0; i < 4; i++) {
        uint2 q = g * 2 + uint2(i & 1, i >> 1);
        float3 base = img.sample(s, (float2(q) + 0.5) * 0.5).rgb;
        float d = saturate(float(a[i])) - dot(base, LW);
        dst.write(float4(saturate(base + d), 1.0), q);
    }
}
)MSL";

struct Layer { id<MTLBuffer> w, b; };
static struct {
    bool tried = false, ok = false;
    Layer L[7];
    id<MTLComputePipelineState> in, mid, out;
    id<MTLBuffer> f[3];
    id<MTLTexture> dst;
    int w = 0, h = 0;
} N;

static std::vector<u8> slurp(const std::string& path) {
    std::vector<u8> v;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0 && n < (64 << 20)) { v.resize(n); if (fread(v.data(), 1, n, f) != size_t(n)) v.clear(); }
    fclose(f);
    return v;
}

static id<MTLBuffer> halfbuf(const std::vector<float>& v) {
    std::vector<_Float16> h(v.begin(), v.end());
    return [device() newBufferWithBytes:h.data() length:h.size() * 2 options:MTLResourceStorageModeShared];
}

static bool load() {
    std::vector<std::string> cand;
    auto under = [&](const std::string& d) { cand.push_back(d + "/" + kModel); cand.push_back(d + "/data/" + kModel); };
    if (const char* e = getenv("W98_MODEL")) cand.push_back(e);
    if (const char* e = getenv("W98_ROOT"); e && *e) under(e);
    if (!cfg.root.empty()) {  // cfg.root is the data directory
        cand.push_back(cfg.root + "/" + kModel);
        under(cfg.root + "/..");
    }
    char exe[4096];
    uint32_t n = sizeof exe;
    if (_NSGetExecutablePath(exe, &n) == 0) {
        std::string d = exe;
        d = d.substr(0, d.rfind('/'));
        under(d);                        // iOS app bundle
        under(d + "/../Resources");      // macOS app bundle
        for (int i = 0; i < 5; i++) { d += "/.."; under(d); }
    }
    under(".");
    std::vector<u8> buf;
    for (auto& c : cand) if (!(buf = slurp(c)).empty()) break;
    if (buf.empty()) { logf("host: neural model %s not found", kModel); return false; }
    auto T = read_onnx(buf);
    for (int l = 0; l < 7; l++) {
        auto& k = T["kernel_oih_" + std::to_string(l)];
        auto& b = T["const_" + std::to_string(2 * l + 1)];
        u64 co = l == 6 ? 4 : 16, ci = l == 0 ? 1 : 16;
        if (k.dims != std::vector<u64>{co, ci, 3, 3} || k.data.size() != co * ci * 9 || b.data.size() != co) {
            logf("host: unexpected neural model layout");
            return false;
        }
        std::vector<float> w(co * ci * 9);
        for (u64 o = 0; o < co; o++)
            for (u64 i = 0; i < ci; i++)
                for (u64 t = 0; t < 9; t++) w[(t * ci + i) * co + o] = k.data[(o * ci + i) * 9 + t];
        N.L[l] = {halfbuf(w), halfbuf(b.data)};
    }
    id<MTLLibrary> lib = compile(kSrc, "neural");
    if (!lib) return false;
    auto ps = [&](NSString* s) -> id<MTLComputePipelineState> {
        NSError* err = nil;
        id<MTLComputePipelineState> r = [device() newComputePipelineStateWithFunction:[lib newFunctionWithName:s] error:&err];
        if (!r) logf("host: %s", err.localizedDescription.UTF8String);
        return r;
    };
    N.in = ps(@"conv_in"); N.mid = ps(@"conv_mid"); N.out = ps(@"conv_out");
    if (!N.in || !N.mid || !N.out) return false;
    logf("host: neural upscaler ready (ArtCNN C4F16)");
    return true;
}

bool neural_load() {
    if (!N.tried) { N.tried = true; N.ok = load(); }
    return N.ok;
}

id<MTLTexture> neural_encode(id<MTLCommandBuffer> cb, id<MTLTexture> src) {
    if (!neural_load()) return nil;
    int w = int(src.width), h = int(src.height);
    if (w != N.w || h != N.h) {
        N.w = w; N.h = h;
        for (auto& f : N.f) f = [device() newBufferWithLength:size_t(w) * h * 32 options:MTLResourceStorageModePrivate];
        N.dst = make_tex(w * 2, h * 2, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
    }
    struct { int w, h, relu, skip; } p{w, h, 0, 0};
    MTLSize tg = MTLSizeMake(16, 8, 1), full = MTLSizeMake(w, h, 1), halfw = MTLSizeMake((w + 1) / 2, h, 1);
    id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
    [e setComputePipelineState:N.in];
    [e setTexture:src atIndex:0];
    [e setBuffer:N.f[0] offset:0 atIndex:0];
    [e setBuffer:N.L[0].w offset:0 atIndex:1];
    [e setBuffer:N.L[0].b offset:0 atIndex:2];
    [e setBytes:&p length:sizeof p atIndex:3];
    [e dispatchThreads:full threadsPerThreadgroup:tg];

    [e setComputePipelineState:N.mid];
    int cur = 0;
    for (int l = 1; l <= 5; l++) {
        int nx = cur == 1 ? 2 : 1;
        p.relu = l < 5; p.skip = l == 5;
        [e setBuffer:N.f[cur] offset:0 atIndex:0];
        [e setBuffer:N.f[nx] offset:0 atIndex:1];
        [e setBuffer:N.L[l].w offset:0 atIndex:2];
        [e setBuffer:N.L[l].b offset:0 atIndex:3];
        [e setBytes:&p length:sizeof p atIndex:4];
        [e setBuffer:N.f[0] offset:0 atIndex:5];
        [e dispatchThreads:halfw threadsPerThreadgroup:tg];
        cur = nx;
    }
    [e setComputePipelineState:N.out];
    [e setBuffer:N.f[cur] offset:0 atIndex:0];
    [e setBuffer:N.L[6].w offset:0 atIndex:1];
    [e setBuffer:N.L[6].b offset:0 atIndex:2];
    [e setBytes:&p length:sizeof p atIndex:3];
    [e setTexture:src atIndex:0];
    [e setTexture:N.dst atIndex:1];
    [e dispatchThreads:full threadsPerThreadgroup:tg];
    [e endEncoding];
    return N.dst;
}

}  // namespace hgfx

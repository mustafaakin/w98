// MPEG-1 program and elementary streams, decoded by pl_mpeg.
#include "media.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO
#include "pl_mpeg.h"
#pragma clang diagnostic pop

namespace med {

bool mpeg_audio(const u8* d, size_t n, Wav& w) {
    if (n < 8) return false;
    std::vector<u8> buf(d, d + n);
    buf.resize(n + 64);
    plm_audio_t* a = plm_audio_create_with_buffer(plm_buffer_create_with_memory(buf.data(), n, 0), 1);
    if (!plm_audio_has_header(a)) { plm_audio_destroy(a); return false; }
    w.fmt = Fmt{u32(plm_audio_get_samplerate(a)), 2, 16, false};
    w.pcm.clear();
    while (plm_samples_t* s = plm_audio_decode(a)) {
        size_t o = w.pcm.size();
        w.pcm.resize(o + s->count * 4);
        s16* out = (s16*)(w.pcm.data() + o);
        for (u32 i = 0; i < s->count * 2; i++) out[i] = s16(std::clamp(s->interleaved[i], -1.f, 1.f) * 32767.f);
        if (w.pcm.size() > (256u << 20)) break;
    }
    plm_audio_destroy(a);
    return !w.pcm.empty();
}

namespace {
struct Mpeg : Movie {
    std::vector<u8> es;
    size_t esn = 0;
    plm_video_t* v = nullptr;
    int total = 0;
    std::vector<std::pair<int, size_t>> gops;  // (frame index, offset)
    ~Mpeg() override { if (v) plm_video_destroy(v); }
    bool at(double t) override {
        if (!v) return false;
        int want = std::clamp(int(t * fps + 1e-6), 0, total - 1);
        if (want == cur) return false;
        auto g = std::upper_bound(gops.begin(), gops.end(), std::make_pair(want, ~size_t(0)));
        if (g != gops.begin()) --g;
        if (want < cur || (!gops.empty() && g->first > cur + 1)) {
            plm_video_rewind(v);
            cur = -1;
            if (!gops.empty() && g->first > 0) { plm_buffer_seek(v->buffer, g->second); cur = g->first - 1; }
        }
        plm_frame_t* f = nullptr;
        while (cur < want) {
            plm_frame_t* n = plm_video_decode(v);
            if (!n) break;
            f = n; cur++;
        }
        if (!f) return false;
        plm_frame_to_bgra(f, (u8*)frame.px.data(), w * 4);
        return true;
    }
};

double pts(const u8* p) {
    u64 t = u64(p[0] & 0x0E) << 29 | u64(p[1]) << 22 | u64(p[2] & 0xFE) << 14 | u64(p[3]) << 7 | p[4] >> 1;
    return t / 90000.0;
}
}  // namespace

std::unique_ptr<Movie> mpeg_open(std::vector<u8>&& data) {
    auto m = std::make_unique<Mpeg>();
    std::vector<u8> au;
    double vpts = -1, apts = -1;
    const u8* d = data.data(); size_t n = data.size();
    if (n < 16) return nullptr;
    if (d[3] == 0xB3) m->es = std::move(data);
    else {
        int vid = -1, aid = -1;
        for (size_t i = 0; i + 6 <= n;) {
            if (d[i] || d[i + 1] || d[i + 2] != 1) { i++; continue; }
            u8 c = d[i + 3];
            if (c == 0xBA) {
                if (i + 14 > n) break;
                i += (d[i + 4] & 0xC0) == 0x40 ? 14 + (d[i + 13] & 7) : 12;
                continue;
            }
            if (c == 0xB9) { i += 4; continue; }
            if (c < 0xBB) { i += 4; continue; }
            size_t len = d[i + 4] << 8 | d[i + 5], p = i + 6, e = std::min(n, p + len);
            i = p + len;
            bool isv = (c & 0xF0) == 0xE0, isa = (c & 0xE0) == 0xC0;
            if (!isv && !isa) continue;
            int& id = isv ? vid : aid;
            if (id < 0) id = c;
            if (id != c || p + 3 > e) continue;
            double t = -1;
            if ((d[p] & 0xC0) == 0x80) {
                if ((d[p + 1] & 0x80) && p + 8 <= e) t = pts(d + p + 3);
                p += 3 + d[p + 2];
            } else {
                while (p < e && d[p] == 0xFF) p++;
                if (p < e && (d[p] & 0xC0) == 0x40) p += 2;
                if (p + 5 <= e && (d[p] & 0xE0) == 0x20) { t = pts(d + p); p += (d[p] & 0x10) ? 10 : 5; }
                else p++;
            }
            if (p >= e) continue;
            double& first = isv ? vpts : apts;
            if (first < 0 && t >= 0) first = t;
            auto& o = isv ? m->es : au;
            o.insert(o.end(), d + p, d + e);
        }
    }
    if (!au.empty()) mpeg_audio(au.data(), au.size(), m->audio);
    if (m->es.size() > 16) {
        // Index pictures and GOPs.
        const u8* e = m->es.data(); size_t k = m->es.size();
        size_t seq = 0; bool have_seq = false, mpeg2 = false;
        for (size_t i = 0; i + 8 <= k; i++) {
            if (e[i + 2] != 1 || e[i] || e[i + 1]) continue;
            u8 c = e[i + 3];
            if (c == 0xB3) { seq = i; have_seq = true; }
            else if (c == 0xB5 && m->total < 2) mpeg2 = true;
            else if (c == 0xB8) { m->gops.push_back({m->total, have_seq ? seq : i}); have_seq = false; }
            else if (c == 0) m->total++;
            i += 3;
        }
        if (mpeg2) { logf("video: MPEG-2 streams are not supported"); return nullptr; }
        m->es.insert(m->es.end(), {0, 0, 1, 0xB7, 0, 0, 0, 0});
        k = m->esn = m->es.size();
        m->es.resize(k + 64);
        m->v = plm_video_create_with_buffer(plm_buffer_create_with_memory(m->es.data(), k, 0), 1);
        if (m->total && plm_video_has_header(m->v)) {
            m->w = plm_video_get_width(m->v); m->h = plm_video_get_height(m->v); m->fps = plm_video_get_framerate(m->v);
            if (m->w > 0 && m->h > 0 && m->fps > 0) { m->frame.size(m->w, m->h); m->dur = m->total / m->fps; }
            else m->w = m->h = 0;
        }
        if (!m->w) { plm_video_destroy(m->v); m->v = nullptr; }
    }
    if (m->has_audio()) {
        if (m->w && vpts >= 0 && apts >= 0 && fabs(apts - vpts) < 2) {
            long sh = long((apts - vpts) * m->audio.fmt.rate) * 4;
            auto& p = m->audio.pcm;
            if (sh > 0) p.insert(p.begin(), sh, 0);
            else if (sh < 0 && size_t(-sh) < p.size()) p.erase(p.begin(), p.begin() - sh);
        }
        if (!m->w) m->dur = double(m->audio.pcm.size() / 4) / m->audio.fmt.rate;
    }
    if (!m->w && !m->has_audio()) return nullptr;
    return m;
}
}  // namespace med

// MPU-401 UART interface at 0x330, feeding the w98 General MIDI synthesizer.
#include "dsnd.h"

namespace dos {
namespace snd {

namespace {

struct Mpu {
    aud::Synth* syn = nullptr;
    float gl = 1, gr = 1;
    std::deque<u8> fifo;
    bool uart = false;
    u8 param = 0;       // intelligent-mode command awaiting its data byte
    u8 tempo = 100;
    int direct = 0;     // bytes left of a "want to send data" message; -1 = until end of sysex
    bool direct_start = false;
    u8 track_status[8] = {};
    int track = 0;

    // MIDI stream parser
    u8 status = 0, data[2] = {};
    int n = 0, skip = 0;
    bool sysex = false;
    std::vector<u8> sx;
    u64 last_at = 0;
};
Mpu* M;

aud::Synth* synth() {
    if (!M->syn && aud::mixing_on()) {
        M->syn = aud::synth_new();
        aud::synth_gain(M->syn, M->gl, M->gr);
    }
    return M->syn;
}

int dlen(u8 s) { return (s & 0xe0) == 0xc0 ? 1 : 2; }

void send(u32 msg) {
    if ((msg & 0xf0) == 0x90 && (msg >> 16)) stats.midi_notes++;
    if (trace > 2) logf("midi %06x", msg);
    aud::Synth* s = synth();
    if (!s) return;
    // Line up with the buffered PCM output.
    u64 at = std::max(M->last_at, now_us() + 45000);
    M->last_at = at;
    aud::synth_msg(s, msg, at);
}

void parser_reset() { M->status = 0; M->n = M->skip = 0; M->sysex = false; M->sx.clear(); }

void queue(u8 b) { if (M->fifo.size() < 64) M->fifo.push_back(b); }

void command(u8 c) {
    STRACE("mpu: cmd %02x", c);
    M->param = 0; M->direct = 0;
    if (c == 0xff) {
        M->fifo.clear();
        M->uart = false;
        M->tempo = 100;
        memset(M->track_status, 0, sizeof M->track_status);
        midi_reset();
        queue(0xfe);
        return;
    }
    if (c == 0x3f) { M->uart = true; M->fifo.clear(); queue(0xfe); return; }
    if (M->uart) return;
    queue(0xfe);
    switch (c) {
        case 0xab: queue(0); break;
        case 0xac: queue(0x15); break;
        case 0xad: queue(0x01); break;
        case 0xaf: queue(M->tempo); break;
        case 0xdf: M->direct = -1; M->direct_start = true; break;
        case 0xe0: case 0xe1: case 0xe2: case 0xe4: case 0xe6: case 0xe7:
        case 0xec: case 0xed: case 0xee: case 0xef: M->param = c; break;
        default:
            if (c >= 0xd0 && c <= 0xd7) { M->track = c & 7; M->direct = 1; M->direct_start = true; }
            else if (c >= 0xa0 && c <= 0xa7) queue(0);
    }
}

void data(u8 b) {
    if (M->uart) { midi_byte(b); return; }
    if (M->param) {
        if (M->param == 0xe0) M->tempo = b;
        M->param = 0;
        return;
    }
    if (M->direct < 0) {
        if (M->direct_start) {
            M->direct_start = false;
            if (b == 0xf2) M->direct = 3;
            else if (b == 0xf1 || b == 0xf3) M->direct = 2;
            else if (b != 0xf0) M->direct = 1;
        }
        midi_byte(b);
        if (M->direct < 0) { if (b == 0xf7) M->direct = 0; }
        else M->direct--;
        return;
    }
    if (M->direct > 0) {
        if (M->direct_start) {
            M->direct_start = false;
            if (b >= 0x80 && b < 0xf0) { M->track_status[M->track] = b; M->direct = dlen(b) + 1; }
            else if (b < 0x80 && M->track_status[M->track]) {
                u8 s = M->track_status[M->track];
                midi_byte(s); M->direct = dlen(s);
            } else { M->direct = 0; return; }
        }
        midi_byte(b);
        M->direct--;
        return;
    }
    midi_byte(b);  // programs that skip the UART command
}

}  // namespace

void midi_byte(u8 b) {
    if (!M) return;
    if (b >= 0xf8) {  // real time, may interleave
        if (b == 0xff) { parser_reset(); send(0xff); }
        return;
    }
    if (b == 0xf0) { parser_reset(); M->sysex = true; M->sx.push_back(b); return; }
    if (M->sysex) {
        if (b < 0x80) { if (M->sx.size() < 4096) M->sx.push_back(b); return; }
        M->sx.push_back(0xf7);
        M->sysex = false;
        if (aud::Synth* s = synth()) aud::synth_sysex(s, M->sx.data(), u32(M->sx.size()));
        M->sx.clear();
        if (b == 0xf7) return;
    }
    if (b >= 0xf0) {
        M->status = 0; M->n = 0;
        M->skip = b == 0xf2 ? 2 : (b == 0xf1 || b == 0xf3) ? 1 : 0;
        return;
    }
    if (b & 0x80) { M->status = b; M->n = M->skip = 0; return; }
    if (M->skip) { M->skip--; return; }
    if (!M->status) return;
    M->data[M->n++] = b;
    if (M->n == dlen(M->status)) {
        send(M->status | M->data[0] << 8 | (M->n > 1 ? M->data[1] << 16 : 0));
        M->n = 0;
    }
}

void midi_reset() {
    if (!M) return;
    parser_reset();
    M->last_at = 0;
    if (M->syn) aud::synth_reset(M->syn);
}

void midi_gain(float l, float r) {
    if (!M) return;
    M->gl = l; M->gr = r;
    if (M->syn) aud::synth_gain(M->syn, l, r);
}

void mpu_init() {
    if (M) { aud::synth_free(M->syn); delete M; }
    M = new Mpu;
    ports(0x330, 2,
        [](u16 p) -> u8 {
            if (p & 1) return M->fifo.empty() ? 0x80 : 0x00;
            if (M->fifo.empty()) return 0xfe;
            u8 b = M->fifo.front(); M->fifo.pop_front();
            return b;
        },
        [](u16 p, u8 v) { if (p & 1) command(v); else data(v); });
}

}  // namespace snd
}  // namespace dos

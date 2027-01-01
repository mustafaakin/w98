// Win16 MCI over the 32-bit mciSendCommand/mciSendString.
#include "mm16.h"
#include <cctype>

using namespace x16;
using namespace mm16;

namespace {
u32 mci_id(u32 id) { return u16(id) == 0xffff ? 0xffffffffu : H(id); }
u32 cmd(u32 id, u32 msg, u32 fl, u32 p) { return M("mciSendCommandA", id, msg, fl, p); }
u32 devtype(u32 id) {
    Buf b(16); w32(b + 8, 4);
    return cmd(id, 0x80b, 0x100, b) ? 0 : r32(b + 4);
}

u32 send(u32 id16, u32 msg, u32 fl, u32 seg) {
    video_hook();
    u32 id = mci_id(id16), p = seg ? lin16(seg) : 0;
    if (!p) {
        if (seg) return 297;
        return cmd(id, msg, fl, 0);
    }
    Buf b(128);
    if (fl & 1) w32(b, H(r16(p)));
    auto in = [&](int n) { memcpy(MEM + b.p + 4, MEM + p + 4, 4 * n); };
    auto L = [&](int o) { w32(b + o, lin16(r32(p + o))); };
    u32 r;
    switch (msg) {
    case 0x803: {  // OPEN
        w32(b + 4, r16(p + 4));
        if (fl & 0x2000) { if (fl & 0x1000) w32(b + 8, r32(p + 8)); else L(8); }
        if (fl & 0x200) {
            if (fl & 0x800) w32(b + 12, r32(p + 12));
            else {
                L(12);
                if (!*gstr(r32(b + 12)) && (fl & 0x2000)) fl &= ~0x200u;  // an empty name opens a new, empty element
            }
        }
        if (fl & 0x400) L(16);
        if (fl & 0xffff0000) {
            w32(b + 20, r32(p + 20));
            if (fl & 0x20000) w32(b + 24, H(r16(p + 24)));
        }
        r = cmd(id, msg, fl, b);
        if (!r) { w16(p + 4, h16(r32(b + 4))); video_opened(r32(b + 4)); }
        return r;
    }
    case 0x806:  // PLAY
        in(3);
        r = cmd(id, msg, fl, b);
        if (!r && (fl & 0xc) == 0xc && r32(b + 4) == r32(b + 8)) video_show(id);
        return r;
    case 0x807: case 0x80e: case 0x830: in(1); return cmd(id, msg, fl, b);
    case 0x80f: case 0x856: in(2); return cmd(id, msg, fl, b);
    case 0x80d: in(7); return cmd(id, msg, fl, b);
    case 0x805: case 0x813: case 0x850: L(4); return cmd(id, msg, fl, b);
    case 0x812:  // SOUND
        return M("sndPlaySoundA", fl & 0x100 ? lin16(r32(p + 4)) : 0, 1) ? 0 : 275;
    case 0x80a:  // INFO
        in(3); L(4);
        return cmd(id, msg, fl, b);
    case 0x80b:  // GETDEVCAPS
        in(2);
        r = cmd(id, msg, fl, b);
        if (!r) w32(p + 4, r32(b + 4));
        return r;
    case 0x810:  // SYSINFO
        in(3); L(4); w32(b + 16, r16(p + 16));
        return cmd(id, msg, fl, b);
    case 0x811:  // BREAK
        w32(b + 4, S(p + 4));
        if (fl & 0x200) w32(b + 8, H(r16(p + 8)));
        return cmd(id, msg, fl, b);
    case 0x814: {  // STATUS
        in(3);
        u32 item = r32(b + 8);
        r = cmd(id, msg, fl, b);
        if (r) return r;
        u32 v = r32(b + 4);
        if (item >= 0x4000 && item <= 0x4004 && devtype(id) == 520) {
            if (item == 0x4001) v = h16(v);
            if (item == 0x4004) v = h16(video_palette(id));
        }
        w32(p + 4, v);
        return 0;
    }
    case 0x841:  // WINDOW
        if (fl & 0x10000) w32(b + 4, H(r16(p + 4)));
        if (fl & 0x40000) w32(b + 8, r16(p + 8));
        if (fl & 0x80000) L(12);
        return cmd(id, msg, fl, b);
    case 0x842: case 0x844: case 0x845:  // PUT, FREEZE, UNFREEZE
        if (fl & 0x10000) up16(p + 4, b + 4, 4);
        return cmd(id, msg, fl, b);
    case 0x843:  // WHERE
        r = cmd(id, msg, fl, b);
        if (!r) dn16(b + 4, p + 4, 4);
        return r;
    case 0x854:  // UPDATE
        if (fl & 0x10000) up16(p + 4, b + 4, 4);
        if (fl & 0x20000) w32(b + 20, H(r16(p + 12)));
        return cmd(id, msg, fl, b);
    case 0x873: case 0x876: in(3); return cmd(id, msg, fl, b);  // SETAUDIO, SETVIDEO
    case 0x875: in(3); return cmd(id, msg, fl, b);
    }
    return cmd(id, msg, fl, b);
}

// ---------------- string interface ----------------
struct Tok { std::string s, l; };
std::vector<Tok> split(const char* s) {
    std::vector<Tok> v;
    while (*s) {
        while (*s && isspace(u8(*s))) s++;
        if (!*s) break;
        std::string w;
        if (*s == '"') { s++; while (*s && *s != '"') w += *s++; if (*s) s++; }
        else while (*s && !isspace(u8(*s))) w += *s++;
        v.push_back({w, lower(w)});
    }
    return v;
}
bool isnum(const std::string& s) { return !s.empty() && isdigit(u8(s[0])); }
std::string join(const std::vector<Tok>& v) {
    std::string o;
    for (auto& t : v) {
        if (!o.empty()) o += ' ';
        o += t.s.empty() || t.s.find(' ') != std::string::npos ? "\"" + t.s + "\"" : t.s;
    }
    return o;
}
u32 find_dev(const std::string& n) { Str s(n); return M("mciGetDeviceIDA", s.p); }

u32 send_str(const std::string& c, std::string& out, u32 cb) {
    video_hook();
    auto t = split(c.c_str());
    std::string text = c;
    bool changed = false, handle = false, zero = false;
    u32 id = 0;
    std::string verb = t.empty() ? "" : t[0].l;
    if (t.size() >= 2) {
        if (verb != "open") id = find_dev(t[1].s);
        auto set = [&](size_t i, const std::string& s) { t[i] = {s, lower(s)}; changed = true; };
        std::string from, to;
        for (size_t i = 2; i < t.size(); i++) {
            const std::string k = t[i].l;
            bool nx = i + 1 < t.size() && isnum(t[i + 1].s);
            if (nx && ((verb == "open" && k == "parent") || (verb == "window" && k == "handle") || (verb == "update" && k == "hdc")))
                set(i + 1, std::to_string(H(strtoul(t[i + 1].s.c_str(), nullptr, 10))));
            if (verb == "play" && i + 1 < t.size()) { if (k == "from") from = t[i + 1].s; if (k == "to") to = t[i + 1].s; }
        }
        if ((verb == "seek" || verb == "cue") && t.size() > 2 && isnum(t[2].s)) { t.insert(t.begin() + 2, {"to", "to"}); changed = true; }
        if (verb == "set" && t.size() > 4 && t[2].l == "palette" && t[3].l == "assertion") {
            if (!id) return 263;
            video_assert(id, t[4].l == "on");
            return 0;
        }
        if (verb == "status" && t.size() > 3 && t[3].l == "handle") {
            if (t[2].l == "palette" && id && devtype(id) == 520) { out = std::to_string(h16(video_palette(id))); return 0; }
            handle = t[2].l == "window";
        }
        zero = verb == "play" && !from.empty() && from == to;
        if (changed) text = join(t);
    }
    Str s(text); Buf o(512);
    u32 r = M("mciSendStringA", s.p, o.p, 512, cb);
    out = gstr(o);
    if (!r) {
        if (verb == "open") video_opened(strtoul(out.c_str(), nullptr, 10));
        if (handle) out = std::to_string(h16(strtoul(out.c_str(), nullptr, 10)));
        if (zero && id) video_show(id);
    }
    return r;
}
std::map<u32, std::pair<u32, u32>> yields;
}  // namespace

MM16(701, mciSendCommand, "wwlS") { return send(a[0], a[1], a[2], a[3]); }
MM16(702, mciSendString, "ppww") {
    std::string c = gstr(a[0]), out;
    if (a[1] && a[2]) w8(a[1], 0);
    if (!a[0]) return 267;
    u32 r = send_str(c, out, H(a[3]));
    if (r) TRACE("mci16: \"%s\" failed with %u", c.c_str(), r);
    else if (!out.empty()) TRACE("mci16: \"%s\" -> %s", c.c_str(), out.c_str());
    if (!r && a[1] && a[2]) gstrcpy(a[1], out, a[2]);
    return r;
}
MM16(712, mciExecute, "p") { std::string out; return a[0] && !send_str(gstr(a[0]), out, 0); }
MM16(703, mciGetDeviceID, "p") { return a[0] ? h16(M("mciGetDeviceIDA", a[0])) : 0; }
MM16(705, mciLoadCommandResource, "wzw") { return 0xffff; }
MM16(714, mciSetYieldProc, "wSl") {
    if (a[1]) yields[a[0]] = {a[1], a[2]}; else yields.erase(a[0]);
    return 1;
}
MM16(716, mciGetYieldProc, "wp") {
    auto it = yields.find(a[0]);
    if (a[1]) w32(a[1], it == yields.end() ? 0 : it->second.second);
    return it == yields.end() ? 0 : it->second.first;
}
MM16(717, mciGetCreatorTask, "w") { return w16_task(); }

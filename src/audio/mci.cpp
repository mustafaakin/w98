#include "audio.h"
#include <cctype>

using namespace aud;

namespace {

enum : u32 {
    E_DEVID = 257, E_KEYWORD = 259, E_COMMAND = 261, E_HARDWARE = 262, E_DEVNAME = 263, E_NOCMD = 267, E_OVERFLOW = 268,
    E_MISSINGARG = 269, E_BADINT = 270, E_MISSING = 273, E_UNSUPPORTED = 274, E_NOTREADY = 276, E_RANGE = 282,
    E_FLAGS = 284, E_BADFMT = 293, E_NULLPARM = 297, E_NOTINSTALLED = 306, E_NOIDENTITY = 350,
};
enum : u32 { NOTIFY = 1, WAIT = 2, FROM = 4, TO = 8, TRACK = 0x10 };
enum : u32 { F_MS = 0, F_MSF = 2, F_TMSF = 10 };
enum : u32 { M_STOP = 525, M_PLAY = 526, M_PAUSE = 529, M_OPEN = 530 };
enum : u32 { N_OK = 1, N_SUPERSEDED = 2, N_ABORTED = 4 };
constexpr u32 LEADIN = 150, SPF = 588, ALL = 0xFFFFFFFF;

struct Trk { u32 start, len; bool audio; };
struct Dev { std::string name; u32 fmt = F_MSF; };
std::map<u32, Dev> devs;

struct Drive {
    VoiceP v;
    u32 mode = M_STOP;
    u32 pos = 0, from = 0, to = 0, fed = 0;
    u32 ncb = 0, nid = 0;
    bool pending = false;
    bool onl = true, onr = true;
    u32 gen = 0;
} & cd = *new Drive;
u32 auxvol = 0xFFFFFFFF;

std::vector<Trk> toc() {
    std::vector<Trk> t;
    for (int i = 1, n = cd_tracks(); i <= n; i++) {
        Trk k{};
        if (cd_track(i, k.start, k.len, k.audio)) t.push_back(k);
    }
    return t;
}
u32 disc_end(const std::vector<Trk>& t) { return t.empty() ? 0 : t.back().start + t.back().len; }
int track_at(const std::vector<Trk>& t, u32 lba) {
    int i = 0;
    while (i + 1 < (int)t.size() && t[i + 1].start <= lba) i++;
    return i;
}

void post(u32 cb, u32 id, u32 st) { post_message(cb, 0x3B9, st, id); }
void finish_notify(u32 st) {
    if (cd.pending) { cd.pending = false; post(cd.ncb, cd.nid, st); }
}
void gain() {
    if (!cd.v) return;
    MixLock g(mix_mutex());
    cd.v->gl = cd.onl ? 1 : 0; cd.v->gr = cd.onr ? 1 : 0;
}

u32 cur_pos(u64 t) {
    if (cd.mode == M_STOP || !cd.v) return cd.pos;
    MixLock g(mix_mutex());
    return std::min(cd.to, cd.from + u32(u64(cd.v->pos(t)) / SPF));
}

void pump(u64 t) {
    if (cd.mode != M_PLAY) return;
    static u8 buf[25 * 2352];
    for (;;) {
        u64 p, end;
        { MixLock g(mix_mutex()); p = u64(cd.v->pos(t)); end = cd.v->end; cd.v->trim(t); }
        if (cd.fed >= cd.to) {
            if (p >= end) { cd.mode = M_STOP; cd.pos = cd.to; finish_notify(N_OK); }
            return;
        }
        if (end - p > 2 * RATE) return;
        u32 n = std::min<u32>(25, cd.to - cd.fed);
        memset(buf, 0, n * 2352);
        cd_read_audio(cd.fed, n, buf);
        cd.fed += n;
        MixLock g(mix_mutex());
        cd.v->append(buf, n * 2352, t);
    }
}
void halt(u64 t) {
    cd.pos = cur_pos(t);
    cd.mode = M_STOP;
    cd.gen++;
    if (cd.v) { MixLock g(mix_mutex()); cd.v->clear(t); }
    finish_notify(N_ABORTED);
}

// ---- time conversion ----
u32 msf(u32 f) { return std::min<u32>(f / 4500, 255) | (f / 75 % 60) << 8 | (f % 75) << 16; }
u32 to_len(u32 fmt, u32 f) { return fmt == F_MS ? u32(u64(f) * 1000 / 75) : msf(f); }
u32 to_pos(u32 fmt, const std::vector<Trk>& t, u32 lba) {
    if (fmt != F_TMSF) return to_len(fmt, lba + LEADIN);
    int i = track_at(t, lba);
    return u32(i + 1) | msf(lba - t[i].start) << 8;
}
bool from_pos(u32 fmt, const std::vector<Trk>& t, u32 v, bool is_end, u32& lba) {
    u32 end = disc_end(t);
    if (fmt == F_TMSF) {
        u32 k = v & 0xFF;
        if (k == t.size() + 1 && is_end) { lba = end; return true; }
        if (k < 1 || k > t.size()) return false;
        u32 f = ((v >> 8) & 0xFF) * 4500 + ((v >> 16) & 0xFF) * 75 + (v >> 24);
        lba = std::min(end, t[k - 1].start + f);
        return true;
    }
    u64 f = fmt == F_MS ? (u64(v) * 75 + 500) / 1000 : (v & 0xFF) * 4500 + ((v >> 8) & 0xFF) * 75 + ((v >> 16) & 0xFF);
    lba = f < LEADIN ? 0 : u32(std::min<u64>(f - LEADIN, end));
    lba = std::max(lba, t[0].start);
    return true;
}
u32 skip_data(const std::vector<Trk>& t, u32 lba) {
    if (lba >= disc_end(t)) return lba;
    int i = track_at(t, lba);
    if (t[i].audio) return lba;
    while (i < (int)t.size() && !t[i].audio) i++;
    return i < (int)t.size() ? t[i].start : disc_end(t);
}

// ---- commands ----
struct Cmd { u32 id, fl = 0, cb = 0, a = 0, b = 0, ret = 0; std::string str; };

bool is_cd_name(const std::string& n) {
    return n.rfind("cdaudio", 0) == 0 || (n.size() >= 2 && n[1] == ':' && (n.size() <= 3 || n.ends_with(".cda")));
}
u32 open_dev(const std::string& name, u32& id) {
    for (auto& [k, d] : devs) if (d.name == name) { id = k; return 0; }
    id = 1;
    while (devs.count(id)) id++;
    devs[id].name = name;
    return 0;
}
void close_dev(u32 id, u64 t) {
    auto it = devs.find(id);
    if (it == devs.end()) return;
    if (cd.nid == id || devs.size() == 1) halt(t);
    devs.erase(it);
}
u32 find_dev(const std::string& n) {
    if (n == "all") return ALL;
    for (auto& [k, d] : devs) if (d.name == n) return k;
    return mcif_find(n);
}

u32 do_play(Cmd& c, Dev& d, u64 t) {
    auto tc = toc();
    if (tc.empty()) return E_NOTREADY;
    u32 from = cur_pos(t), to = disc_end(tc);
    if ((c.fl & FROM) && !from_pos(d.fmt, tc, c.a, false, from)) return E_RANGE;
    if ((c.fl & TO) && !from_pos(d.fmt, tc, c.b, true, to)) return E_RANGE;
    if (to < from) return E_RANGE;
    from = skip_data(tc, from);
    if (from < to) {  // stop at the next data track
        for (int i = track_at(tc, from) + 1; i < (int)tc.size(); i++)
            if (!tc[i].audio) { to = std::min(to, tc[i].start); break; }
    }
    halt(t);
    cd.pos = std::min(from, disc_end(tc));
    if (c.fl & NOTIFY) { cd.pending = true; cd.ncb = c.cb; cd.nid = c.id; }
    if (from >= to) { finish_notify(N_OK); return 0; }
    if (!cd.v) {
        cd.v = voice_new(Fmt{44100, 2, 16, false}, BUS_CD);
        MixLock g(mix_mutex());
        cd.v->stream = true;
    }
    gain();
    cd.from = cd.fed = from; cd.to = to; cd.mode = M_PLAY; cd.nid = c.id;
    pump(t);
    if (c.fl & WAIT) {
        u32 gen = cd.gen;
        sched_wait([gen] { pump(now_us()); return cd.gen != gen || cd.mode != M_PLAY; }, 0xFFFFFFFF);
    }
    return 0;
}

u32 do_status(Cmd& c, Dev& d, u64 t) {
    if (!(c.fl & 0x100)) return E_MISSING;
    auto tc = toc();
    bool have = !tc.empty(), trk = c.fl & TRACK;
    if (trk && have && (c.b < 1 || c.b > tc.size())) return E_RANGE;
    switch (c.a) {
        case 4: c.ret = have ? cd.mode : u32(M_OPEN); return 0;
        case 5: case 7: c.ret = have; return 0;
        case 6: c.ret = d.fmt; return 0;
    }
    if (!have) return E_NOTREADY;
    const Trk& k = tc[trk ? c.b - 1 : 0];
    switch (c.a) {
        case 1: c.ret = to_len(d.fmt, trk ? k.len : disc_end(tc) - tc[0].start); return 0;
        case 2:
            if (trk && (c.fl & 0x200)) return E_FLAGS;
            c.ret = to_pos(d.fmt, tc, trk || (c.fl & 0x200) ? k.start : cur_pos(t));
            return 0;
        case 3: c.ret = (u32)tc.size(); return 0;
        case 8: c.ret = track_at(tc, cur_pos(t)) + 1; return 0;
        case 0x4001:
            if (!trk) return E_MISSING;
            c.ret = k.audio ? 1088 : 1089;
            return 0;
    }
    return E_UNSUPPORTED;
}

u32 do_set(Cmd& c, Dev& d) {
    if (c.fl & 0x400) {
        if (c.a != F_MS && c.a != F_MSF && c.a != F_TMSF) return E_BADFMT;
        d.fmt = c.a;
    }
    if (c.fl & 0x800) {
        bool on = !(c.fl & 0x4000);
        if (c.b != 2) cd.onl = on;
        if (c.b != 1) cd.onr = on;
        gain();
    }
    return 0;
}

u32 do_caps(Cmd& c) {
    if (!(c.fl & 0x100)) return E_MISSING;
    switch (c.a) {
        case 2: case 7: case 8: c.ret = 1; return 0;
        case 1: case 3: case 5: case 6: case 9: c.ret = 0; return 0;
        case 4: c.ret = 516; return 0;
    }
    return E_UNSUPPORTED;
}

u32 do_info(Cmd& c) {
    if (c.fl & 0x100) { c.str = "CD Audio"; return 0; }
    if (c.fl & 0x400) return E_NOIDENTITY;
    if (c.fl & 0x800) {
        auto tc = toc();
        if (tc.empty()) return E_NOTREADY;
        u32 s = 0;
        for (auto& k : tc) { u32 f = k.start + LEADIN; s += (f / 4500) << 16 | (f / 75 % 60) << 8 | f % 75; }
        if (tc.size() < 3) s += (tc[0].start + LEADIN) % 75 + (disc_end(tc) - tc[0].start);
        c.str = std::to_string(s);
        return 0;
    }
    return E_MISSING;
}

u32 command(u32 msg, Cmd& c) {
    u64 t = now_us();
    pump(t);
    if (c.id == ALL) {
        if (msg != 0x804 && msg != 0x808 && msg != 0x809 && msg != 0x855 && msg != 0x80D && msg != 0x811) return 279;
        std::vector<u32> ids;
        for (auto& [k, d] : devs) ids.push_back(k);
        mcif_all(msg);
        if (msg == 0x804) { halt(t); devs.clear(); }
        else for (u32 k : ids) { Cmd x = c; x.id = k; x.fl &= ~NOTIFY; command(msg, x); }
        if (c.fl & NOTIFY) post(c.cb, ALL, N_OK);
        return 0;
    }
    auto it = devs.find(c.id);
    if (it == devs.end()) return E_DEVID;
    Dev& d = it->second;
    u32 r = 0;
    switch (msg) {
        case 0x804: close_dev(c.id, t); break;
        case 0x806: return do_play(c, d, t);
        case 0x807: {
            u32 which = c.fl & (TO | 0x300);
            if (!which) return E_MISSING;
            if (which & (which - 1)) return E_FLAGS;
            auto tc = toc();
            if (tc.empty()) return E_NOTREADY;
            u32 p = which == 0x100 ? skip_data(tc, tc[0].start) : disc_end(tc);
            if (which == TO && !from_pos(d.fmt, tc, c.a, false, p)) return E_RANGE;
            halt(t);
            cd.pos = p;
            break;
        }
        case 0x808: halt(t); break;
        case 0x809:
            finish_notify(N_ABORTED);
            if (cd.mode == M_PLAY) { cd.mode = M_PAUSE; MixLock g(mix_mutex()); cd.v->stop(t); }
            break;
        case 0x855:
            if (cd.mode == M_PAUSE) {
                cd.mode = M_PLAY;
                { MixLock g(mix_mutex()); cd.v->start(cd.v->apos, t); }
                pump(t);
            }
            break;
        case 0x80A: r = do_info(c); break;
        case 0x80B: r = do_caps(c); break;
        case 0x80C: case 0x811: break;  // SPIN, BREAK
        case 0x80D: r = do_set(c, d); break;
        case 0x814: r = do_status(c, d, t); break;
        default: TRACE("mci: unsupported command 0x%x", msg); return E_UNSUPPORTED;
    }
    if (!r && (c.fl & NOTIFY)) { finish_notify(N_SUPERSEDED); post(c.cb, c.id, N_OK); }
    return r;
}

u32 send_command(u32 id, u32 msg, u32 fl, u32 p) {
    Cmd c;
    c.id = id; c.fl = fl;
    if (!gok(p)) p = 0;
    if (p) c.cb = r32(p);
    TRACE("mciSendCommand(%u, 0x%x, 0x%x)", id, msg, fl);
    auto need = [&] { return p != 0; };
    if (msg != 0x803 && msg != 0x810 && mcif_owns(id)) return mcif_command(id, msg, fl, p);
    switch (msg) {
        case 0x803: {
            if (!need()) return E_NULLPARM;
            if (u32 r; mcif_open_cmd(fl, p, r)) return r;
            std::string name = "cdaudio";
            if (fl & 0x2000) {
                u32 ty = r32(p + 8);
                if (fl & 0x1000 || !gok(ty)) { if ((ty & 0xFFFF) != 516) return E_NOTINSTALLED; }
                else { name = lc(gstr(ty)); if (!is_cd_name(name)) { logf("mci: unsupported device '%s'", name.c_str()); return E_DEVNAME; } }
            } else if (fl & 0x200) {
                name = lc(gstr(gok(r32(p + 12)) ? r32(p + 12) : 0));
                if (!is_cd_name(name)) { logf("mci: unsupported element '%s'", name.c_str()); return 281; }
            } else return 287;
            if ((fl & 0x400) && gok(r32(p + 16))) name = lc(gstr(r32(p + 16)));
            u32 nid;
            open_dev(name, nid);
            w32(p + 4, nid);
            if (fl & NOTIFY) post(c.cb, nid, N_OK);
            return 0;
        }
        case 0x810: {
            if (!need()) return E_NULLPARM;
            u32 out = r32(p + 4), n = r32(p + 8), ty = r32(p + 16);
            if (!gok(out)) return E_NULLPARM;
            u32 ty16 = ty & 0xFFFF;
            if (id != ALL && (ty16 == 520 || ty16 == 522 || ty16 == 523)) {
                if (fl & 0x100) w32(out, (fl & 0x200) ? mcif_count(ty16) : 1);
                else if (fl & 0xC00) gstrcpy(out, ty16 == 520 ? "avivideo" : ty16 == 522 ? "waveaudio" : "sequencer", n);
                else return E_MISSING;
                if (fl & NOTIFY) post(c.cb, id, N_OK);
                return 0;
            }
            bool match = id == ALL || (ty & 0xFFFF) == 516;
            if (fl & 0x100) w32(out, !match ? 0 : (fl & 0x200) ? u32(devs.size()) : 1);
            else if (fl & 0xC00) {
                if (!match) return E_RANGE;
                gstrcpy(out, (fl & 0x200) && !devs.empty() ? devs.begin()->second.name : "cdaudio", n);
            } else return E_MISSING;
            if (fl & NOTIFY) post(c.cb, id, N_OK);
            return 0;
        }
        case 0x804: case 0x808: case 0x809: case 0x855: case 0x80C: case 0x811: return command(msg, c);
        case 0x806:
            if (!need()) { if (fl & (FROM | TO)) return E_NULLPARM; return command(msg, c); }
            c.a = r32(p + 4); c.b = r32(p + 8);
            return command(msg, c);
        case 0x807:
            if (!need()) return E_NULLPARM;
            c.a = r32(p + 4);
            return command(msg, c);
        case 0x80D:
            if (!need()) return E_NULLPARM;
            c.a = r32(p + 4); c.b = r32(p + 8);
            return command(msg, c);
        case 0x80A: {
            if (!need() || !gok(r32(p + 4))) return E_NULLPARM;
            u32 r = command(msg, c);
            if (!r) gstrcpy(r32(p + 4), c.str, r32(p + 8));
            return r;
        }
        case 0x80B: case 0x814: {
            if (!need()) return E_NULLPARM;
            c.a = r32(p + 8);
            if (msg == 0x814) c.b = r32(p + 12);
            u32 r = command(msg, c);
            if (!r) w32(p + 4, c.ret);
            return r;
        }
    }
    return devs.count(id) ? E_UNSUPPORTED : E_DEVID;
}

// ---- string interface ----
std::vector<std::string> tokens(const char* s, bool keep = false) {
    std::vector<std::string> v;
    while (*s) {
        while (*s && isspace((u8)*s)) s++;
        if (!*s) break;
        std::string w;
        if (*s == '"') { s++; while (*s && *s != '"') w += *s++; if (*s) s++; }
        else while (*s && !isspace((u8)*s)) w += *s++;
        v.push_back(keep && v.size() == 1 ? w : lc(w));
    }
    return v;
}

bool parse_time(u32 fmt, const std::string& s, u32& out) {
    if (s.empty() || !isdigit((u8)s[0])) return false;
    // A bare integer is the raw packed value in every time format (Hercules passes TMSF this way).
    if (fmt == F_MS || s.find(':') == std::string::npos) { out = strtoul(s.c_str(), nullptr, 10); return true; }
    u32 f[4] = {};
    sscanf(s.c_str(), "%u:%u:%u:%u", &f[0], &f[1], &f[2], &f[3]);
    out = (f[0] & 0xFF) | (f[1] & 0xFF) << 8 | (f[2] & 0xFF) << 16 | (fmt == F_TMSF ? (f[3] & 0xFF) << 24 : 0);
    return true;
}
std::string fmt_time(u32 fmt, u32 v) {
    if (fmt == F_MS) return std::to_string(v);
    char b[32];
    if (fmt == F_TMSF) snprintf(b, sizeof b, "%02u:%02u:%02u:%02u", v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24);
    else snprintf(b, sizeof b, "%02u:%02u:%02u", v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF);
    return b;
}
const char* fmt_name(u32 f) { return f == F_MS ? "milliseconds" : f == F_MSF ? "msf" : "tmsf"; }
const char* tf(u32 v) { return v ? "true" : "false"; }

u32 send_string(const char* s, u32 cb, std::string& out) {
    TRACE("mciSendString(\"%s\")", s);
    auto tk = tokens(s);
    if (tk.empty()) return E_NOCMD;
    if (tk.size() < 2) return E_MISSINGARG;
    if (u32 r; !devs.count(find_dev(tk[1])) && mcif_string(tokens(s, true), cb, out, r)) return r;
    Cmd c;
    c.cb = cb;
    std::vector<std::string> w;
    for (size_t i = 2; i < tk.size(); i++) {
        if (tk[i] == "notify") c.fl |= NOTIFY;
        else if (tk[i] == "wait") c.fl |= WAIT;
        else w.push_back(tk[i]);
    }
    auto at = [&](size_t i) -> std::string { return i < w.size() ? w[i] : ""; };
    auto rest = [&] { std::string r; for (auto& x : w) r += (r.empty() ? "" : " ") + x; return r; };
    const std::string &verb = tk[0], &name = tk[1];

    if (verb == "open") {
        std::string type = name, alias = name;
        if (auto bang = name.find('!'); bang != std::string::npos) type = name.substr(0, bang);
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "type") type = at(++i);
            else if (w[i] == "alias") alias = at(++i);
        }
        if (!is_cd_name(type)) { logf("mci: unsupported device '%s'", type.c_str()); return E_DEVNAME; }
        u32 id;
        open_dev(alias, id);
        out = std::to_string(id);
        if (c.fl & NOTIFY) post(cb, id, N_OK);
        return 0;
    }
    if (verb == "sysinfo") {
        bool match = name == "all" || is_cd_name(name);
        if (at(0) == "quantity") out = !match ? "0" : at(1) == "open" ? std::to_string(devs.size()) : "1";
        else if (match) out = "cdaudio";
        else return E_DEVNAME;
        return 0;
    }
    c.id = find_dev(name);
    bool autoopen = false;
    if (!c.id) {
        if (!is_cd_name(name)) return E_DEVNAME;
        open_dev(name, c.id);
        autoopen = true;
    }
    u32 fmt = c.id == ALL ? u32(F_MSF) : devs[c.id].fmt;
    u32 r = 0;
    if (verb == "close") { if (autoopen) { devs.erase(c.id); return E_DEVNAME; } r = command(0x804, c); }
    else if (verb == "stop") r = command(0x808, c);
    else if (verb == "pause") r = command(0x809, c);
    else if (verb == "resume") r = command(0x855, c);
    else if (verb == "break") r = command(0x811, c);
    else if (verb == "play") {
        for (size_t i = 0; i < w.size() && !r; i++) {
            if (w[i] == "from") { c.fl |= FROM; if (!parse_time(fmt, at(++i), c.a)) r = E_BADINT; }
            else if (w[i] == "to") { c.fl |= TO; if (!parse_time(fmt, at(++i), c.b)) r = E_BADINT; }
            else if (w[i] != "repeat") r = E_KEYWORD;
        }
        if (!r) r = command(0x806, c);
    } else if (verb == "seek") {
        if (at(0) != "to") r = E_MISSING;
        else if (at(1) == "start") c.fl |= 0x100;
        else if (at(1) == "end") c.fl |= 0x200;
        else if (parse_time(fmt, at(1), c.a)) c.fl |= TO;
        else r = E_BADINT;
        if (!r) r = command(0x807, c);
    } else if (verb == "set") {
        for (size_t i = 0; i < w.size() && !r; i++) {
            if (w[i] == "time" && at(i + 1) == "format") {
                std::string f = at(i += 2);
                c.fl |= 0x400;
                if (f == "milliseconds" || f == "ms") c.a = F_MS;
                else if (f == "msf") c.a = F_MSF;
                else if (f == "tmsf") c.a = F_TMSF;
                else r = E_BADFMT;
            } else if (w[i] == "door") { c.fl |= at(++i) == "open" ? 0x100 : 0x200; }
            else if (w[i] == "audio") {
                c.fl |= 0x800;
                std::string ch = at(++i);
                if (ch == "all") ch = at(++i);
                else if (ch == "left") { c.b = 1; ch = at(++i); }
                else if (ch == "right") { c.b = 2; ch = at(++i); }
                c.fl |= ch == "off" ? 0x4000 : 0x2000;
            } else r = E_KEYWORD;
        }
        if (!r) r = command(0x80D, c);
    } else if (verb == "status") {
        c.fl |= 0x100;
        std::string item;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "track" && isdigit((u8)at(i + 1)[0])) { c.fl |= TRACK; c.b = atoi(at(++i).c_str()); }
            else if (w[i] == "start") c.fl |= 0x200;
            else item += (item.empty() ? "" : " ") + w[i];
        }
        static const std::map<std::string, u32> items = {{"length", 1}, {"position", 2}, {"number of tracks", 3}, {"mode", 4},
            {"media present", 5}, {"time format", 6}, {"ready", 7}, {"current track", 8}, {"type", 0x4001}};
        auto it = items.find(item);
        if (it == items.end()) r = item.empty() ? E_MISSING : E_KEYWORD;
        else {
            c.a = it->second;
            r = command(0x814, c);
            if (!r) switch (c.a) {
                case 1: out = fmt_time(fmt == F_TMSF ? u32(F_MSF) : fmt, c.ret); break;
                case 2: out = fmt_time(fmt, c.ret); break;
                case 4: out = c.ret == M_PLAY ? "playing" : c.ret == M_PAUSE ? "paused" : c.ret == M_STOP ? "stopped" : "open"; break;
                case 5: case 7: out = tf(c.ret); break;
                case 6: out = fmt_name(c.ret); break;
                case 0x4001: out = c.ret == 1088 ? "audio" : "other"; break;
                default: out = std::to_string(c.ret);
            }
        }
    } else if (verb == "capability") {
        static const std::map<std::string, u32> items = {{"can record", 1}, {"has audio", 2}, {"has video", 3}, {"device type", 4},
            {"uses files", 5}, {"compound device", 6}, {"can eject", 7}, {"can play", 8}, {"can save", 9}};
        auto it = items.find(rest());
        if (it == items.end()) r = E_KEYWORD;
        else {
            c.fl |= 0x100; c.a = it->second;
            r = command(0x80B, c);
            if (!r) out = c.a == 4 ? "cdaudio" : tf(c.ret);
        }
    } else if (verb == "info") {
        std::string q = rest();
        c.fl |= q == "product" ? 0x100 : q == "upc" ? 0x400 : q == "identity" ? 0x800 : 0;
        r = command(0x80A, c);
        out = c.str;
    } else r = E_COMMAND;
    if (autoopen && (r || verb != "play")) devs.erase(c.id);
    return r;
}

}  // namespace

void aud::mci_tick(u64 t) { pump(t); }

API("winmm.dll", mciSendCommandA, 4) { return send_command(a[0], a[1], a[2], a[3]); }
API("winmm.dll", mciSendStringA, 4) {
    // The command and the reply may share one buffer (Hercules does this).
    std::string cmd = gok(a[0]) ? gstr(a[0]) : "";
    if (gok(a[1]) && a[2]) w8(a[1], 0);
    if (!gok(a[0])) return E_NOCMD;
    std::string out;
    u32 r = send_string(cmd.c_str(), a[3], out);
    if (!r && gok(a[1]) && a[2]) gstrcpy(a[1], out, a[2]);
    return r;
}
API("winmm.dll", mciExecute, 1) { std::string out; return gok(a[0]) && !send_string(gstr(a[0]), 0, out); }
API("winmm.dll", mciGetDeviceIDA, 1) { return find_dev(lc(gstr(a[0]))); }
API("winmm.dll", mciGetErrorStringA, 3) {
    if (!gok(a[1]) || !a[2]) return 0;
    const char* s;
    switch (a[0] & 0xFFFF) {
        case 0: s = "The specified command was carried out."; break;
        case E_DEVID: s = "Invalid MCI device ID."; break;
        case E_DEVNAME: case E_NOTINSTALLED: case 281: s = "The specified device is not open or is not recognized by MCI."; break;
        case E_NOTREADY: s = "The device is not ready."; break;
        case E_RANGE: s = "The specified parameter is out of range for the specified command."; break;
        case E_UNSUPPORTED: case E_COMMAND: s = "The driver cannot recognize the specified command."; break;
        case 275: s = "Cannot find the specified file."; break;
        case 296: s = "Cannot play back the specified file."; break;
        case 289: s = "The specified alias is already used in this application."; break;
        case E_BADFMT: s = "The specified value for the time format is invalid."; break;
        default: s = "A problem occurred in initializing MCI."; break;
    }
    gstrcpy(a[1], s, a[2]);
    return 1;
}
API("winmm.dll", mciSetYieldProc, 3) { return 1; }

// ---- aux ----
API("winmm.dll", auxGetNumDevs, 0) { return 1; }
API("winmm.dll", auxGetDevCapsA, 3) {
    if (a[0] != 0) return MM_BADDEVICEID;
    if (!gok(a[1])) return MM_INVALPARAM;
    u8 c[48] = {1, 0, 0x24, 0, 0, 4};
    strcpy((char*)c + 8, "CD Audio");
    c[40] = 1;  // AUXCAPS_CDAUDIO
    c[44] = 3;  // volume + LR volume
    memcpy(MEM + a[1], c, std::min<u32>(a[2], 48));
    return 0;
}
API("winmm.dll", auxGetVolume, 2) {
    if (a[0] != 0) return MM_BADDEVICEID;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], auxvol);
    return 0;
}
API("winmm.dll", auxSetVolume, 2) {
    if (a[0] != 0) return MM_BADDEVICEID;
    auxvol = a[1];
    bus_gain(BUS_CD, mm_gain(auxvol), mm_gain(auxvol >> 16));
    return 0;
}
API("winmm.dll", auxOutMessage, 4) { return a[0] ? MM_BADDEVICEID : MM_NOTSUPPORTED; }

API("winmm.dll", DefDriverProc, 5) {
    switch (a[2]) { case 1: case 2: case 3: case 5: case 6: case 9: case 10: return 1; }  // LOAD..REMOVE, CONFIGURE
    return 0;
}

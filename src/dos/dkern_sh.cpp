// Small COMMAND.COM-style batch interpreter for dosrun and .BAT files.
#include "dkern.h"

namespace dos {

std::vector<std::pair<std::string, std::string>> env;
static int errlvl;
static bool echo_on, quit_all;

int shell_errorlevel() { return errlvl; }
std::string env_get(const std::string& k) { std::string u = upper(k); for (auto& [a, b] : env) if (a == u) return b; return ""; }
void env_set(const std::string& k, const std::string& v) {
    std::string u = upper(k);
    for (size_t i = 0; i < env.size(); i++) if (env[i].first == u) { if (v.empty()) env.erase(env.begin() + i); else env[i].second = v; return; }
    if (!v.empty()) env.push_back({u, v});
}
std::string env_block() { std::string s; for (auto& [a, b] : env) { s += a + "=" + b; s.push_back(0); } return s; }

struct Batch { std::vector<std::string> lines, args; size_t pc = 0; bool stop = false; int depth = 0; };
static Batch* cur_b;

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == s.npos ? "" : s.substr(a, b - a + 1);
}
static std::string word(std::string& s) {
    s = trim(s);
    size_t i = 0; bool q = false;
    while (i < s.size() && (q || !strchr(" \t,;=", s[i]))) { if (s[i] == '"') q = !q; i++; }
    std::string w = s.substr(0, i);
    s = trim(s.substr(i));
    while (!s.empty() && strchr(",;=", s[0])) s = trim(s.substr(1));
    return w;
}
static std::string unq(std::string s) { s.erase(std::remove(s.begin(), s.end(), '"'), s.end()); return s; }
static std::vector<std::string> words(std::string s, bool sw = false) {
    std::vector<std::string> v;
    for (std::string w; !(w = word(s)).empty();) {
        if (!sw && w[0] == '/') continue;
        size_t k = w.find('/');
        if (!sw && k != w.npos && k > 0 && w.find('\\') != w.npos) w = w.substr(0, k);
        v.push_back(unq(w));
    }
    return v;
}
static bool wild(const std::string& s) { return s.find_first_of("*?") != s.npos; }
static bool exists(const std::string& f) {
    DPath p; DEntry e;
    std::string u = upper(f);
    if (u.ends_with("\\NUL") || u.ends_with("/NUL")) { return canon(f.substr(0, f.size() - 3), p) && !fs_stat(p, e) && (e.attr & DA_DIR); }
    if (!canon(f, p)) return false;
    if (wild(p.p)) return !find_all(p, 0).empty();
    if (!f.empty() && (f.back() == '\\' || f.back() == '/')) return !fs_stat(p, e) && (e.attr & DA_DIR);
    return !fs_stat(p, e) && !(e.attr & DA_DIR);
}
static std::vector<DPath> expand(const std::string& f) {
    std::vector<DPath> v; DPath p; DEntry e;
    if (!canon(f, p)) return v;
    if (!wild(p.p) && !fs_stat(p, e) && (e.attr & DA_DIR)) p.p = join(p.p, "*.*");
    if (!wild(p.p)) { if (!fs_stat(p, e)) v.push_back(p); return v; }
    for (auto& x : find_all(p, 0)) v.push_back({p.d, join(dir_of(p.p), x.name)});
    return v;
}
static std::string subst(const std::string& name, const std::string& pat) {
    if (!wild(pat)) return pat;
    std::string a = to_fcb(name), b = to_fcb(pat);
    for (int i = 0; i < 11; i++) if (b[i] == '?') b[i] = a[i];
    return from_fcb(b);
}

static std::string* redir;
static void say(const std::string& s) { if (redir) *redir += s; else con_puts(s); }

static std::string vars(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '%' || i + 1 >= s.size()) { o += s[i]; continue; }
        char c = s[i + 1];
        if (c == '%') { o += '%'; i++; continue; }
        if (isdigit((u8)c) && cur_b) { size_t k = c - '0'; if (k < cur_b->args.size()) o += cur_b->args[k]; i++; continue; }
        size_t e = s.find('%', i + 1);
        if (e == s.npos) { if (!cur_b) o += '%'; continue; }
        o += env_get(s.substr(i + 1, e - i - 1)); i = e;
    }
    return o;
}

static std::string locate(const std::string& cmd) {
    auto tryit = [&](const std::string& base) -> std::string {
        DPath p; DEntry e;
        if (!canon(base, p) || p.p.empty()) return "";
        if (base_of(p.p).find('.') != std::string::npos) return !fs_stat(p, e) && !(e.attr & DA_DIR) ? p.full() : "";
        for (const char* x : {".COM", ".EXE", ".BAT"}) { DPath q{p.d, p.p + x}; if (!fs_stat(q, e) && !(e.attr & DA_DIR)) return q.full(); }
        return "";
    };
    std::string r = tryit(cmd);
    if (!r.empty() || cmd.find_first_of("\\/:") != cmd.npos) return r;
    for (auto& d : split_str(env_get("PATH"), ';')) if (!d.empty() && !(r = tryit(d + "\\" + cmd)).empty()) return r;
    return "";
}

static void exec_line(std::string l);
static void run_batch(Batch b) {
    if (b.depth > 16) { logf("dos: batch nesting too deep"); return; }
    Batch* prev = cur_b; cur_b = &b;
    while (b.pc < b.lines.size() && !b.stop && !quit_all) exec_line(b.lines[b.pc++]);
    cur_b = prev;
}
static std::vector<std::string> read_lines(const std::string& f) {
    std::vector<u8> d; dos_load(f, d);
    std::string s(d.begin(), d.end());
    s = s.substr(0, s.find('\x1a'));
    return split_str(s, '\n');
}

static void do_copy(std::string rest, bool move) {
    std::string clean; 
    for (size_t i = 0; i < rest.size(); i++) { if (rest[i] == '/' && i + 1 < rest.size() && strchr("abvyABVY-", rest[i + 1]) && (i + 2 >= rest.size() || rest[i + 2] == ' ')) { i++; continue; } clean += rest[i]; }
    auto w = words(clean);
    if (w.empty()) return;
    std::string src = w[0]; size_t k = 1;
    while (k < w.size() && (src.back() == '+' || w[k][0] == '+')) src += w[k++];
    std::string dst = k < w.size() ? w[k] : ".";
    DPath d; DEntry e;
    if (!canon(dst, d)) { say("Invalid path\n"); return; }
    bool todir = !fs_stat(d, e) && (e.attr & DA_DIR);
    auto parts = split_str(src, '+');
    bool concat = parts.size() > 1 || (!todir && !wild(d.p) && wild(src));
    std::vector<u8> acc;
    int n = 0;
    for (auto& part : parts) for (auto& f : expand(part)) {
        DPath t = todir ? DPath{d.d, join(d.p, base_of(f.p))} : DPath{d.d, join(dir_of(d.p), subst(base_of(f.p), base_of(d.p)))};
        if (move) { if (!fs_rename(f, t)) n++; continue; }
        std::vector<u8> b; if (!fs_load(f, b)) continue;
        if (concat) { acc.insert(acc.end(), b.begin(), b.end()); n++; }
        else if (t.full() != f.full() && fs_save(t, b)) n++;
    }
    if (concat && n) { fs_save(d, acc); n = 1; }
    if (!n) say("File not found\n");
    KTRACE("copy %s: %d files", rest.c_str(), n);
}

static void command(std::string l);

static void do_if(std::string s) {
    std::string save = s, w = upper(word(s));
    bool neg = false;
    if (w == "NOT") { neg = true; save = s; w = upper(word(s)); }
    bool r;
    if (w == "ERRORLEVEL") {
        bool eq = false;
        if (save.size() && trim(save.substr(10)).starts_with("=")) eq = true;
        int n = atoi(word(s).c_str());
        r = eq ? errlvl == n : errlvl >= n;
    } else if (w == "EXIST") r = exists(unq(word(s)));
    else {
        s = save;
        size_t k = s.find("==");
        if (k == s.npos) { say("Syntax error\n"); return; }
        std::string a = trim(s.substr(0, k));
        s = trim(s.substr(k + 2));
        size_t i = 0; bool q = false;
        while (i < s.size() && (q || (s[i] != ' ' && s[i] != '\t'))) { if (s[i] == '"') q = !q; i++; }
        r = a == s.substr(0, i); s = s.substr(i);
    }
    if (r != neg) command(trim(s));
}

static void command(std::string l) {
    l = trim(l);
    while (!l.empty() && (l[0] == '@' || l[0] == ' ')) l.erase(0, 1);
    if (l.empty() || l[0] == ':' || l[0] == '[') return;
    // command word
    size_t i = 0;
    while (i < l.size() && !strchr(" \t,;=/+", l[i])) {
        if ((l[i] == '.' || l[i] == '\\') && i) { std::string h = upper(l.substr(0, i)); if (h == "CD" || h == "ECHO" || h == "CHDIR" || h == "MD" || h == "DIR") break; }
        i++;
    }
    std::string raw = l.substr(0, i), c = upper(raw), rest = trim(l.substr(i));
    if (c == "REM") return;
    if (c == "ECHO") {
        if (i < l.size() && strchr(".:/\\", l[i])) { say(l.substr(i + 1) + "\n"); return; }
        std::string u = upper(rest);
        if (u == "OFF") echo_on = false; else if (u == "ON") echo_on = true;
        else if (rest.empty()) say(echo_on ? "ECHO is on\n" : "ECHO is off\n");
        else say(l.substr(i + 1) + "\n");
        return;
    }
    if (!rest.empty() && strchr(",;=", rest[0]) && c != "SET") rest = trim(rest.substr(1));
    if (c.size() == 2 && c[1] == ':') { int d = c[0] - 'A'; if (drive_get(d)) cur_drive = d; else logf("dos: no drive %s", c.c_str()); return; }
    if (c == "CD" || c == "CHDIR") {
        if (rest.empty()) { say(DPath{cur_drive, drive_cwd(cur_drive)}.full() + "\n"); return; }
        DPath p;
        if (!canon(unq(rest), p) || !drive_chdir(p.d, "\\" + p.p)) { say("Invalid directory\n"); logf("dos: cd %s failed", rest.c_str()); }
        return;
    }
    if (c == "MD" || c == "MKDIR") { DPath p; if (canon(rest, p)) fs_mkdir(p); return; }
    if (c == "RD" || c == "RMDIR") { DPath p; if (canon(rest, p)) fs_rmdir(p); return; }
    if (c == "DEL" || c == "ERASE") { for (auto& w : words(rest)) for (auto& f : expand(w)) fs_remove(f); return; }
    if (c == "COPY" || c == "XCOPY") { do_copy(rest, false); return; }
    if (c == "MOVE") { do_copy(rest, true); return; }
    if (c == "REN" || c == "RENAME") {
        auto w = words(rest);
        if (w.size() == 2) for (auto& f : expand(w[0])) fs_rename(f, {f.d, join(dir_of(f.p), upper(subst(base_of(f.p), w[1])))});
        return;
    }
    if (c == "TYPE") { std::vector<u8> b; if (dos_load(rest, b)) say(std::string(b.begin(), b.end())); else say("File not found\n"); return; }
    if (c == "DIR") { for (auto& f : expand(rest.empty() ? "*.*" : rest)) say(base_of(f.p) + "\n"); return; }
    if (c == "SET") {
        if (rest.empty()) { for (auto& [a, b] : env) say(a + "=" + b + "\n"); return; }
        size_t k = rest.find('=');
        if (k != rest.npos) env_set(trim(rest.substr(0, k)), rest.substr(k + 1));
        return;
    }
    if (c == "PATH") { env_set("PATH", rest); return; }
    if (c == "PROMPT") { env_set("PROMPT", rest); return; }
    if (c == "CLS") { con_cls(); return; }
    if (c == "VER") { say("MS-DOS Version 5.00\n"); return; }
    if (c == "PAUSE") { say("Press any key to continue . . .\n"); con_in(true); return; }
    if (c == "IF") { do_if(rest); return; }
    if (c == "GOTO") {
        if (!cur_b) return;
        std::string t = upper(word(rest)); if (!t.empty() && t[0] == ':') t.erase(0, 1);
        for (size_t k = 0; k < cur_b->lines.size(); k++) {
            std::string x = trim(cur_b->lines[k]);
            if (x.size() > 1 && x[0] == ':') { x = x.substr(1); if (upper(word(x)).substr(0, 8) == t.substr(0, 8)) { cur_b->pc = k + 1; return; } }
        }
        if (t != "EOF") logf("dos: label %s not found", t.c_str());
        cur_b->stop = true; return;
    }
    if (c == "SHIFT") { if (cur_b && !cur_b->args.empty()) cur_b->args.erase(cur_b->args.begin()); return; }
    if (c == "EXIT") { if (cur_b && cur_b->depth) cur_b->stop = true; else quit_all = true; return; }
    if (c == "LH" || c == "LOADHIGH" || c == "LOADFIX") { command(rest); return; }
    if (c == "CHOICE") {
        std::string keys = "YN"; int def = -1, tmo = 0;
        std::string u = upper(rest);
        size_t k = u.find("/C");
        if (k != u.npos) { k += 2; if (k < u.size() && u[k] == ':') k++; size_t e = u.find_first_of(" /", k); keys = u.substr(k, e - k); }
        k = u.find("/T");
        if (k != u.npos) { k += 2; if (k < u.size() && u[k] == ':') k++; if (k < u.size()) { size_t p = keys.find(u[k]); if (p != keys.npos) { def = p; size_t cm = u.find(',', k); tmo = cm == u.npos ? 0 : atoi(u.c_str() + cm + 1); } } }
        say(rest + " [" + keys + "]?");
        u64 end = emu_ns() + u64(tmo) * 1000000000ull;
        for (;;) {
            if (def >= 0 && emu_ns() >= end) { errlvl = def + 1; break; }
            int ch = con_in(def < 0);
            if (ch < 0) { emu_wait([&] { return con_avail() || emu_ns() >= end; }); continue; }
            size_t p = keys.find(char(toupper(ch)));
            if (p != keys.npos) { errlvl = p + 1; break; }
        }
        say("\n"); return;
    }
    if (c == "CALL") {
        std::string r2 = rest, w = word(r2);
        std::string f = locate(unq(w));
        if (f.ends_with(".BAT")) { Batch b; b.lines = read_lines(f); b.args = words(r2, true); b.args.insert(b.args.begin(), w); b.depth = cur_b ? cur_b->depth + 1 : 1; run_batch(b); }
        else command(rest);
        return;
    }
    if (c == "BREAK" || c == "VERIFY" || c == "CTTY" || c == "MODE" || c == "KEYB" || c == "ATTRIB" || c == "DATE" || c == "TIME") return;
    std::string f = locate(unq(raw));
    if (f.empty()) {
        if (c == "MOUNT" || c == "IMGMOUNT" || c == "CONFIG" || c == "MIXER" || c == "BOOT" || c == "CYCLES") {
            if (c == "CYCLES") mach_set_cycles(rest);
            KTRACE("dos: ignoring %s", l.c_str()); return;
        }
        say("Bad command or file name\n"); logf("dos: command not found: %s", raw.c_str());
        return;
    }
    if (f.ends_with(".BAT")) {
        Batch b; b.lines = read_lines(f); b.args = words(rest, true); b.args.insert(b.args.begin(), raw);
        if (cur_b && cur_b->depth) { cur_b->lines = b.lines; cur_b->args = b.args; cur_b->pc = 0; }
        else { b.depth = 1; run_batch(b); }
        return;
    }
    int r = k_exec(f, rest);
    errlvl = r < 0 ? 1 : r;
}

static void exec_line(std::string l) {
    l = trim(vars(trim(l)));
    if (l.empty()) return;
    std::string u = upper(l);
    size_t k = l.find('>');
    if (k != l.npos && !u.starts_with("REM") && l[0] != ':') {
        bool app = k + 1 < l.size() && l[k + 1] == '>';
        std::string tgt = trim(l.substr(k + (app ? 2 : 1)));
        tgt = word(tgt);
        std::string buf; std::string* prev = redir; redir = &buf;
        command(l.substr(0, k));
        redir = prev;
        DPath p;
        if (upper(tgt) != "NUL" && canon(tgt, p)) {
            std::string o; for (char ch : buf) { if (ch == '\n') o += '\r'; o += ch; }
            fs_save(p, std::vector<u8>(o.begin(), o.end()), app);
        }
        return;
    }
    command(l);
}

void shell_line(const std::string& l) { Batch* p = cur_b; bool q = quit_all; cur_b = nullptr; exec_line(l); cur_b = p; quit_all = q; }
void shell_run(const std::vector<std::string>& lines) { Batch b; b.lines = lines; run_batch(b); }

}  // namespace dos

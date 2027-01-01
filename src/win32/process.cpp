#include "games.h"
// CreateProcess / WinExec: launcher -> game handoff inside the same host process.
#include "k32.h"
#define K(n, c) KAPI("kernel32.dll", n, c)

void k_reset_state();
bool k_run_helper(const std::string& path, const std::string& cmd, const std::string& dir, u32& code);  // helper.cpp
void k_helper_exit(u32 code);
extern std::vector<Thread*> g_kthreads;  // guest threads made by CreateThread
extern Thread* g_kmain;

struct Child { std::string exe, cmd, dir; u32 h, pid; int polls = 0; };
static std::vector<Child> children;
static u32 next_pid = 0x50;
static u32 main_ret;

u32 k_find_process(u32 pid) { for (auto& c : children) if (c.pid == pid) return c.h; return 0; }
static Child* pending() {
    for (auto it = children.rbegin(); it != children.rend(); ++it) { u32 c; if (!k_process_exited(it->h, c)) return &*it; }
    return nullptr;
}
static bool is_pe(const std::string& p) {
    VFile* f = vfs_open(p); if (!f) return false;
    u8 h[64] = {}; u32 sig = 0, o; vfs_read(f, h, 64); memcpy(&o, h + 60, 4);
    if (h[0] == 'M' && h[1] == 'Z') { vfs_seek(f, o, 0); vfs_read(f, &sig, 4); }
    vfs_close(f); return sig == 0x4550;
}
static std::string locate(std::string n, const std::string& dir) {
    n = trim(n);
    if (n.size() > 1 && n[0] == '"') n = n.substr(1, n.find('"', 1) - 1);
    if (n.empty()) return "";
    VEntry e;
    std::string base = n.substr(n.find_last_of("\\/:") + 1);
    bool ext = base.find('.') != base.npos;
    std::vector<std::string> c{n}; if (!ext) c.insert(c.begin(), n + ".exe");
    for (auto& x : c) {
        if (!dir.empty() && x.find(':') == x.npos && vfs_stat(dir + "\\" + x, e) && !e.dir) return vfs_full(dir + "\\" + x);
        if (vfs_stat(x, e) && !e.dir) return vfs_full(x);
        std::string s = k_search_path(x); if (!s.empty()) return s;
    }
    return "";
}
// Split a command line into executable and the remainder.
static bool split_cmd(const std::string& cmd0, const std::string& dir, std::string& exe, std::string& rest) {
    std::string cmd = trim(cmd0);
    if (cmd.empty()) return false;
    if (cmd[0] == '"') {
        size_t e = cmd.find('"', 1); exe = locate(cmd.substr(1, e - 1), dir);
        rest = e == cmd.npos ? "" : trim(cmd.substr(e + 1)); return !exe.empty();
    }
    for (size_t i = 0; i <= cmd.size(); i++) if (i == cmd.size() || cmd[i] == ' ') {
        exe = locate(cmd.substr(0, i), dir);
        if (!exe.empty()) { rest = trim(cmd.substr(i)); return true; }
    }
    return false;
}

static void arm_main_return() {
    if (!main_ret) main_ret = api_thunk("<main return>", 0, [](const Args& a) -> u32 { k_exit_process(a.c->r[EAX]); return 0; });
    Thread* t = g_kmain ? g_kmain : threads[0];
    u32 slot = t->gstack + t->gstack_size - 68;
    if (r32(slot) == g_ret_thunk) w32(slot, main_ret);
}

u32 k_spawn(const std::string& exe, const std::string& cmdline, const std::string& dir, u32* pid, u32* th, u32* tid) {
    std::string path = locate(exe, dir);
    logf("spawn '%s' cmd '%s' dir '%s' -> %s", exe.c_str(), cmdline.c_str(), dir.c_str(), path.empty() ? "(not found)" : path.c_str());
    std::string base = lower(exe.substr(exe.find_last_of("\\/") + 1));
    if (base.find('.') == base.npos) base += ".exe";
    static const std::set<std::string> sys = {"notepad.exe", "write.exe", "wordpad.exe", "iexplore.exe", "explorer.exe", "winhelp.exe", "winhlp32.exe",
        "hh.exe", "rundll32.exe", "rundll.exe", "command.com", "control.exe", "regedit.exe", "calc.exe", "mplayer.exe", "mplayer2.exe", "dxdiag.exe"};
    bool helper = sys.count(base) || base.find("uninst") != base.npos || base.find("unwise") != base.npos || base.find("unins") == 0;
    if (path.empty() && !helper) return k_err(2);
    if (!helper && !is_pe(path)) return k_err(11);
    u32 id = next_pid += 4, h = k_new_process_obj(id);
    if (helper) k_process_done(h, 0);
    else {
        std::string cmd = cmdline.empty() ? "\"" + path + "\"" : cmdline;
        std::string d = dir.empty() ? vfs_cwd() : vfs_full(dir);
        children.push_back({path, cmd, d, h_new(h_get(h)), id});
        u32 code;
        if (k_run_helper(path, cmd, d, code)) k_process_done(h, code);
        else arm_main_return();
    }
    if (pid) *pid = id;
    if (th) *th = h_new(h_get(h));
    if (tid) *tid = id + 0x1000;
    return h;
}
bool k_spawn_cmd(const std::string& cmd, const std::string& dir) {
    std::string exe, rest;
    if (!split_cmd(cmd, dir, exe, rest)) {
        std::string c = trim(cmd); exe = c.substr(0, c.find(' '));
    }
    u32 h = k_spawn(exe, trim(cmd), dir);
    if (h) h_close(h);
    return h;
}

bool k_chain_wait(u32 h) {
    for (auto& c : children) { u32 code; if (h_get(c.h) == h_get(h) && !k_process_exited(c.h, code)) return true; }
    return false;
}
// A launcher that spins on GetExitCodeProcess is waiting for the child too.
void k_chain_poll(u32 h) {
    for (auto& c : children) { u32 code; if (h_get(c.h) == h_get(h) && !k_process_exited(c.h, code) && ++c.polls > 200) k_chain_exec(); }
}

void k_chain_exec() {
    Child* p = pending(); if (!p) return;
    Child c = *p; children.clear();
    logf("chain launch: %s [%s]", c.exe.c_str(), c.cmd.c_str());
    for (auto* t : g_kthreads) if (t != cur) { t->done = true; t->exit_code = 0; }
    g_kthreads.clear();
    Thread* old = g_kmain ? g_kmain : threads[0];
    if (old != cur) { old->done = true; old->exit_code = 0; }
    mod_unload_all();
    k_reset_state();
    cfg.exe = c.exe;
    g_kmain = thread_new([c] {
        VEntry e;
        vfs_chdir(vfs_stat(c.dir, e) && e.dir ? c.dir : c.exe.substr(0, c.exe.rfind('\\') + 1));
        k_set_cmdline(c.exe, c.cmd);
        Module* m = mod_load(c.exe, true);
        if (!m) fatal("cannot load %s", c.exe.c_str());
        Cpu* cpu = &cur->cpu;
        cpu->r[ESP] -= 4; w32(cpu->r[ESP], main_ret);
        cpu->eip = m->entry;
        run_guest(0);
    }, 4 << 20);
    thread_exit(0);
}
void k_exit_process(u32 code) { k_helper_exit(code); if (g_api_redirect) return; k_chain_exec(); quit(code); }
void k_process_init() { g_kmain = cur; }

static u32 create_process(const Args& a, const std::string& app, const std::string& cmd, const std::string& dir) {
    std::string exe = app, rest;
    if (exe.empty() && !split_cmd(cmd, dir, exe, rest)) { std::string c = trim(cmd); exe = c.substr(0, c.find(' ')); }
    u32 pid = 0, th = 0, tid = 0, h = k_spawn(exe, cmd, dir, &pid, &th, &tid);
    if (!h) return 0;
    u32 pi = a[9];
    if (pi) { w32(pi, h); w32(pi + 4, th); w32(pi + 8, pid); w32(pi + 12, tid); }
    return 1;
}
K(CreateProcessA, 10) { return create_process(a, gstr(a[0]), gstr(a[1]), gstr(a[7])); }
K(CreateProcessW, 10) { return create_process(a, wtoa(a[0]), wtoa(a[1]), wtoa(a[7])); }
K(WinExec, 2) { if (g_game.num_opt("kidsafe", 0)) { logf("WinExec %s ignored (kidsafe)", gstr(a[0])); return 2; } return k_spawn_cmd(gstr(a[0])) ? 33 : (cur->last_error == 11 ? 11 : 2); }
K(LoadModule, 2) {
    std::string cmd = gstr(a[0]);
    if (a[1] && k_valid(r32(a[1] + 4))) { u32 t = r32(a[1] + 4); cmd += " " + trim(std::string(gstr(t + 1), r8(t))); }
    return k_spawn(gstr(a[0]), cmd, "") ? 33 : 2;
}

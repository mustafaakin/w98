// Synchronous in-process execution of batch helper executables (e.g. Worms' landgen.exe).
// A child that only uses kernel32 and starts no threads or processes has no UI and no reason to
// outlive its parent. Such executables usually lack relocations, so the parent's image is set
// aside, the child runs to completion at the same address, and the parent is put back.
#include "k32.h"
#include <unordered_set>

namespace {
Thread* running;
u32 stop_thunk, exit_code;
u32 cmd_a, cmd_w, std_h[3], filter;
std::unordered_set<u32> heap, vmem, files, tls;

ApiFn real(const char* n) { return k_table()[n]; }
#define FWD(n) real(n)(a)

u32 finish(u32 code) {
    exit_code = code;
    cur->cpu.eip = stop_thunk;
    g_api_redirect = true;
    return code;
}
u32 track(u32 h) { if (h != 0xffffffff && h) files.insert(h); return h; }

struct Wrap { const char* name; int n; ApiFn fn; };
const Wrap wraps[] = {
    {"ExitProcess", 1, [](const Args& a) { return finish(a[0]); }},
    {"ExitThread", 1, [](const Args& a) { return finish(a[0]); }},
    {"FatalExit", 1, [](const Args& a) { return finish(a[0]); }},
    {"FatalAppExitA", 2, [](const Args& a) { logf("helper FatalAppExit: %s", gstr(a[1])); return finish(255); }},
    {"TerminateProcess", 2, [](const Args& a) { return a[0] == 0xffffffff ? finish(a[1]) : FWD("TerminateProcess"); }},
    {"GetCommandLineA", 0, [](const Args&) { return cmd_a; }},
    {"GetCommandLineW", 0, [](const Args&) { return cmd_w; }},
    {"GetStdHandle", 1, [](const Args& a) { int i = -10 - a.i(0); return i >= 0 && i < 3 ? std_h[i] : 0x18u; }},
    {"SetStdHandle", 2, [](const Args& a) -> u32 { int i = -10 - a.i(0); if (i >= 0 && i < 3) std_h[i] = a[1]; return 1; }},
    {"SetUnhandledExceptionFilter", 1, [](const Args& a) { u32 o = filter; filter = a[0]; return o; }},
    {"UnhandledExceptionFilter", 1, [](const Args& a) -> u32 { u32 r = filter && a[0] ? guest_call(filter, {a[0]}) : 0; return r ? r : 1; }},
    {"HeapAlloc", 3, [](const Args& a) { u32 p = galloc(a[2]); if (p) heap.insert(p); return p; }},
    {"HeapFree", 3, [](const Args& a) -> u32 { if (heap.erase(a[2])) gfree(a[2]); return 1; }},
    {"HeapReAlloc", 4, [](const Args& a) {
        u32 o = a[2], p = FWD("HeapReAlloc");
        if (p && heap.erase(o)) heap.insert(p);
        return p;
    }},
    {"VirtualAlloc", 4, [](const Args& a) {
        u32 b, s; bool had = a[0] && vm_query(a[0], b, s);
        u32 p = FWD("VirtualAlloc");
        if (p && !had && vm_query(p, b, s)) vmem.insert(b);
        return p;
    }},
    {"VirtualFree", 3, [](const Args& a) { if (a[2] & 0x8000) vmem.erase(a[0]); return FWD("VirtualFree"); }},
    {"CreateFileA", 7, [](const Args& a) { return track(FWD("CreateFileA")); }},
    {"CreateFileW", 7, [](const Args& a) { return track(FWD("CreateFileW")); }},
    {"FindFirstFileA", 2, [](const Args& a) { return track(FWD("FindFirstFileA")); }},
    {"CloseHandle", 1, [](const Args& a) { files.erase(a[0]); return FWD("CloseHandle"); }},
    {"FindClose", 1, [](const Args& a) { files.erase(a[0]); return FWD("FindClose"); }},
    {"TlsAlloc", 0, [](const Args& a) { u32 i = FWD("TlsAlloc"); if (i < 128) tls.insert(i); return i; }},
    {"TlsFree", 1, [](const Args& a) { tls.erase(a[0]); return FWD("TlsFree"); }},
    {"GetProcAddress", 2, nullptr},
};

u32 wrap_import(const std::string& n) {
    static std::map<std::string, u32> made;
    if (auto it = made.find(n); it != made.end()) return it->second;
    for (auto& w : wraps) if (n == w.name) {
        ApiFn fn = w.fn;
        if (!fn) fn = [](const Args& a) -> u32 {
            u32 r = FWD("GetProcAddress");
            Module* m = mod_at(a[0]);
            return r && a[1] >= 0x10000 && m && m->name == "kernel32.dll" ? wrap_import(gstr(a[1])) : r;
        };
        return made[n] = api_thunk(w.name, w.n, fn);
    }
    return api_find("kernel32.dll", n.c_str());
}

// Build the child's memory image; false when it is not a plain batch helper.
bool prepare(const std::string& path, std::vector<u8>& img, u32& base, u32& entry, std::vector<std::pair<u32, std::string>>& imps) {
    std::vector<u8> d;
    if (!vfs_load(path, d) || d.size() < 0x40) return false;
    auto rd32 = [](const std::vector<u8>& v, u64 o) { u32 x = 0; if (o + 4 <= v.size()) memcpy(&x, &v[o], 4); return x; };
    auto rd16 = [](const std::vector<u8>& v, u64 o) { u16 x = 0; if (o + 2 <= v.size()) memcpy(&x, &v[o], 2); return x; };
    u32 pe = rd32(d, 0x3c);
    if (rd32(d, pe) != 0x4550 || rd16(d, pe + 4) != 0x14c) return false;
    u32 nsec = rd16(d, pe + 6), opt = pe + 24, osz = rd16(d, pe + 20);
    entry = rd32(d, opt + 16); base = rd32(d, opt + 28);
    u32 size = rd32(d, opt + 56), hdr = rd32(d, opt + 60);
    u32 b, s;
    if (!entry || !size || size > (64u << 20) || !g_exe || base != g_exe->base || !vm_query(base, b, s) || b != base || size > s) return false;
    u32 ndir = rd32(d, opt + 92);
    auto dir = [&](u32 i) { return i < ndir ? rd32(d, opt + 96 + 8 * i) : 0; };
    if (!dir(1) || dir(0) || dir(9) || dir(13)) return false;
    img.assign(size, 0);
    memcpy(img.data(), d.data(), std::min<u32>(std::min(hdr, size), d.size()));
    for (u32 i = 0; i < nsec; i++) {
        u32 sh = opt + osz + 40 * i, vs = rd32(d, sh + 8), va = rd32(d, sh + 12), rs = rd32(d, sh + 16), rp = rd32(d, sh + 20);
        u32 n = vs ? std::min(vs, rs) : rs;
        if (va >= size) continue;
        n = std::min(n, size - va);
        if (rp && rp < d.size()) memcpy(&img[va], &d[rp], std::min<u32>(n, d.size() - rp));
    }
    auto str = [&](u32 o) { std::string r; while (o < size && img[o] && r.size() < 256) r += char(img[o++]); return r; };
    static const std::set<std::string> deny = {"CreateThread", "CreateProcessA", "CreateProcessW", "WinExec", "LoadModule",
                                               "CreateRemoteThread", "CreateFileMappingA", "CreateFileMappingW", "OpenFileMappingA"};
    bool io = false;
    for (u32 e = dir(1); rd32(img, e + 12); e += 20) {
        if (lower(str(rd32(img, e + 12))) != "kernel32.dll") return false;
        u32 dst = rd32(img, e + 16), src = rd32(img, e) ? rd32(img, e) : dst;
        for (u32 v; (v = rd32(img, src)); src += 4, dst += 4) {
            if (v >> 31 || dst + 4 > size) return false;
            std::string n = str(v + 2);
            if (deny.count(n) || !api_find("kernel32.dll", n.c_str())) return false;
            if (n.starts_with("CreateFile")) io = true;
            imps.push_back({dst, n});
        }
    }
    // Packed launchers import only a handful of kernel32 calls.
    return io && imps.size() >= 20;
}
}  // namespace

// Called from k_exit_process for exits that bypassed the wrapped imports.
void k_helper_exit(u32 code) { if (running && cur == running) finish(code); }

bool k_run_helper(const std::string& path, const std::string& cmd, const std::string& dir, u32& code) {
    if (running || !cur || !g_game.num_opt("helpers", 1)) return false;
    std::vector<u8> img; u32 base = 0, entry = 0;
    std::vector<std::pair<u32, std::string>> imps;
    if (!prepare(path, img, base, entry, imps)) return false;
    for (auto& [at, n] : imps) { u32 t = wrap_import(n); memcpy(&img[at], &t, 4); }
    if (!stop_thunk) stop_thunk = api_thunk("<helper exit>", 0, [](const Args&) -> u32 { return 0; });
    logf("running helper %s in place", path.c_str());

    const u32 stack_size = 2 << 20;
    static u32 stack, teb;
    if (!stack) { stack = vm_alloc(0, stack_size); teb = galloc(0x1000); }
    memset(gptr(teb), 0, 0x1000);
    w32(teb, 0xffffffff); w32(teb + 4, stack + stack_size); w32(teb + 8, stack);
    w32(teb + 0x18, teb); w32(teb + 0x20, 0x42); w32(teb + 0x24, cur->id);
    cmd_a = gstrdup(cmd); cmd_w = adupw(cmd);
    std_h[0] = 0x10; std_h[1] = 0x14; std_h[2] = 0x18; filter = 0; exit_code = 0;

    std::vector<Thread*> held;
    for (auto* t : threads) if (t != cur && !t->done) { t->suspended++; held.push_back(t); }

    u32 n = img.size();
    std::vector<u8> saved(MEM + base, MEM + base + n);
    memcpy(MEM + base, img.data(), n);
    cpu_invalidate(base, n);
    Module parent = *g_exe;
    *g_exe = Module{};
    g_exe->name = lower(path.substr(path.rfind('\\') + 1)); g_exe->path = path;
    g_exe->base = base; g_exe->size = n; g_exe->entry = base + entry; g_exe->inited = true;

    Thread* t = cur;
    Cpu cpu = t->cpu; u32 oteb = t->teb, ostack = t->gstack, osize = t->gstack_size, oerr = t->last_error;
    u32 otls[128]; memcpy(otls, t->tls, sizeof otls); memset(t->tls, 0, sizeof otls);
    std::string cwd = vfs_cwd();
    VEntry e; if (vfs_stat(dir, e) && e.dir) vfs_chdir(dir);

    cpu_init(&t->cpu);
    t->teb = t->cpu.fsbase = teb; t->gstack = stack; t->gstack_size = stack_size; t->last_error = 0;
    t->cpu.r[ESP] = stack + stack_size - 68;
    w32(t->cpu.r[ESP], stop_thunk);
    t->cpu.eip = base + entry;
    running = t;
    run_guest(stop_thunk);
    running = nullptr;
    code = exit_code;

    vfs_chdir(cwd);
    t->cpu = cpu; t->teb = oteb; t->gstack = ostack; t->gstack_size = osize; t->last_error = oerr;
    memcpy(t->tls, otls, sizeof otls);
    *g_exe = parent;
    memcpy(MEM + base, saved.data(), n);
    cpu_invalidate(base, n);
    for (u32 p : heap) gfree(p);
    for (u32 p : vmem) vm_free(p);
    for (u32 h : files) h_close(h);
    for (u32 i : tls) k_call("TlsFree", {i});
    heap.clear(); vmem.clear(); files.clear(); tls.clear();
    gfree(cmd_a); gfree(cmd_w);
    for (auto* o : held) o->suspended--;
    logf("helper exited with %d", code);
    return true;
}

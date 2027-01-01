#include <sys/mman.h>
#include "core.h"
#include "win32/k32.h"
#include "cpu/internal.h"
#include <ctime>
#include <cmath>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <array>

#define K(n, c) KAPI("kernel32.dll", n, c)

// ---------- handles ----------
static std::map<u32, std::shared_ptr<KObj>> handles;
static u32 hnext = 0x1000;
u32 h_new(std::shared_ptr<KObj> o) { u32 h = hnext; hnext += 4; handles[h] = std::move(o); return h; }
std::shared_ptr<KObj> h_get(u32 h) {
    if (h == 0xfffffffe && cur) h = cur->handle;
    auto it = handles.find(h); return it == handles.end() ? nullptr : it->second;
}
void h_close(u32 h) { handles.erase(h); }

struct KFile : KObj { VFile* f; std::string path; KFile(VFile* f, std::string p) : f(f), path(vfs_full(p)) { kind = File; } ~KFile() { vfs_close(f); } };
struct KEvent : KObj { bool manual, set; u32 pulse = 0; KEvent(bool m, bool s) : manual(m), set(s) { kind = Event; } };
struct KMutex : KObj { Thread* owner = nullptr; int n = 0; KMutex() { kind = Mutex; } };
struct KSem : KObj { s32 n, max; KSem(s32 a, s32 b) : n(a), max(b) { kind = Sem; } };
struct KThread : KObj { Thread* t; KThread(Thread* t) : t(t) { kind = Thr; } };
struct KMap : KObj {
    std::shared_ptr<KObj> file; u32 size, addr = 0; bool wr = false;
    KMap() { kind = Mapping; }
    void flush() { if (wr && addr && file) { VFile* f = ((KFile*)file.get())->f; s64 o = vfs_seek(f, 0, 1); vfs_seek(f, 0, 0); vfs_write(f, gptr(addr), size); vfs_seek(f, o, 0); } }
    ~KMap() { flush(); }
};
struct KFind : KObj { std::vector<VEntry> v; size_t i = 0; bool cd = false; KFind() { kind = Find; } };
struct KProc : KObj { u32 pid; bool done = false; u32 code = 0x103; };
struct KPipeBuf { std::deque<u8> d; int writers = 0; };
struct KPipe : KObj { std::shared_ptr<KPipeBuf> b; bool w; ~KPipe() { if (w) b->writers--; } };
struct KSnap : KObj { std::vector<Module*> m; std::vector<Thread*> t; size_t pi = 0, mi = 0, ti = 0; };

u32 thread_handle(Thread* t) { return h_new(std::make_shared<KThread>(t)); }
VFile* handle_file(u32 h) { auto* f = h_as<KFile>(h, KObj::File); return f ? f->f : nullptr; }
u32 k_file_handle(VFile* f, const std::string& p) { return h_new(std::make_shared<KFile>(f, p)); }
std::string k_handle_path(u32 h) { auto* f = h_as<KFile>(h, KObj::File); return f ? f->path : ""; }
void event_set(u32 h) { if (auto* e = h_as<KEvent>(h, KObj::Event)) e->set = true; }
static Thread* thr(u32 h) { auto* t = h_as<KThread>(h, KObj::Thr); return t ? t->t : nullptr; }
template <class T> static T* other(u32 h) { auto o = h_get(h); return o && o->kind == KObj::Other ? dynamic_cast<T*>(o.get()) : nullptr; }

u32 k_new_process_obj(u32 pid) { auto p = std::make_shared<KProc>(); p->pid = pid; return h_new(p); }
void k_process_done(u32 h, u32 code) { if (auto* p = other<KProc>(h)) { p->done = true; p->code = code; } }
bool k_process_exited(u32 h, u32& code) { auto* p = other<KProc>(h); if (!p) return false; code = p->code; return p->done; }
bool k_chain_wait(u32 h);  // process.cpp: true when waiting on h should hand off

static bool signaled(KObj* o, Thread* me) {
    switch (o->kind) {
    case KObj::Event: return ((KEvent*)o)->set;
    case KObj::Mutex: { auto* m = (KMutex*)o; return !m->owner || m->owner == me || m->owner->done; }
    case KObj::Sem: return ((KSem*)o)->n > 0;
    case KObj::Thr: return ((KThread*)o)->t->done;
    case KObj::Other: if (auto* p = dynamic_cast<KProc*>(o)) return p->done; return true;
    default: return true;
    }
}
static void acquire(KObj* o, Thread* me) {
    switch (o->kind) {
    case KObj::Event: { auto* e = (KEvent*)o; if (!e->manual) e->set = false; break; }
    case KObj::Mutex: { auto* m = (KMutex*)o; if (m->owner != me) m->n = 0; m->owner = me; m->n++; break; }
    case KObj::Sem: ((KSem*)o)->n--; break;
    default: break;
    }
}

// APCs queued per thread
static std::map<Thread*, std::deque<std::pair<u32, u32>>> apcs;
static bool run_apcs() {
    auto it = apcs.find(cur); if (it == apcs.end() || it->second.empty()) return false;
    while (!it->second.empty()) { auto [f, p] = it->second.front(); it->second.pop_front(); guest_call(f, {p}); }
    return true;
}

static u32 wait_objs(std::vector<u32> hs, bool all, u32 ms, bool alertable = false) {
    std::vector<std::shared_ptr<KObj>> os; std::vector<u32> pulses;
    for (u32 h : hs) {
        auto o = h_get(h); if (!o) { set_last_error(6); return 0xffffffff; }
        if (o->kind == KObj::Other && ms && other<KProc>(h) && k_chain_wait(h)) k_chain_exec();
        pulses.push_back(o->kind == KObj::Event ? ((KEvent*)o.get())->pulse : 0); os.push_back(o);
    }
    Thread* me = cur; u32 res = 0x102;
    auto sig = [&](size_t i) { return signaled(os[i].get(), me) || (os[i]->kind == KObj::Event && ((KEvent*)os[i].get())->pulse != pulses[i]); };
    sched_wait([&] {
        if (alertable) { auto it = apcs.find(me); if (it != apcs.end() && !it->second.empty()) { res = 0xc0; return true; } }
        if (all) {
            for (size_t i = 0; i < os.size(); i++) if (!sig(i)) return false;
            for (auto& o : os) acquire(o.get(), me);
            res = 0; return true;
        }
        for (size_t i = 0; i < os.size(); i++) if (sig(i)) { acquire(os[i].get(), me); res = i; return true; }
        return false;
    }, ms);
    if (res == 0xc0) run_apcs();
    if (ms == 0 && res == 0x102) sched_yield();
    return res;
}

K(WaitForSingleObject, 2) { return wait_objs({a[0]}, false, a[1]); }
K(WaitForSingleObjectEx, 3) { return wait_objs({a[0]}, false, a[1], a[2]); }
static std::vector<u32> hlist(u32 n, u32 p) { std::vector<u32> v; for (u32 i = 0; i < n; i++) v.push_back(r32(p + 4 * i)); return v; }
K(WaitForMultipleObjects, 4) { return wait_objs(hlist(a[0], a[1]), a[2], a[3]); }
K(WaitForMultipleObjectsEx, 5) { return wait_objs(hlist(a[0], a[1]), a[2], a[3], a[4]); }
K(QueueUserAPC, 3) { Thread* t = thr(a[1]); if (!t) return k_err(6); apcs[t].push_back({a[0], a[2]}); return 1; }
K(Sleep, 1) { sched_sleep(a[0]); return 0; }
K(SleepEx, 2) {
    if (!a[1]) { sched_sleep(a[0]); return 0; }
    Thread* me = cur;
    sched_wait([me] { auto it = apcs.find(me); return it != apcs.end() && !it->second.empty(); }, a[0]);
    return run_apcs() ? 0xc0 : 0;
}
K(SwitchToThread, 0) { sched_yield(); return 1; }

// named objects
static std::map<std::string, std::weak_ptr<KObj>> named;
static std::shared_ptr<KObj> named_get(const std::string& n) { auto it = named.find(n); return it == named.end() ? nullptr : it->second.lock(); }
static u32 named_create(const std::string& n, KObj::Kind k, std::function<std::shared_ptr<KObj>()> mk) {
    if (!n.empty()) if (auto o = named_get(n)) {
        if (o->kind != k) return k_err(6);
        set_last_error(183); return h_new(o);
    }
    auto o = mk(); if (!o) return 0;
    if (!n.empty()) named[n] = o;
    set_last_error(0); return h_new(o);
}
static u32 named_open(const std::string& n, KObj::Kind k) {
    auto o = named_get(n);
    if (!o) return k_err(2);
    if (o->kind != k) return k_err(6);
    return h_new(o);
}
static u32 mk_event(u32 m, u32 s, const std::string& n) { return named_create(n, KObj::Event, [=] { return std::make_shared<KEvent>(m, s); }); }
static u32 mk_mutex(u32 own, const std::string& n) { return named_create(n, KObj::Mutex, [=] { auto m = std::make_shared<KMutex>(); if (own) { m->owner = cur; m->n = 1; } return m; }); }
static u32 mk_sem(s32 i, s32 mx, const std::string& n) { return named_create(n, KObj::Sem, [=] { return std::make_shared<KSem>(i, mx); }); }
K(CreateEventA, 4) { return mk_event(a[1], a[2], gstr(a[3])); }
K(CreateEventW, 4) { return mk_event(a[1], a[2], wtoa(a[3])); }
K(OpenEventA, 3) { return named_open(gstr(a[2]), KObj::Event); }
K(OpenEventW, 3) { return named_open(wtoa(a[2]), KObj::Event); }
K(SetEvent, 1) {
    auto* e = h_as<KEvent>(a[0], KObj::Event); if (!e) return 0;
    e->set = true; return 1;
}
K(ResetEvent, 1) { auto* e = h_as<KEvent>(a[0], KObj::Event); if (!e) return 0; e->set = false; return 1; }
K(PulseEvent, 1) { auto* e = h_as<KEvent>(a[0], KObj::Event); if (!e) return 0; e->pulse++; e->set = false; return 1; }
K(CreateMutexA, 3) { return mk_mutex(a[1], gstr(a[2])); }
K(CreateMutexW, 3) { return mk_mutex(a[1], wtoa(a[2])); }
K(OpenMutexA, 3) { return named_open(gstr(a[2]), KObj::Mutex); }
K(OpenMutexW, 3) { return named_open(wtoa(a[2]), KObj::Mutex); }
K(ReleaseMutex, 1) { auto* m = h_as<KMutex>(a[0], KObj::Mutex); if (!m) return 0; if (m->n && !--m->n) m->owner = nullptr; return 1; }
K(CreateSemaphoreA, 4) { return mk_sem(a.i(1), a.i(2), gstr(a[3])); }
K(CreateSemaphoreW, 4) { return mk_sem(a.i(1), a.i(2), wtoa(a[3])); }
K(OpenSemaphoreA, 3) { return named_open(gstr(a[2]), KObj::Sem); }
K(OpenSemaphoreW, 3) { return named_open(wtoa(a[2]), KObj::Sem); }
K(ReleaseSemaphore, 3) { auto* s = h_as<KSem>(a[0], KObj::Sem); if (!s) return 0; if (a[2]) w32(a[2], s->n); s->n += a[1]; return 1; }
K(CloseHandle, 1) { if (!thr(a[0])) h_close(a[0]); return 1; }
K(DuplicateHandle, 7) {
    auto o = h_get(a[1]); u32 h = o ? h_new(o) : a[1];
    if ((a[6] & 1) && o && !thr(a[1])) h_close(a[1]);
    if (a[3]) w32(a[3], h); return 1;
}
K(GetHandleInformation, 2) { if (a[1]) w32(a[1], 0); return 1; }
K(SetHandleInformation, 3) { return 1; }

// critical sections: [0]=owner [4]=count
K(InitializeCriticalSection, 1) { memset(gptr(a[0]), 0, 24); return 0; }
K(InitializeCriticalSectionAndSpinCount, 2) { memset(gptr(a[0]), 0, 24); return 1; }
K(DeleteCriticalSection, 1) { return 0; }
K(EnterCriticalSection, 1) {
    u32 p = a[0], me = cur->id;
    if (r32(p) && r32(p) != me) sched_wait([p, me] { return !r32(p) || r32(p) == me; }, 0xffffffff);
    w32(p, me); w32(p + 4, r32(p + 4) + 1); return 0;
}
K(TryEnterCriticalSection, 1) {
    u32 p = a[0], me = cur->id;
    if (r32(p) && r32(p) != me) return 0;
    w32(p, me); w32(p + 4, r32(p + 4) + 1); return 1;
}
K(LeaveCriticalSection, 1) {
    u32 p = a[0]; if (r32(p + 4)) { w32(p + 4, r32(p + 4) - 1); if (!r32(p + 4)) w32(p, 0); } return 0;
}
K(InterlockedIncrement, 1) { u32 v = r32(a[0]) + 1; w32(a[0], v); return v; }
K(InterlockedDecrement, 1) { u32 v = r32(a[0]) - 1; w32(a[0], v); return v; }
K(InterlockedExchange, 2) { u32 v = r32(a[0]); w32(a[0], a[1]); return v; }
K(InterlockedExchangeAdd, 2) { u32 v = r32(a[0]); w32(a[0], v + a[1]); return v; }
K(InterlockedCompareExchange, 3) { u32 v = r32(a[0]); if (v == a[2]) w32(a[0], a[1]); return v; }

// ---------- threads ----------
static bool thread_notify() { static int on = -1; if (on < 0) on = g_game.num_opt("dllnotify", 1); return on; }
std::vector<Thread*> g_kthreads;
Thread* g_kmain;
void k_chain_poll(u32 h);
static void exit_thread(u32 code) {
    if (cur == g_kmain) { k_chain_exec(); }
    if (thread_notify()) mod_thread_notify(3);
    thread_exit(code);
}
K(CreateThread, 6) {
    u32 fn = a[2], arg = a[3];
    // Reclaim the stacks of finished workers; Director starts a thread per sound.
    for (Thread* o : g_kthreads) if (o->done && o->gstack_size) {
        vm_free(o->gstack); o->gstack = o->gstack_size = 0;
        if (o->stack) { munmap(o->stack, 4 << 20); o->stack = nullptr; }
    }
    Thread* t = thread_new([fn, arg] {
        if (thread_notify()) mod_thread_notify(2);
        exit_thread(guest_call(fn, {arg}));
    }, a[1]);
    g_kthreads.push_back(t);
    if (a[4] & 4) t->suspended = 1;
    if (a[5]) w32(a[5], t->id);
    logf("thread %x created at %08x", t->id, fn);
    return t->handle;
}
K(ExitThread, 1) { exit_thread(a[0]); return 0; }
K(FreeLibraryAndExitThread, 2) { exit_thread(a[1]); return 0; }
K(TerminateThread, 2) { Thread* t = thr(a[0]); if (!t) return 0; if (t == cur) thread_exit(a[1]); t->done = true; t->exit_code = a[1]; return 1; }
K(ResumeThread, 1) { Thread* t = thr(a[0]); if (!t) return -1; int p = t->suspended; if (p) t->suspended--; return p; }
K(SuspendThread, 1) { Thread* t = thr(a[0]); if (!t) return -1; int p = t->suspended++; if (t == cur) sched_yield(); return p; }
K(GetExitCodeThread, 2) { Thread* t = thr(a[0]); if (!t) return 0; w32(a[1], t->exit_code); return 1; }
K(SetThreadPriority, 2) { if (Thread* t = thr(a[0])) t->prio = a.i(1); return 1; }
K(GetThreadPriority, 1) { Thread* t = thr(a[0]); return t ? t->prio : 0; }
K(GetCurrentThread, 0) { return 0xfffffffe; }
K(GetCurrentThreadId, 0) { return cur->id; }
K(GetCurrentProcess, 0) { return 0xffffffff; }
K(GetCurrentProcessId, 0) { return 0x42; }
K(GetPriorityClass, 1) { return 0x20; }
K(SetPriorityClass, 2) { return 1; }
K(GetProcessAffinityMask, 3) { if (a[1]) w32(a[1], 1); if (a[2]) w32(a[2], 1); return 1; }
K(SetProcessAffinityMask, 2) { return 1; }
K(SetThreadAffinityMask, 2) { return 1; }
K(SetThreadIdealProcessor, 2) { return 0; }
K(GetThreadContext, 2) {
    Thread* t = thr(a[0]); if (!t) return k_err(6);
    u32 c = a[1]; auto* r = t->cpu.r; auto* p = x86::P(&t->cpu);
    w32(c + 0x8c, p->seg[5]); w32(c + 0x90, p->seg[4]); w32(c + 0x94, p->seg[0]); w32(c + 0x98, p->seg[3]);
    w32(c + 0x9c, r[EDI]); w32(c + 0xa0, r[ESI]); w32(c + 0xa4, r[EBX]); w32(c + 0xa8, r[EDX]); w32(c + 0xac, r[ECX]);
    w32(c + 0xb0, r[EAX]); w32(c + 0xb4, r[EBP]); w32(c + 0xb8, t->cpu.eip); w32(c + 0xbc, p->seg[1]);
    w32(c + 0xc0, p->flags); w32(c + 0xc4, r[ESP]); w32(c + 0xc8, p->seg[2]);
    return 1;
}
K(GetThreadSelectorEntry, 3) {
    Thread* t = thr(a[0]); if (!t) t = cur;
    u32 sel = a[1] & 0xffff, base = sel == x86::P(&t->cpu)->seg[4] ? t->teb : 0, lim = base ? 0xfff : 0xfffff;
    u8 e[8] = {u8(lim), u8(lim >> 8), u8(base), u8(base >> 8), u8(base >> 16), u8(sel == 0x137 ? 0xfb : 0xf3), u8((lim >> 16 & 15) | (base ? 0x40 : 0xc0)), u8(base >> 24)};
    memcpy(gptr(a[2]), e, 8); return 1;
}
K(ExitProcess, 1) { logf("ExitProcess(%d)", a[0]); k_exit_process(a[0]); return 0; }
K(TerminateProcess, 2) {
    if (auto* p = other<KProc>(a[0]); p && p->pid != 0x42) { k_process_done(a[0], a[1]); return 1; }
    logf("TerminateProcess(%d)", a[1]); k_exit_process(a[1]); return 0;
}
K(FatalAppExitA, 2) { logf("FatalAppExit: %s", gstr(a[1])); k_exit_process(255); return 0; }
K(FatalExit, 1) { logf("FatalExit(%d)", a[0]); k_exit_process(a[0]); return 0; }
u32 k_find_process(u32 pid);
K(OpenProcess, 3) {
    if (a[2] == 0x42) return k_new_process_obj(0x42);
    u32 h = k_find_process(a[2]); return h ? h_new(h_get(h)) : k_err(87);
}
K(GetExitCodeProcess, 2) {
    u32 code = 0x103; if (!k_process_exited(a[0], code)) k_chain_poll(a[0]);
    if (a[1]) w32(a[1], code); return 1;
}
K(ReadProcessMemory, 5) {
    if (!k_valid(a[1], a[3])) return k_err(299);
    memmove(gptr(a[2]), gptr(a[1]), a[3]); if (a[4]) w32(a[4], a[3]); return 1;
}
K(WriteProcessMemory, 5) {
    if (!k_valid(a[1], a[3])) return k_err(299);
    memmove(gptr(a[1]), gptr(a[2]), a[3]); cpu_invalidate(a[1], a[3]); if (a[4]) w32(a[4], a[3]); return 1;
}
K(GetProcessVersion, 1) {
    u32 pe = g_exe->base + r32(g_exe->base + 0x3c) + 24;
    u32 v = r16(pe + 48) << 16 | r16(pe + 50); return v ? v : 0x40000;
}
static bool tlsused[128];
K(TlsAlloc, 0) {
    for (int i = 0; i < 128; i++) if (!tlsused[i]) { tlsused[i] = true; for (auto* t : threads) t->tls[i] = 0; return i; }
    return k_err(8, -1);
}
K(TlsFree, 1) { if (a[0] < 128) tlsused[a[0]] = false; return 1; }
K(TlsGetValue, 1) { set_last_error(0); return cur->tls[a[0] & 127]; }
K(TlsSetValue, 2) { cur->tls[a[0] & 127] = a[1]; return 1; }
K(GetLastError, 0) { return cur->last_error; }
K(SetLastError, 1) { cur->last_error = a[0]; return 0; }

// ---------- toolhelp ----------
K(CreateToolhelp32Snapshot, 2) {
    auto s = std::make_shared<KSnap>();
    if (g_exe) s->m.push_back(g_exe);
    for (auto* m : mod_list()) if (m != g_exe) s->m.push_back(m);
    for (auto* t : threads) if (!t->done) s->t.push_back(t);
    return h_new(s);
}
static u32 snap_proc(u32 h, u32 p, bool first, bool w) {
    auto* s = other<KSnap>(h); if (!s) return k_err(6);
    if (first) s->pi = 0;
    if (s->pi++) return k_err(18);
    u32 sz = r32(p); memset(gptr(p + 4), 0, w ? 552 : 292);
    w32(p, sz ? sz : w ? 556 : 296); w32(p + 8, 0x42); w32(p + 20, s->t.size()); w32(p + 28, 8);
    if (w) atow(p + 36, g_exe->path, 260); else gstrcpy(p + 36, g_exe->path, 260);
    return 1;
}
static u32 snap_mod(u32 h, u32 p, bool first, bool w) {
    auto* s = other<KSnap>(h); if (!s) return k_err(6);
    if (first) s->mi = 0;
    if (s->mi >= s->m.size()) return k_err(18);
    Module* m = s->m[s->mi++];
    u32 sz = r32(p); memset(gptr(p + 4), 0, w ? 1060 : 544);
    w32(p, sz ? sz : w ? 1064 : 548); w32(p + 4, 1); w32(p + 8, 0x42); w32(p + 12, 0xffff); w32(p + 16, 0xffff);
    w32(p + 20, m->base); w32(p + 24, m->size); w32(p + 28, m->base);
    std::string n = m->path.substr(m->path.rfind('\\') + 1);
    if (w) { atow(p + 32, n, 256); atow(p + 544, m->path, 260); } else { gstrcpy(p + 32, n, 256); gstrcpy(p + 288, m->path, 260); }
    return 1;
}
static u32 snap_thr(u32 h, u32 p, bool first) {
    auto* s = other<KSnap>(h); if (!s) return k_err(6);
    if (first) s->ti = 0;
    if (s->ti >= s->t.size()) return k_err(18);
    Thread* t = s->t[s->ti++];
    u32 v[] = {28, 0, t->id, 0x42, u32(8 + t->prio), 0, 0}; memcpy(gptr(p), v, 28); return 1;
}
K(Process32First, 2) { return snap_proc(a[0], a[1], true, false); }
K(Process32Next, 2) { return snap_proc(a[0], a[1], false, false); }
K(Process32FirstW, 2) { return snap_proc(a[0], a[1], true, true); }
K(Process32NextW, 2) { return snap_proc(a[0], a[1], false, true); }
K(Module32First, 2) { return snap_mod(a[0], a[1], true, false); }
K(Module32Next, 2) { return snap_mod(a[0], a[1], false, false); }
K(Module32FirstW, 2) { return snap_mod(a[0], a[1], true, true); }
K(Module32NextW, 2) { return snap_mod(a[0], a[1], false, true); }
K(Thread32First, 2) { return snap_thr(a[0], a[1], true); }
K(Thread32Next, 2) { return snap_thr(a[0], a[1], false); }
K(Toolhelp32ReadProcessMemory, 5) { return k_call(api_ReadProcessMemory, {a[0], a[1], a[2], a[3], a[4]}); }

// ---------- memory ----------
K(VirtualAlloc, 4) {
    u32 addr = a[0], n = a[1], b, s;
    if (addr && vm_query(addr, b, s)) return addr & ~0xfffu;
    u32 r = vm_alloc(addr, n + (addr & 0xffff));
    TRACE("VirtualAlloc(%x, %x, %x) = %x", addr, n, a[2], r);
    return r && addr ? addr & ~0xfffu : r;
}
K(VirtualFree, 3) {
    if (a[2] & 0x8000) vm_free(a[0]);
    else if (a[2] & 0x4000) { u32 b, s; if (vm_query(a[0], b, s)) { u32 n = a[1] ? a[1] : b + s - a[0]; memset(gptr(a[0]), 0, std::min(n, b + s - a[0])); } }
    return 1;
}
K(VirtualProtect, 4) { if (a[3]) w32(a[3], 0x40); cpu_invalidate(a[0], a[1]); return 1; }
K(VirtualProtectEx, 5) { if (a[4]) w32(a[4], 0x40); cpu_invalidate(a[1], a[2]); return 1; }
K(VirtualQuery, 3) {
    u32 p = a[1], b, s; memset(gptr(p), 0, 28);
    w32(p, a[0] & ~0xfffu);
    if (vm_query(a[0], b, s)) {
        w32(p + 4, b); w32(p + 8, 4); w32(p + 12, b + s - (a[0] & ~0xfffu)); w32(p + 16, 0x1000); w32(p + 20, 0x40);
        w32(p + 24, mod_at(b) && b ? 0x1000000 : 0x20000);
    } else { w32(p + 12, 0x10000); w32(p + 16, 0x10000); w32(p + 20, 1); }
    return 28;
}
K(VirtualQueryEx, 4) { return k_call(api_VirtualQuery, {a[1], a[2], a[3]}); }
K(VirtualLock, 2) { return 1; }
K(VirtualUnlock, 2) { return 1; }
K(FlushInstructionCache, 3) { if (a[1]) cpu_invalidate(a[1], a[2]); return 1; }
K(HeapCreate, 3) { return 0x5000; }
K(HeapDestroy, 1) { return 1; }
K(GetProcessHeap, 0) { return 0x5000; }
K(GetProcessHeaps, 2) { if (a[0] && a[1]) w32(a[1], 0x5000); return 1; }
K(HeapAlloc, 3) { return galloc(a[2]); }
K(HeapFree, 3) { gfree(a[2]); return 1; }
static bool heap_ok(u32 p) { return k_valid(p - 16, 16) && r32(p - 8) == 0x48454150; }
static u32 heap_cap(u32 p) { return r32(p - 4) - (r32(p - 12) ? 0 : 16); }
K(HeapReAlloc, 4) {
    if ((a[1] & 0x10) && a[3] > gsize(a[2]) && !(heap_ok(a[2]) && a[3] <= heap_cap(a[2]))) return 0;
    return grealloc(a[2], a[3]);
}
K(HeapSize, 3) { return gsize(a[2]); }
K(HeapValidate, 3) { return 1; }
K(HeapCompact, 2) { return 0x100000; }
K(HeapLock, 1) { return 1; }
K(HeapUnlock, 1) { return 1; }
K(HeapWalk, 2) { return k_err(259); }

// Global/Local: handles are the pointers themselves.
static std::map<u32, int> glocks;
static u32 g_alloc(u32 fl, u32 n) { u32 p = galloc(n); if (!p) set_last_error(8); else glocks.erase(p); return p; }
static u32 g_realloc(u32 p, u32 n, u32 fl) {
    if (fl & 0x80) return p;  // GMEM_MODIFY
    if (!p) return k_err(6);
    u32 q = grealloc(p, n); if (!q) return k_err(8);
    if (q != p) glocks.erase(p);
    return q;
}
static u32 g_free(u32 p) { glocks.erase(p); gfree(p); return 0; }
K(GlobalAlloc, 2) { return g_alloc(a[0], a[1]); }
K(GlobalFree, 1) { return g_free(a[0]); }
K(GlobalLock, 1) { if (a[0]) glocks[a[0]]++; return a[0]; }
K(GlobalUnlock, 1) { auto it = glocks.find(a[0]); if (it != glocks.end() && --it->second > 0) return 1; if (it != glocks.end()) glocks.erase(it); set_last_error(0); return 0; }
K(GlobalHandle, 1) { return a[0]; }
K(GlobalSize, 1) { return gsize(a[0]); }
K(GlobalReAlloc, 3) { return g_realloc(a[0], a[1], a[2]); }
K(GlobalFlags, 1) { auto it = glocks.find(a[0]); return it == glocks.end() ? 0 : std::min(it->second, 255); }
K(GlobalCompact, 1) { return 64 << 20; }
K(GlobalFix, 1) { return 0; }
K(GlobalUnfix, 1) { return 0; }
K(GlobalWire, 1) { return a[0]; }
K(GlobalUnWire, 1) { return 1; }
K(LocalAlloc, 2) { return g_alloc(a[0], a[1]); }
K(LocalFree, 1) { return g_free(a[0]); }
K(LocalLock, 1) { return a[0]; }
K(LocalUnlock, 1) { set_last_error(0); return 0; }
K(LocalHandle, 1) { return a[0]; }
K(LocalSize, 1) { return gsize(a[0]); }
K(LocalReAlloc, 3) { return g_realloc(a[0], a[1], a[2]); }
K(LocalFlags, 1) { return 0; }
K(LocalCompact, 1) { return 64 << 20; }
K(LocalShrink, 2) { return 0; }
K(RtlMoveMemory, 3) { memmove(gptr(a[0]), gptr(a[1]), a[2]); return 0; }
K(RtlZeroMemory, 2) { memset(gptr(a[0]), 0, a[1]); return 0; }
K(RtlFillMemory, 3) { memset(gptr(a[0]), a[2], a[1]); return 0; }
static bool badptr(u32 p, u32 n) { u32 b, s; return n && (!vm_query(p, b, s)); }
K(IsBadReadPtr, 2) { return badptr(a[0], a[1]); }
K(IsBadWritePtr, 2) { return badptr(a[0], a[1]); }
K(IsBadHugeReadPtr, 2) { return badptr(a[0], a[1]); }
K(IsBadHugeWritePtr, 2) { return badptr(a[0], a[1]); }
K(IsBadCodePtr, 1) { return a[0] < 0x10000; }
K(IsBadStringPtrA, 2) { return badptr(a[0], a[1]); }
K(IsBadStringPtrW, 2) { return badptr(a[0], a[1]); }
K(GlobalMemoryStatus, 1) {
    u32 p = a[0]; u32 v[] = {32, 20, 128 << 20, 100 << 20, 256 << 20, 200 << 20, 0x7ffe0000, 0x70000000};
    memcpy(gptr(p), v, 32); return 0;
}
K(GlobalMemoryStatusEx, 1) {
    u32 p = a[0]; w32(p + 4, 20);
    u64 v[] = {128 << 20, 100 << 20, 256 << 20, 200 << 20, 0x7ffe0000, 0x70000000, 0}; memcpy(gptr(p + 8), v, 56); return 1;
}
K(GetSystemInfo, 1) {
    u32 v[] = {0, 4096, 0x10000, 0x7ffeffff, 1, 1, 586, 0x10000, 6 | (5 << 16)};
    memcpy(gptr(a[0]), v, 36); return 0;
}

// ---------- files ----------
static u64 ft(u64 t) { return ft_from_unix(t); }
static u32 missing_err(const std::string& p) {
    std::string f = vfs_full(p); VEntry e;
    return vfs_stat(f.substr(0, f.rfind('\\') + 1), e) ? 2 : 3;
}
bool vfs_is_nul(const std::string& p);
u32 k_open_file(const std::string& p, u32 acc, u32 disp) {
    if (vfs_is_nul(p)) { set_last_error(0); return k_file_handle(vfs_open(p, true), p); }
    VEntry e; bool ex = vfs_stat(p, e);
    bool w = acc & 0x50000000, create = false, trunc = false;
    u32 err = 0;
    switch (disp) {
    case 1: if (ex) err = 80; create = true; break;
    case 2: create = !ex; trunc = true; w = true; break;
    case 3: if (!ex) err = missing_err(p); break;
    case 4: create = !ex; break;
    case 5: if (!ex) err = missing_err(p); trunc = true; break;
    }
    if (err) { TRACE("CreateFile %s -> err %d", p.c_str(), err); set_last_error(err); return -1; }
    VFile* f = vfs_open(p, w, create, trunc);
    TRACE("CreateFile %s %s -> %s", p.c_str(), w ? "w" : "r", f ? "ok" : "FAIL");
    if (!f) { set_last_error(create ? 3 : ex && (e.dir || w) ? 5 : 2); return -1; }
    set_last_error(ex && (disp == 2 || disp == 4) ? 183 : 0);
    return k_file_handle(f, p);
}
K(CreateFileA, 7) { return k_open_file(gstr(a[0]), a[1], a[4]); }
K(CreateFileW, 7) { return k_open_file(wtoa(a[0]), a[1], a[4]); }
K(CreatePipe, 4) {
    auto b = std::make_shared<KPipeBuf>(); b->writers = 1;
    auto r = std::make_shared<KPipe>(), w = std::make_shared<KPipe>();
    r->b = w->b = b; r->w = false; w->w = true;
    w32(a[0], h_new(r)); w32(a[1], h_new(w)); return 1;
}
K(PeekNamedPipe, 6) {
    auto* p = other<KPipe>(a[0]); if (!p) return k_err(6);
    u32 n = std::min<u32>(a[2], p->b->d.size());
    if (a[1]) for (u32 i = 0; i < n; i++) w8(a[1] + i, p->b->d[i]); else n = 0;
    if (a[3]) w32(a[3], n); if (a[4]) w32(a[4], p->b->d.size()); if (a[5]) w32(a[5], 0);
    return 1;
}
K(ReadFile, 5) {
    VFile* f = handle_file(a[0]); if (a[3]) w32(a[3], 0);
    if (!f) {
        if (auto* p = other<KPipe>(a[0])) {
            auto b = p->b;
            sched_wait([b] { return !b->d.empty() || !b->writers; }, 0xffffffff);
            if (b->d.empty()) return k_err(109);
            u32 n = std::min<u32>(a[2], b->d.size());
            for (u32 i = 0; i < n; i++) { w8(a[1] + i, b->d.front()); b->d.pop_front(); }
            if (a[3]) w32(a[3], n); return 1;
        }
        set_last_error(6); return 0;
    }
    if (a[4]) vfs_seek(f, r32(a[4] + 8), 0);
    s64 n = vfs_read(f, gptr(a[1]), a[2]);
    if (a[3]) w32(a[3], n);
    if (a[4]) { w32(a[4], 0); w32(a[4] + 4, n); if (r32(a[4] + 16)) event_set(r32(a[4] + 16)); }
    return 1;
}
extern std::string* g_out_tap;
K(WriteFile, 5) {
    if (a[3]) w32(a[3], 0);
    if (a[0] >= 0x10 && a[0] <= 0x18) { fwrite(gptr(a[1]), 1, a[2], stderr); if (g_out_tap) g_out_tap->append((char*)gptr(a[1]), a[2]); if (a[3]) w32(a[3], a[2]); return 1; }
    VFile* f = handle_file(a[0]);
    if (!f) {
        if (auto* p = other<KPipe>(a[0])) {
            p->b->d.insert(p->b->d.end(), MEM + a[1], MEM + a[1] + a[2]);
            if (a[3]) w32(a[3], a[2]); return 1;
        }
        set_last_error(6); return 0;
    }
    if (a[4]) vfs_seek(f, r32(a[4] + 8), 0);
    s64 n = vfs_write(f, gptr(a[1]), a[2]);
    if (n < 0) { set_last_error(5); return 0; }
    if (a[4]) { w32(a[4], 0); w32(a[4] + 4, n); if (r32(a[4] + 16)) event_set(r32(a[4] + 16)); }
    if (a[3]) w32(a[3], n); return 1;
}
K(ReadFileEx, 5) {
    VFile* f = handle_file(a[0]); if (!f) return k_err(6);
    vfs_seek(f, r32(a[3] + 8), 0); u32 n = vfs_read(f, gptr(a[1]), a[2]);
    w32(a[3], 0); w32(a[3] + 4, n);
    u32 cb = a[4], ov = a[3];
    thread_create_host([cb, n, ov] { guest_call(cb, {0, n, ov}); });
    return 1;
}
K(GetOverlappedResult, 4) { if (a[2]) w32(a[2], r32(a[1] + 4)); return 1; }
K(CancelIo, 1) { return 1; }
K(SetFilePointer, 4) {
    VFile* f = handle_file(a[0]); if (!f) { set_last_error(6); return -1; }
    s64 r = vfs_seek(f, a.i(1), a[3]); if (a[2]) w32(a[2], 0);
    if (r < 0) { set_last_error(131); return -1; }
    set_last_error(0); return r;
}
K(SetFilePointerEx, 5) {
    VFile* f = handle_file(a[0]); if (!f) return k_err(6);
    s64 r = vfs_seek(f, (s64)((u64)a[2] << 32 | a[1]), a[4]);
    if (r < 0) return k_err(131);
    if (a[3]) wr<u64>(a[3], r); return 1;
}
K(GetFileSize, 2) { VFile* f = handle_file(a[0]); if (a[1]) w32(a[1], 0); return f ? (u32)vfs_size(f) : -1; }
K(GetFileSizeEx, 2) { VFile* f = handle_file(a[0]); if (!f) return k_err(6); wr<u64>(a[1], vfs_size(f)); return 1; }
K(SetEndOfFile, 1) { if (VFile* f = handle_file(a[0])) vfs_trunc(f); return 1; }
K(FlushFileBuffers, 1) { return 1; }
K(LockFile, 5) { return 1; }
K(UnlockFile, 5) { return 1; }
K(GetFileType, 1) { return handle_file(a[0]) ? 1 : (a[0] >= 0x10 && a[0] <= 0x18 ? 2 : other<KPipe>(a[0]) ? 3 : 0); }
static u64 handle_ft(u32 h) { VEntry e; std::string p = k_handle_path(h); return ft(!p.empty() && vfs_stat(p, e) ? e.mtime : 900000000); }
K(GetFileTime, 4) { u64 t = handle_ft(a[0]); for (int i = 1; i < 4; i++) if (a[i]) wr<u64>(a[i], t); return 1; }
K(SetFileTime, 4) {
    if (a[3]) { u64 t = rd<u64>(a[3]) / 10000000; if (t > 11644473600ull) vfs_set_mtime(k_handle_path(a[0]), t - 11644473600ull); }
    return 1;
}
static u32 attrs(const std::string& p, const VEntry& e) {
    if (vfs_full(p)[0] == 'E') return e.dir ? 0x11 : 0x01;
    return e.dir ? 0x10 : 0x20;
}
K(GetFileInformationByHandle, 2) {
    auto* f = h_as<KFile>(a[0], KObj::File); if (!f) return k_err(6);
    u32 p = a[1]; u64 t = handle_ft(a[0]); memset(gptr(p), 0, 52);
    w32(p, f->path[0] == 'E' ? 1 : 0x20);
    for (int i = 0; i < 3; i++) wr<u64>(p + 4 + 8 * i, t);
    w32(p + 28, f->path[0] == 'E' ? cd_serial() : 0x383b1dfc); w32(p + 36, vfs_size(f->f)); w32(p + 40, 1);
    w32(p + 48, std::hash<std::string>()(lower(f->path)));
    return 1;
}
static u32 stdh[3] = {0x10, 0x14, 0x18};
K(GetStdHandle, 1) { int i = -10 - a.i(0); return i >= 0 && i < 3 ? stdh[i] : 0x18; }
K(SetStdHandle, 2) { int i = -10 - a.i(0); if (i >= 0 && i < 3) stdh[i] = a[1]; return 1; }
K(SetHandleCount, 1) { return a[0]; }
static u32 get_attrs(const std::string& p) {
    VEntry e; if (!vfs_stat(p, e)) { TRACE("GetFileAttributes %s missing", p.c_str()); set_last_error(missing_err(p)); return -1; }
    return attrs(p, e);
}
static u32 get_attrs_ex(const std::string& p, u32 o) {
    VEntry e; if (!vfs_stat(p, e)) return k_err(missing_err(p));
    w32(o, attrs(p, e)); for (int i = 0; i < 3; i++) wr<u64>(o + 4 + 8 * i, ft(e.mtime));
    w32(o + 28, 0); w32(o + 32, e.size); return 1;
}
K(GetFileAttributesA, 1) { return get_attrs(gstr(a[0])); }
K(GetFileAttributesW, 1) { return get_attrs(wtoa(a[0])); }
K(GetFileAttributesExA, 3) { return get_attrs_ex(gstr(a[0]), a[2]); }
K(GetFileAttributesExW, 3) { return get_attrs_ex(wtoa(a[0]), a[2]); }
static u32 set_attrs(const std::string& p) {
    VEntry e; if (!vfs_stat(p, e)) { set_last_error(2); return 0; }
    if (vfs_full(p)[0] == 'E') { set_last_error(5); return 0; }
    return 1;
}
K(SetFileAttributesA, 2) { return set_attrs(gstr(a[0])); }
K(SetFileAttributesW, 2) { return set_attrs(wtoa(a[0])); }
static u32 del_file(const std::string& p) { if (vfs_delete(p)) return 1; set_last_error(2); return 0; }
K(DeleteFileA, 1) { return del_file(gstr(a[0])); }
K(DeleteFileW, 1) { return del_file(wtoa(a[0])); }
bool k_save_file(const std::string& p, const void* d, size_t n) {
    VFile* f = vfs_open(p, true, true, true); if (!f) return false;
    bool ok = !n || vfs_write(f, d, n) == (s64)n; vfs_close(f); return ok;
}
bool k_copy_file(const std::string& a, const std::string& b) {
    std::vector<u8> d; if (!vfs_load(a, d)) return false;
    return k_save_file(b, d.data(), d.size());
}
static u32 copy_file(const std::string& s, const std::string& d, bool excl) {
    VEntry e;
    if (!vfs_stat(s, e) || e.dir) return k_err(2);
    if (excl && vfs_stat(d, e)) return k_err(80);
    return k_copy_file(s, d) ? 1 : k_err(5);
}
K(CopyFileA, 3) { return copy_file(gstr(a[0]), gstr(a[1]), a[2]); }
K(CopyFileW, 3) { return copy_file(wtoa(a[0]), wtoa(a[1]), a[2]); }
K(CopyFileExA, 6) { return copy_file(gstr(a[0]), gstr(a[1]), a[5] & 1); }
static u32 move_file(const std::string& s, const std::string& d, u32 fl) {
    VEntry e;
    if (!vfs_stat(s, e)) return k_err(2);
    if (d.empty()) return fl & 4 ? 1 : k_err(87);
    if (vfs_stat(d, e)) { if (!(fl & 1)) return k_err(183); vfs_delete(d); }
    if (vfs_move(s, d)) return 1;
    set_last_error(2); return 0;
}
K(MoveFileA, 2) { return move_file(gstr(a[0]), gstr(a[1]), 0); }
K(MoveFileW, 2) { return move_file(wtoa(a[0]), wtoa(a[1]), 0); }
K(MoveFileExA, 3) { return move_file(gstr(a[0]), gstr(a[1]), a[2]); }
K(MoveFileExW, 3) { return move_file(wtoa(a[0]), wtoa(a[1]), a[2]); }
static u32 mk_dir(const std::string& p) { if (vfs_mkdir(p)) return 1; set_last_error(183); return 0; }
static u32 rm_dir(const std::string& p) { if (vfs_rmdir(p)) return 1; VEntry e; return k_err(vfs_stat(p, e) ? 145 : 2); }
K(CreateDirectoryA, 2) { return mk_dir(gstr(a[0])); }
K(CreateDirectoryW, 2) { return mk_dir(wtoa(a[0])); }
K(CreateDirectoryExA, 3) { return mk_dir(gstr(a[1])); }
K(RemoveDirectoryA, 1) { return rm_dir(gstr(a[0])); }
K(RemoveDirectoryW, 1) { return rm_dir(wtoa(a[0])); }
K(GetCurrentDirectoryA, 2) { return retstr(vfs_cwd(), a[1], a[0]); }
K(GetCurrentDirectoryW, 2) { return retwstr(vfs_cwd(), a[1], a[0]); }
static u32 chdir_(const std::string& p) {
    VEntry e; if (!vfs_stat(p, e) || !e.dir) { logf("chdir %s failed", p.c_str()); set_last_error(3); return 0; }
    vfs_chdir(p); return 1;
}
K(SetCurrentDirectoryA, 1) { return chdir_(gstr(a[0])); }
K(SetCurrentDirectoryW, 1) { return chdir_(wtoa(a[0])); }
static std::string full_keep(const std::string& p) {
    std::string f = vfs_full(p);
    if (f.size() > 3 && !p.empty() && (p.back() == '\\' || p.back() == '/')) f += '\\';
    return f;
}
static u32 full_path(const std::string& p, u32 cap, u32 buf, u32 part, bool w) {
    std::string f = full_keep(p); u32 r = w ? retwstr(f, buf, cap) : retstr(f, buf, cap);
    if (part && r < cap) w32(part, f.back() == '\\' && p.size() && (p.back() == '\\' || p.back() == '/') ? 0 : buf + (f.rfind('\\') + 1) * (w ? 2 : 1));
    return r;
}
K(GetFullPathNameA, 4) { return full_path(gstr(a[0]), a[1], a[2], a[3], false); }
K(GetFullPathNameW, 4) { return full_path(wtoa(a[0]), a[1], a[2], a[3], true); }
static std::string short_name(const std::string& n) {
    size_t d = n.rfind('.'); std::string b = n.substr(0, d), e = d == n.npos ? "" : n.substr(d + 1);
    if (b.size() <= 8 && e.size() <= 3 && n.find(' ') == n.npos && n.find('.') == d) return n;
    auto cl = [](std::string s) { std::string o; for (char c : s) if (isalnum((u8)c) || c == '_' || c == '-') o += toupper((u8)c); return o; };
    b = cl(b).substr(0, 6) + "~1"; e = cl(e).substr(0, 3);
    return e.empty() ? b : b + "." + e;
}
K(GetShortPathNameA, 3) { VEntry e; if (!vfs_stat(gstr(a[0]), e)) return k_err(2); return retstr(gstr(a[0]), a[1], a[2]); }
K(GetShortPathNameW, 3) { std::string p = wtoa(a[0]); VEntry e; if (!vfs_stat(p, e)) return k_err(2); return retwstr(p, a[1], a[2]); }
K(GetLongPathNameA, 3) { VEntry e; if (!vfs_stat(gstr(a[0]), e)) return k_err(2); return retstr(gstr(a[0]), a[1], a[2]); }
K(GetWindowsDirectoryA, 2) { return retstr("C:\\WINDOWS", a[0], a[1]); }
K(GetWindowsDirectoryW, 2) { return retwstr("C:\\WINDOWS", a[0], a[1]); }
K(GetSystemWindowsDirectoryA, 2) { return retstr("C:\\WINDOWS", a[0], a[1]); }
K(GetSystemDirectoryA, 2) { return retstr("C:\\WINDOWS\\SYSTEM", a[0], a[1]); }
K(GetSystemDirectoryW, 2) { return retwstr("C:\\WINDOWS\\SYSTEM", a[0], a[1]); }
K(GetTempPathA, 2) { return retstr("C:\\WINDOWS\\TEMP\\", a[1], a[0]); }
K(GetTempPathW, 2) { return retwstr("C:\\WINDOWS\\TEMP\\", a[1], a[0]); }
static u32 temp_name(std::string dir, std::string pre, u32 u, std::string& out) {
    if (dir.empty()) dir = "C:\\WINDOWS\\TEMP\\";
    if (dir.back() != '\\' && dir.back() != '/') dir += '\\';
    pre = pre.substr(0, 3);
    static u32 seq = 0x1000 + (now_ms() & 0xfff);
    auto mk = [&](u32 n) { char b[16]; snprintf(b, sizeof b, "%X.tmp", n & 0xffff); return dir + pre + b; };
    if (u &= 0xffff) { out = mk(u); return u; }
    VEntry e; if (!vfs_stat(dir, e)) return k_err(3);
    for (int i = 0; i < 0xffff; i++) {
        u32 n = ++seq & 0xffff; if (!n) continue;
        out = mk(n);
        if (!vfs_stat(out, e)) return k_save_file(out, "", 0) ? n : k_err(5);
    }
    return k_err(80);
}
K(GetTempFileNameA, 4) { std::string o; u32 r = temp_name(gstr(a[0]), gstr(a[1]), a[2], o); if (r) gstrcpy(a[3], o, 260); return r; }
K(GetTempFileNameW, 4) { std::string o; u32 r = temp_name(wtoa(a[0]), wtoa(a[1]), a[2], o); if (r) atow(a[3], o, 260); return r; }

std::string k_search_path(const std::string& name, const std::string& ext, const char* path) {
    std::string n = name; VEntry e;
    size_t s = n.find_last_of("\\/:");
    if (!ext.empty() && n.find('.', s == n.npos ? 0 : s) == n.npos) n += ext;
    if (s != n.npos) return vfs_stat(n, e) ? vfs_full(n) : "";
    std::vector<std::string> dirs;
    auto add = [&](const std::string& l) { for (auto& d : split_str(l, ';')) if (!d.empty()) dirs.push_back(d); };
    if (path) add(path);
    else {
        if (g_exe) dirs.push_back(g_exe->path.substr(0, g_exe->path.rfind('\\')));
        dirs.push_back(vfs_cwd()); dirs.push_back("C:\\WINDOWS\\SYSTEM"); dirs.push_back("C:\\WINDOWS");
        add(k_env_get("PATH"));
    }
    for (auto& d : dirs) { std::string f = d + "\\" + n; if (vfs_stat(f, e)) return vfs_full(f); }
    return "";
}
static u32 search_path(const char* path, const std::string& n, const std::string& ext, u32 cap, u32 buf, u32 part, bool w) {
    std::string f = k_search_path(n, ext, path);
    if (f.empty()) {
        std::string b = mod_norm(n + (n.find('.') == n.npos ? ext : ""));
        if (mod_is_builtin(b)) f = "C:\\WINDOWS\\SYSTEM\\" + b; else return k_err(2);
    }
    return full_path(f, cap, buf, part, w);
}
K(SearchPathA, 6) { return search_path(a.s(0), gstr(a[1]), gstr(a[2]), a[3], a[4], a[5], false); }
K(SearchPathW, 6) { std::string p = wtoa(a[0]); return search_path(a[0] ? p.c_str() : nullptr, wtoa(a[1]), wtoa(a[2]), a[3], a[4], a[5], true); }

static void fill_find(u32 p, const VEntry& e, bool cd, bool w) {
    memset(gptr(p), 0, w ? 592 : 320);
    w32(p, cd ? (e.dir ? 0x11 : 0x01) : (e.dir ? 0x10 : 0x20));
    for (int i = 0; i < 3; i++) wr<u64>(p + 4 + 8 * i, ft(e.mtime));
    w32(p + 32, e.size);
    std::string sn = e.name[0] == '.' ? e.name : short_name(e.name);
    if (w) { atow(p + 44, e.name, 260); if (sn != e.name) atow(p + 564, sn, 14); }
    else { gstrcpy(p + 44, e.name, 260); if (sn != e.name) gstrcpy(p + 304, sn, 14); }
}
static bool wild(const char* p, const char* s) {
    for (; *p; p++, s++) {
        if (*p == '*') { while (p[1] == '*') p++; if (!p[1]) return true; for (; *s; s++) if (wild(p + 1, s)) return true; return wild(p + 1, s); }
        if (!*s || (*p != '?' && *p != *s)) return false;
    }
    return !*s;
}
static u32 find_first(const std::string& in, u32 out, bool w) {
    std::string f = vfs_full(in);
    auto s = f.rfind('\\'); std::string dir = f.substr(0, s + 1), pat = lower(f.substr(s + 1));
    if (pat == "*.*") pat = "*";
    bool noext = false;
    if (!in.empty() && in.back() == '.' && pat.find_first_of("*?") != pat.npos) noext = true;
    if (pat.ends_with(".*")) pat.resize(pat.size() - 1);
    auto k = std::make_shared<KFind>(); k->cd = f[0] == 'E';
    VEntry de; bool dex = vfs_stat(dir, de);
    if (dex && dir.size() > 3 && pat == "*") { k->v.push_back({".", true, 0, de.mtime}); k->v.push_back({"..", true, 0, de.mtime}); }
    for (auto& e : vfs_list(dir)) {
        std::string n = lower(e.name);
        if (noext && n.find('.') != n.npos) continue;
        if (wild(pat.c_str(), n.c_str()) || wild(pat.c_str(), lower(short_name(e.name)).c_str())) k->v.push_back(e);
    }
    TRACE("FindFirstFile %s -> %zu", f.c_str(), k->v.size());
    if (k->v.empty()) { set_last_error(dex ? 2 : 3); return -1; }
    fill_find(out, k->v[k->i++], k->cd, w); return h_new(k);
}
static u32 find_next(u32 h, u32 out, bool w) {
    auto* k = h_as<KFind>(h, KObj::Find);
    if (!k || k->i >= k->v.size()) { set_last_error(18); return 0; }
    fill_find(out, k->v[k->i++], k->cd, w); return 1;
}
K(FindFirstFileA, 2) { return find_first(gstr(a[0]), a[1], false); }
K(FindFirstFileW, 2) { return find_first(wtoa(a[0]), a[1], true); }
K(FindFirstFileExA, 6) { return find_first(gstr(a[0]), a[2], false); }
K(FindFirstFileExW, 6) { return find_first(wtoa(a[0]), a[2], true); }
K(FindNextFileA, 2) { return find_next(a[0], a[1], false); }
K(FindNextFileW, 2) { return find_next(a[0], a[1], true); }
K(FindClose, 1) { h_close(a[0]); return 1; }
K(FindFirstChangeNotificationA, 3) { return h_new(std::make_shared<KEvent>(true, false)); }
K(FindNextChangeNotification, 1) { return 1; }
K(FindCloseChangeNotification, 1) { h_close(a[0]); return 1; }

static u32 mk_map(const Args& a, const std::string& n) {
    u32 fh = a[0], prot = a[2], size = a[4];
    return named_create(n, KObj::Mapping, [=]() -> std::shared_ptr<KObj> {
        auto m = std::make_shared<KMap>(); m->size = size;
        if (fh != 0xffffffff) {
            auto* f = h_as<KFile>(fh, KObj::File); if (!f) { set_last_error(6); return nullptr; }
            m->file = h_get(fh); if (!m->size) m->size = vfs_size(f->f);
            m->wr = (prot & 0xff) == 4;
        }
        return m;
    });
}
static std::map<u32, std::pair<std::shared_ptr<KObj>, int>> views;
static u32 map_view(u32 h, u32 off) {
    auto* m = h_as<KMap>(h, KObj::Mapping); if (!m) return 0;
    if (!m->addr) {
        m->addr = vm_alloc(0, m->size + 4096);
        if (!m->addr) return k_err(8);
        if (m->file) { VFile* f = ((KFile*)m->file.get())->f; s64 o = vfs_seek(f, 0, 1); vfs_seek(f, 0, 0); vfs_read(f, gptr(m->addr), m->size); vfs_seek(f, o, 0); }
    }
    auto& v = views[m->addr]; v.first = h_get(h); v.second++;
    return m->addr + off;
}
K(CreateFileMappingA, 6) { return mk_map(a, gstr(a[5])); }
K(CreateFileMappingW, 6) { return mk_map(a, wtoa(a[5])); }
K(OpenFileMappingA, 3) { return named_open(gstr(a[2]), KObj::Mapping); }
K(OpenFileMappingW, 3) { return named_open(wtoa(a[2]), KObj::Mapping); }
K(MapViewOfFile, 5) { return map_view(a[0], a[3]); }
K(MapViewOfFileEx, 6) { return map_view(a[0], a[3]); }
K(UnmapViewOfFile, 1) {
    u32 b, s; if (!vm_query(a[0], b, s)) return 1;
    auto it = views.find(b);
    if (it != views.end()) { ((KMap*)it->second.first.get())->flush(); if (!--it->second.second) views.erase(it); }
    return 1;
}
K(FlushViewOfFile, 2) { u32 b, s; if (vm_query(a[0], b, s)) { auto it = views.find(b); if (it != views.end()) ((KMap*)it->second.first.get())->flush(); } return 1; }

static char drive(const std::string& p) { return !p.empty() ? toupper((u8)p[0]) : vfs_cwd()[0]; }
static u32 dtype(char d) { return d == 'C' || d == 'D' ? 3 : d == 'E' && cd_present() ? 5 : 1; }
K(GetDriveTypeA, 1) { return dtype(drive(gstr(a[0]))); }
K(GetDriveTypeW, 1) { return dtype(drive(wtoa(a[0]))); }
K(GetLogicalDrives, 0) { return 0xc | (cd_present() ? 0x10 : 0); }
static std::string dstr() { std::string s("C:\\\0D:\\\0", 8); if (cd_present()) s.append("E:\\\0", 4); return s; }
K(GetLogicalDriveStringsA, 2) {
    std::string s = dstr();
    if (a[0] < s.size() + 1) return s.size() + 1;
    memcpy(gptr(a[1]), s.c_str(), s.size() + 1); return s.size();
}
K(GetLogicalDriveStringsW, 2) {
    std::string s = dstr();
    if (a[0] < s.size() + 1) return s.size() + 1;
    atow(a[1], s, a[0]); return s.size();
}
static u32 volinfo(const Args& a, char d, bool w) {
    if (d < 'C' || d > 'E') { set_last_error(21); return 0; }
    std::string l = d == 'E' ? cd_label() : d == 'D' ? "GAMES" : "", fs = d == 'E' ? "CDFS" : "FAT32";
    if (w) { atow(a[1], l, a[2]); atow(a[6], fs, a[7]); } else { gstrcpy(a[1], l, a[2]); gstrcpy(a[6], fs, a[7]); }
    if (a[3]) w32(a[3], d == 'E' ? cd_serial() : 0x383b1dfc);
    if (a[4]) w32(a[4], 255); if (a[5]) w32(a[5], d == 'E' ? 4 : 6);
    return 1;
}
K(GetVolumeInformationA, 8) { return volinfo(a, drive(gstr(a[0])), false); }
K(GetVolumeInformationW, 8) { return volinfo(a, drive(wtoa(a[0])), true); }
static void dspace(char d, u32* v) {
    v[0] = 8; v[1] = 512; v[2] = 200000; v[3] = 250000;
    if (d == 'E') { u32 st = 0, len = 0; bool au; cd_track(1, st, len, au); v[0] = 1; v[1] = 2048; v[2] = 0; v[3] = len; }
}
K(GetDiskFreeSpaceA, 5) { u32 v[4]; dspace(drive(gstr(a[0])), v); for (int i = 0; i < 4; i++) if (a[i + 1]) w32(a[i + 1], v[i]); return 1; }
K(GetDiskFreeSpaceW, 5) { u32 v[4]; dspace(drive(wtoa(a[0])), v); for (int i = 0; i < 4; i++) if (a[i + 1]) w32(a[i + 1], v[i]); return 1; }
static u32 dspace_ex(const Args& a, char d) {
    u32 v[4]; dspace(d, v); u64 c = u64(v[0]) * v[1];
    if (a[1]) wr<u64>(a[1], c * v[2]); if (a[2]) wr<u64>(a[2], c * v[3]); if (a[3]) wr<u64>(a[3], c * v[2]);
    return 1;
}
K(GetDiskFreeSpaceExA, 4) { return dspace_ex(a, drive(gstr(a[0]))); }
K(GetDiskFreeSpaceExW, 4) { return dspace_ex(a, drive(wtoa(a[0]))); }

// 16-bit style file API
K(_lopen, 2) {
    VFile* f = vfs_open(gstr(a[0]), (a[1] & 3) && vfs_full(gstr(a[0]))[0] != 'E');
    return f ? k_file_handle(f, gstr(a[0])) : k_err(2, -1);
}
K(_lcreat, 2) { return k_open_file(gstr(a[0]), 0xc0000000, 2); }
K(_lclose, 1) { h_close(a[0]); return 0; }
static u32 lread_(u32 h, u32 b, u32 n) { VFile* f = handle_file(h); return f ? (u32)vfs_read(f, gptr(b), n) : -1; }
static u32 lwrite_(u32 h, u32 b, u32 n) {
    VFile* f = handle_file(h); if (!f) return -1;
    if (!n) { vfs_trunc(f); return 0; }
    return vfs_write(f, gptr(b), n);
}
K(_lread, 3) { return lread_(a[0], a[1], a[2]); }
K(_hread, 3) { return lread_(a[0], a[1], a[2]); }
K(_lwrite, 3) { return lwrite_(a[0], a[1], a[2]); }
K(_hwrite, 3) { return lwrite_(a[0], a[1], a[2]); }
K(_llseek, 3) { VFile* f = handle_file(a[0]); return f ? (u32)vfs_seek(f, a.i(1), a[2]) : -1; }
u32 k_openfile16(const std::string& name, u32 of, u32 mode) {
    std::string p = name; VEntry e;
    if ((mode & 0x8000) && of) p = gstr(of + 8);
    if (!(mode & 0x1200) && !vfs_stat(p, e)) { std::string s = k_search_path(p); if (!s.empty()) p = s; }
    if (of) { memset(gptr(of), 0, 136); w8(of, 136); w8(of + 1, 1); gstrcpy(of + 8, vfs_full(p), 128); }
    auto fail = [&](u32 err) { if (of) w16(of + 2, err); return k_err(err, -1); };
    if (mode & 0x100) return 0;
    if (mode & 0x200) return vfs_delete(p) ? 1 : fail(2);
    if (mode & 0x1000) { u32 h = k_open_file(p, 0xc0000000, 2); return h == 0xffffffff ? fail(cur->last_error) : h; }
    if (!vfs_stat(p, e) || e.dir) return fail(2);
    if (mode & 0x4000) return 1;
    u32 h = k_open_file(p, (mode & 3) ? 0xc0000000 : 0x80000000, 3);
    return h == 0xffffffff ? fail(cur->last_error) : h;
}
K(OpenFile, 3) { return k_openfile16(gstr(a[0]), a[1], a[2]); }

// I/O completion ports (used only by capture filters)
struct KIocp : KObj { std::deque<std::array<u32, 3>> q; };
K(CreateIoCompletionPort, 4) { return a[1] ? a[1] : h_new(std::make_shared<KIocp>()); }
K(PostQueuedCompletionStatus, 4) { auto* p = other<KIocp>(a[0]); if (!p) return k_err(6); p->q.push_back({a[1], a[2], a[3]}); return 1; }
K(GetQueuedCompletionStatus, 5) {
    auto o = h_get(a[0]); auto* p = other<KIocp>(a[0]); if (!p) return k_err(6);
    if (!sched_wait([p] { return !p->q.empty(); }, a[4])) { if (a[3]) w32(a[3], 0); return k_err(258); }
    auto e = p->q.front(); p->q.pop_front();
    w32(a[1], e[0]); w32(a[2], e[1]); w32(a[3], e[2]); return 1;
}

// ---------- modules ----------
static u32 mod_handle(const char* n) {
    if (!n) return g_exe->base;
    Module* m = mod_find(n);
    if (!m) { std::string l = lower(n); if (l.find("kernel32") != l.npos || l.find("user32") != l.npos || l.find("ntdll") != l.npos || l.find("gdi32") != l.npos || l.find("advapi32") != l.npos) m = mod_load(l); }
    if (!m) set_last_error(126);
    return m ? m->base : 0;
}
K(GetModuleHandleA, 1) { return mod_handle(a.s(0)); }
K(GetModuleHandleW, 1) { std::string s = wtoa(a[0]); return mod_handle(a[0] ? s.c_str() : nullptr); }
K(GetModuleFileNameA, 3) { Module* m = mod_at(a[0]); if (!m) return 0; gstrcpy(a[1], m->path, a[2]); return std::min<u32>(m->path.size(), a[2]); }
K(GetModuleFileNameW, 3) { Module* m = mod_at(a[0]); return m ? atow(a[1], m->path, a[2]) : 0; }
static u32 loadlib(const std::string& n, u32 fl) { Module* m = mod_load_ex(n, fl & 0x7fffffff); if (!m) set_last_error(126); return m ? m->base : 0; }
K(LoadLibraryA, 1) { return loadlib(gstr(a[0]), 0); }
K(LoadLibraryW, 1) { return loadlib(wtoa(a[0]), 0); }
K(LoadLibraryExA, 3) { return loadlib(gstr(a[0]), a[2]); }
K(LoadLibraryExW, 3) { return loadlib(wtoa(a[0]), a[2]); }
void mod_free(u32 base);
K(FreeLibrary, 1) { mod_free(a[0]); return 1; }
K(DisableThreadLibraryCalls, 1) { if (a[0]) mod_disable_thread_calls(mod_at(a[0])); return 1; }
K(GetProcAddress, 2) {
    Module* m = mod_at(a[0]); if (!m) return 0;
    u32 r = a[1] < 0x10000 ? mod_proc_ord(m, a[1]) : mod_proc(m, gstr(a[1]));
    if (!r) set_last_error(127); return r;
}

// ---------- process env ----------
static u32 cmdline, cmdlinew, enva, envw;
static std::map<std::string, std::string> env = {{"PATH", "C:\\WINDOWS;C:\\WINDOWS\\COMMAND"}, {"TEMP", "C:\\WINDOWS\\TEMP"}, {"TMP", "C:\\WINDOWS\\TEMP"}, {"windir", "C:\\WINDOWS"}, {"winbootdir", "C:\\WINDOWS"}, {"COMSPEC", "C:\\COMMAND.COM"}};
static void build_env() {
    std::string e; for (auto& [k, v] : env) { e += k + "=" + v; e += '\0'; } e += '\0';
    enva = galloc(e.size()); memcpy(gptr(enva), e.data(), e.size());
    envw = wdup(widen(e));
}
void k_set_cmdline(const std::string& exe, const std::string& c) {
    cmdline = gstrdup(c); cmdlinew = adupw(c);
}
void k_reset_state() { memset(tlsused, 0, sizeof tlsused); named.clear(); apcs.clear(); stdh[0] = 0x10; stdh[1] = 0x14; stdh[2] = 0x18; }
void k_process_init();
void init_kernel() {
    std::string c = vfs_full(cfg.exe); if (c.find(' ') != c.npos) c = "\"" + c + "\""; if (!cfg.args.empty()) c += " " + cfg.args;
    k_set_cmdline(cfg.exe, c);
    build_env();
    k_process_init();
}
static const std::string* env_find(const std::string& n) { for (auto& [k, v] : env) if (lower(k) == lower(n)) return &v; return nullptr; }
std::string k_env_get(const std::string& k) { auto* v = env_find(k); return v ? *v : ""; }
std::string k_expand_env(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%') {
            size_t j = s.find('%', i + 1);
            if (j != s.npos) if (auto* v = env_find(s.substr(i + 1, j - i - 1))) { o += *v; i = j; continue; }
        }
        o += s[i];
    }
    return o;
}
static u32 env_set(const std::string& k, const char* v) {
    for (auto it = env.begin(); it != env.end(); ++it) if (lower(it->first) == lower(k)) { env.erase(it); break; }
    if (v) env[k] = v;
    build_env(); return 1;
}
K(GetCommandLineA, 0) { return cmdline; }
K(GetCommandLineW, 0) { return cmdlinew; }
K(GetEnvironmentStrings, 0) { return enva; }
K(GetEnvironmentStringsA, 0) { return enva; }
K(GetEnvironmentStringsW, 0) { return envw; }
K(FreeEnvironmentStringsA, 1) { return 1; }
K(FreeEnvironmentStringsW, 1) { return 1; }
K(GetEnvironmentVariableA, 3) { auto* v = env_find(gstr(a[0])); return v ? retstr(*v, a[1], a[2]) : k_err(203); }
K(GetEnvironmentVariableW, 3) { auto* v = env_find(wtoa(a[0])); return v ? retwstr(*v, a[1], a[2]) : k_err(203); }
K(SetEnvironmentVariableA, 2) { return env_set(gstr(a[0]), a.s(1)); }
K(SetEnvironmentVariableW, 2) { std::string v = wtoa(a[1]); return env_set(wtoa(a[0]), a[1] ? v.c_str() : nullptr); }
K(ExpandEnvironmentStringsA, 3) { std::string s = k_expand_env(gstr(a[0])); if (s.size() < a[2]) gstrcpy(a[1], s, a[2]); return s.size() + 1; }
K(ExpandEnvironmentStringsW, 3) { std::string s = k_expand_env(wtoa(a[0])); if (s.size() < a[2]) atow(a[1], s, a[2]); return s.size() + 1; }
K(GetComputerNameA, 2) {
    std::string n = "W98"; u32 cap = r32(a[1]);
    if (cap <= n.size()) { w32(a[1], n.size() + 1); return k_err(111); }
    gstrcpy(a[0], n, cap); w32(a[1], n.size()); return 1;
}
K(GetComputerNameW, 2) {
    std::string n = "W98"; u32 cap = r32(a[1]);
    if (cap <= n.size()) { w32(a[1], n.size() + 1); return k_err(111); }
    atow(a[0], n, cap); w32(a[1], n.size()); return 1;
}
K(GetStartupInfoA, 1) { memset(gptr(a[0]), 0, 68); w32(a[0], 68); return 0; }
K(GetStartupInfoW, 1) { memset(gptr(a[0]), 0, 68); w32(a[0], 68); return 0; }
K(GetVersion, 0) { return 0xC0000A04u | (2222u << 16); }
K(GetVersionExA, 1) {
    u32 p = a[0], n = r32(p); memset(gptr(p + 4), 0, std::max<u32>(std::min<u32>(n, 156), 148) - 4);
    w32(p + 4, 4); w32(p + 8, 10); w32(p + 12, 0x040A08AE); w32(p + 16, 1); gstrcpy(p + 20, " A ", 128); return 1;
}
K(GetVersionExW, 1) {
    u32 p = a[0]; memset(gptr(p + 4), 0, 272);
    w32(p + 4, 4); w32(p + 8, 10); w32(p + 12, 0x040A08AE); w32(p + 16, 1); atow(p + 20, " A ", 128); return 1;
}
static u32 errmode;
K(SetErrorMode, 1) { u32 o = errmode; errmode = a[0]; return o; }
K(SetConsoleCtrlHandler, 2) { return 1; }
K(IsDebuggerPresent, 0) { return 0; }
K(IsProcessorFeaturePresent, 1) {
    switch (a[0]) { case 2: case 3: case 8: return 1; }  // cmpxchg8b, mmx, rdtsc: matches CPUID
    return 0;
}
K(DebugBreak, 0) { logf("DebugBreak"); return 0; }
// Some games print the same trace lines every frame; stop logging a line shape after many repeats.
std::string* g_out_tap;  // guest console and debug output, kept for script waits
static void debug_out(const char* s) {
    if (g_out_tap) g_out_tap->append(s).push_back('\n');
    if (!g_verbose) {
        static std::unordered_map<std::string, int> seen;
        std::string shape;
        for (const char* p = s; *p && shape.size() < 80; p++) if (!isdigit((u8)*p)) shape += *p;
        if (seen.size() > 4096) seen.clear();
        int n = ++seen[shape];
        if (n == 200) logf("debug: (further repeats of the next line are hidden; -v shows them)");
        if (n > 200) return;
    }
    logf("debug: %s", s);
}
K(OutputDebugStringA, 1) { debug_out(gstr(a[0])); return 0; }
K(OutputDebugStringW, 1) { logf("debug: %s", wtoa(a[0]).c_str()); return 0; }
K(Beep, 2) { return 1; }
K(GetConsoleMode, 2) { return 0; }
K(SetConsoleMode, 2) { return 0; }
K(SetConsoleTextAttribute, 2) { return 1; }
K(ReadConsoleInputA, 4) { return 0; }
K(PeekConsoleInputA, 4) { if (a[3]) w32(a[3], 0); return 0; }
K(ReadConsoleA, 5) { if (a[3]) w32(a[3], 0); return 0; }
K(GetNumberOfConsoleInputEvents, 2) { if (a[1]) w32(a[1], 0); return 0; }
K(WriteConsoleA, 5) { fwrite(gptr(a[1]), 1, a[2], stderr); if (g_out_tap) g_out_tap->append((char*)gptr(a[1]), a[2]); if (a[3]) w32(a[3], a[2]); return 1; }
K(WriteConsoleW, 5) { std::string s = wtoa(a[1], a[2]); fwrite(s.data(), 1, s.size(), stderr); if (a[3]) w32(a[3], a[2]); return 1; }
K(GetCommState, 2) { return 0; }
K(SetCommState, 2) { return 0; }
K(SetCommTimeouts, 2) { return 0; }
K(GetCommModemStatus, 2) { return 0; }
K(GetCommProperties, 2) { return 0; }
K(EscapeCommFunction, 2) { return 0; }
K(PurgeComm, 2) { return 0; }
KSTUBS(comm, "kernel32.dll",
    {"ClearCommError", 3, 0, 6}, {"GetCommMask", 2, 0, 6}, {"SetCommMask", 2, 0, 6}, {"GetCommTimeouts", 2, 0, 6},
    {"SetupComm", 3, 0, 6}, {"WaitCommEvent", 3, 0, 6}, {"SetCommBreak", 1, 0, 6}, {"ClearCommBreak", 1, 0, 6},
    {"BuildCommDCBA", 2, 0, 87}, {"AllocConsole", 0, 1}, {"FreeConsole", 0, 1}, {"SetConsoleTitleA", 1, 1},
    {"SetThreadExecutionState", 1, 0x80000000}, {"RegisterServiceProcess", 2, 1}, {"SetThreadPriorityBoost", 2, 1},
    {"SetProcessPriorityBoost", 2, 1}, {"SetProcessWorkingSetSize", 3, 1}, {"UTRegister", 7, 0}, {"UTUnRegister", 1, 0},
    {"Heap32ListFirst", 2, 0, 18}, {"Heap32ListNext", 2, 0, 18});

// 16-bit thunk helpers. No 16-bit code runs here, so these only keep callers' stacks sane.
bool g_thunk_refused;
K(ThunkConnect32, 6) { ONCE("ThunkConnect32: 16-bit thunks unavailable"); g_thunk_refused = true; return 0; }
K(MapLS, 1) { return a[0]; }
K(MapSL, 1) { return a[0]; }
K(MapSLFix, 1) { return a[0]; }
K(UnMapLS, 1) { return 0; }
K(UnMapSLFixArray, 2) { return 0; }
static struct ThunkStubs {
    ThunkStubs() {
        ApiFn keep = [](const Args& a) -> u32 { return a.c->r[EAX]; };
        for (auto n : {"SMapLS", "SUnMapLS", "K32Thk1632Prolog", "K32Thk1632Epilog", "FT_Thunk"}) api_def("kernel32.dll", n, 0, keep);
        static std::deque<std::string> names;
        for (int i = 8; i <= 40; i += 4) for (auto p : {"SMapLS_IP_EBP_", "SUnMapLS_IP_EBP_"}) { names.push_back(p + std::to_string(i)); api_def("kernel32.dll", names.back().c_str(), 0, keep); }
        for (int i = 0; i <= 56; i += 4) { names.push_back("FT_Exit" + std::to_string(i)); api_def("kernel32.dll", names.back().c_str(), i / 4, keep); }
    }
} thunk_stubs;

// ---------- time ----------
static void poll_yield() { static u32 n; if ((++n & 63) == 0) sched_yield(); }
K(GetTickCount, 0) { poll_yield(); return now_ms(); }
K(QueryPerformanceFrequency, 1) { wr<u64>(a[0], 1000000); return 1; }
K(QueryPerformanceCounter, 1) { poll_yield(); wr<u64>(a[0], now_us()); return 1; }

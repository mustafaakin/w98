// x86 structured exception handling: RaiseException, RtlUnwind and the top-level filter.
// The dispatcher is a state machine whose state lives on the guest stack. Handlers are entered by
// redirecting the guest CPU, so a handler may leave without returning (MSVC, Delphi, Watcom catch
// blocks all do) and no host frames pile up.
#include "core.h"
#include "cpu/internal.h"
#include <algorithm>

extern bool g_api_redirect;  // core.cpp: the API has set the CPU registers and eip itself

enum : u32 { EX_NONCONT = 1, EX_UNWINDING = 2, EX_EXIT_UNWIND = 4, EX_STACK_INVALID = 8, EX_NESTED = 0x10 };
enum : u32 { D_CONTINUE = 0, D_SEARCH = 1, D_NESTED = 2, D_COLLIDED = 3 };
enum : u32 { END = 0xffffffff };

// CONTEXT offsets
enum : u32 {
    C_FLAGS = 0x00, C_FPU = 0x1c, C_GS = 0x8c, C_FS = 0x90, C_ES = 0x94, C_DS = 0x98,
    C_EDI = 0x9c, C_ESI = 0xa0, C_EBX = 0xa4, C_EDX = 0xa8, C_ECX = 0xac, C_EAX = 0xb0,
    C_EBP = 0xb4, C_EIP = 0xb8, C_CS = 0xbc, C_EFL = 0xc0, C_ESP = 0xc4, C_SS = 0xc8, C_SIZE = 0x2cc,
};
static const u32 reg_off[8] = {C_EAX, C_ECX, C_EDX, C_EBX, C_ESP, C_EBP, C_ESI, C_EDI};

// Dispatcher block on the guest stack.
enum : u32 {
    B_NEXT = 0x00, B_HANDLER = 0x04, B_ESTAB = 0x08,  // wrapper registration record
    B_DISP = 0x10,                                     // dispatcher context
    B_PTRS = 0x18,                                     // EXCEPTION_POINTERS
    B_REC = 0x20,                                      // EXCEPTION_RECORD (0x50)
    B_MODE = 0x70, B_FRAME = 0x74, B_TARGET = 0x78, B_NESTEDF = 0x7c, B_RECP = 0x80, B_RETV = 0x84,
    B_FILTERED = 0x88, B_MAGIC = 0x8c, B_COUNT = 0x90, B_INFILTER = 0x94,
    B_CTX = 0xa0,
    B_FPU0 = B_CTX + 0x2d0,                            // FPU state as captured
    B_SIZE = B_FPU0 + 0x80,
};
constexpr u32 MAGIC = 0x53454842;
enum { M_DISPATCH, M_UNWIND };

static u32 top_filter;
static u32 t_ret, t_nested, t_collide;
static std::map<Thread*, std::vector<u32>> active;

static bool readable(u32 p, u32 n = 4) {
    u32 b, s;
    return p >= 0x10000 && p < 0x80000000 && vm_query(p, b, s) && p + n <= b + s;
}

static void fpu_save(u32 at) {
    Cpu* c = &cur->cpu; x86::Priv keep = *x86::P(c);
    x86::fpu_exec(c, 0, 0xDD, 0x30, at, false);  // fnsave
    *x86::P(c) = keep;
}
static void ctx_capture(u32 ctx, u32 eip, u32 esp) {
    Cpu* c = &cur->cpu; auto* p = x86::P(c);
    memset(gptr(ctx), 0, C_SIZE);
    w32(ctx + C_FLAGS, 0x10007);
    fpu_save(ctx + C_FPU);
    w32(ctx + C_GS, p->seg[5]); w32(ctx + C_FS, p->seg[4]); w32(ctx + C_ES, p->seg[0]);
    w32(ctx + C_DS, p->seg[3]); w32(ctx + C_CS, p->seg[1]); w32(ctx + C_SS, p->seg[2]);
    for (int i = 0; i < 8; i++) w32(ctx + reg_off[i], c->r[i]);
    w32(ctx + C_ESP, esp); w32(ctx + C_EIP, eip); w32(ctx + C_EFL, p->flags);
}
static void ctx_apply(u32 ctx, u32 fpu0) {
    Cpu* c = &cur->cpu; auto* p = x86::P(c);
    if (fpu0 ? memcmp(gptr(ctx + C_FPU), gptr(fpu0), 108) != 0 : (r32(ctx) & 8) != 0) x86::fpu_exec(c, 0, 0xDD, 0x20, ctx + C_FPU, false);
    for (int i = 0; i < 8; i++) c->r[i] = r32(ctx + reg_off[i]);
    c->eip = r32(ctx + C_EIP);
    p->flags = (p->flags & ~x86::F_USER) | (r32(ctx + C_EFL) & x86::F_USER) | 0x202;
    g_api_redirect = true;
}

static std::vector<u32>& stack_of() { return active[cur]; }
static void drop_below(u32 sp) {
    auto& v = stack_of();
    while (!v.empty() && (v.back() < sp || r32(v.back() + B_MAGIC) != MAGIC)) v.pop_back();
}
static u32 finish(u32 b) {
    w32(b + B_MAGIC, 0);
    auto& v = stack_of(); if (!v.empty() && v.back() == b) v.pop_back();
    ctx_apply(b + B_CTX, b + B_FPU0);
    return cur->cpu.r[EAX];
}

static bool frame_ok(u32 f) {
    return !(f & 3) && f >= cur->gstack && f + 8 <= cur->gstack + cur->gstack_size;
}

static std::string describe(u32 rec) {
    u32 code = r32(rec), n = r32(rec + 16);
    char buf[160]; snprintf(buf, sizeof buf, "%08x at %08x", code, r32(rec + 12));
    std::string s = buf;
    auto str = [&](u32 p) -> std::string {
        if (!readable(p, 4)) return "";
        std::string o; for (u32 i = 0; i < 200 && readable(p + i, 1) && r8(p + i); i++) { u8 ch = r8(p + i); if ((ch < 32 && ch != '\n' && ch != '\r' && ch != '\t') || ch >= 0x7f) return ""; o += ch < 32 ? ' ' : ch; }
        return o.size() > 2 ? o : "";
    };
    if (code == 0xE06D7363 && n >= 3) {
        u32 obj = r32(rec + 24), ti = r32(rec + 28);
        if (readable(ti, 16)) {
            u32 cta = r32(ti + 12);
            if (readable(cta, 8)) {
                u32 ct = r32(cta + 4);
                if (readable(ct, 8)) { u32 td = r32(ct + 4); if (readable(td, 16)) s += " " + str(td + 8); }
            }
        }
        if (readable(obj, 16)) {
            std::string m = str(obj);
            if (m.empty()) m = str(r32(obj));
            for (u32 i = 4; i < 16 && m.empty(); i += 4) m = str(r32(obj + i));
            if (!m.empty()) s += " \"" + m + "\"";
        }
    } else if (code == 0x0EEDFADE && n >= 2) {
        u32 obj = r32(rec + 24);
        if (readable(obj, 8)) s += " \"" + str(r32(obj + 4)) + "\"";
    } else {
        for (u32 i = 0; i < std::min<u32>(n, 4); i++) { snprintf(buf, sizeof buf, " %x", r32(rec + 20 + 4 * i)); s += buf; }
    }
    return s;
}

static u32 enter(u32 b, u32 fn, std::initializer_list<u32> args) {
    Cpu* c = &cur->cpu;
    for (int i = 0; i < 8; i++) c->r[i] = r32(b + B_CTX + reg_off[i]);
    u32 sp = (b - 0x40) & ~15u;
    const u32* p = args.end();
    while (p != args.begin()) { sp -= 4; w32(sp, *--p); }
    sp -= 4; w32(sp, t_ret);
    c->r[ESP] = sp; c->eip = fn;
    x86::P(c)->flags &= ~x86::F_DF;
    g_api_redirect = true;
    return c->r[EAX];
}
static u32 call_handler(u32 b, u32 f) {
    w32(b + B_FRAME, f);
    w32(b + B_NEXT, r32(cur->teb));
    w32(b + B_HANDLER, r32(b + B_MODE) == M_UNWIND ? t_collide : t_nested);
    w32(b + B_ESTAB, f);
    w32(b + B_DISP, 0);
    w32(cur->teb, b);
    u32 h = r32(f + 4);
    TRACE("seh: %s frame %08x handler %08x", r32(b + B_MODE) == M_UNWIND ? "unwind" : "dispatch", f, h);
    if (h < 0x10000) fatal("seh: bad handler %08x in frame %08x", h, f);
    return enter(b, h, {r32(b + B_RECP), f, b + B_CTX, b + B_DISP});
}

static u32 unhandled(u32 b) {
    u32 rec = r32(b + B_RECP);
    if (top_filter && !r32(b + B_FILTERED)) {
        w32(b + B_FILTERED, 1); w32(b + B_INFILTER, 1);
        w32(b + B_PTRS, rec); w32(b + B_PTRS + 4, b + B_CTX);
        return enter(b, top_filter, {b + B_PTRS});
    }
    fatal("unhandled exception %s", describe(rec).c_str());
}

static u32 step(u32 b, u32 f) {
    u32 rec = r32(b + B_RECP);
    w32(b + B_COUNT, r32(b + B_COUNT) + 1);
    if (r32(b + B_COUNT) > 100000) fatal("seh: runaway frame chain");
    if (r32(b + B_MODE) == M_UNWIND) {
        u32 target = r32(b + B_TARGET);
        if (f == END || f == target || !f) {
            if (target && f != target) w32(cur->teb, target);
            w32(b + B_CTX + C_EAX, r32(b + B_RETV));
            return finish(b);
        }
        if (!frame_ok(f) || (target && f > target)) {
            logf("seh: RtlUnwind stopped at frame %08x (target %08x)", f, target);
            if (target) w32(cur->teb, target);
            w32(b + B_CTX + C_EAX, r32(b + B_RETV));
            return finish(b);
        }
        return call_handler(b, f);
    }
    if (f == END || !f) return unhandled(b);
    if (!frame_ok(f)) {
        logf("seh: invalid frame %08x", f);
        w32(rec + 4, r32(rec + 4) | EX_STACK_INVALID);
        return unhandled(b);
    }
    return call_handler(b, f);
}

static u32 on_return(const Args& a) {
    u32 sp = a.sp - 4, r = a.c->r[EAX];
    drop_below(sp);
    auto& v = stack_of();
    if (v.empty()) fatal("seh: handler returned with no active dispatch");
    u32 b = v.back();
    if (r32(b + B_INFILTER)) {
        w32(b + B_INFILTER, 0);
        if (r == 0xffffffff) return finish(b);
        return unhandled(b);
    }
    u32 rec = r32(b + B_RECP), f = r32(b + B_FRAME);
    w32(cur->teb, r32(b + B_NEXT));
    if (r32(b + B_MODE) == M_UNWIND) {
        if (r == D_COLLIDED) f = r32(b + B_DISP);
        else if (r != D_SEARCH) logf("seh: unwind handler returned %u", r);
        if (!frame_ok(f)) return step(b, END);
        u32 nx = r32(f);
        w32(cur->teb, nx);
        return step(b, nx);
    }
    switch (r) {
    case D_CONTINUE:
        if (r32(rec + 4) & EX_NONCONT) {
            logf("seh: handler continued noncontinuable exception %s", describe(rec).c_str());
            w32(rec + 8, 0); w32(rec, 0xC0000025); w32(rec + 4, EX_NONCONT); w32(rec + 16, 0);
            return step(b, r32(cur->teb));
        }
        return finish(b);
    case D_SEARCH:
        if ((r32(rec + 4) & EX_NESTED) && f == r32(b + B_NESTEDF)) { w32(rec + 4, r32(rec + 4) & ~EX_NESTED); w32(b + B_NESTEDF, 0); }
        break;
    case D_NESTED:
        w32(rec + 4, r32(rec + 4) | EX_NESTED);
        w32(b + B_NESTEDF, std::max(r32(b + B_NESTEDF), r32(b + B_DISP)));
        break;
    default:
        logf("seh: handler returned invalid disposition %u", r);
    }
    return step(b, r32(f));
}

static void init_thunks() {
    if (t_ret) return;
    t_ret = api_thunk("<seh return>", 0, on_return);
    t_nested = api_thunk("<seh nested>", -1, [](const Args& a) -> u32 {
        if (r32(a[0] + 4) & (EX_UNWINDING | EX_EXIT_UNWIND)) return D_SEARCH;
        w32(a[3], r32(a[1] + 8)); return D_NESTED;
    });
    t_collide = api_thunk("<seh collide>", -1, [](const Args& a) -> u32 {
        if (!(r32(a[0] + 4) & (EX_UNWINDING | EX_EXIT_UNWIND))) return D_SEARCH;
        w32(a[3], r32(a[1] + 8)); return D_COLLIDED;
    });
}

static u32 new_block(u32 sp, u32 mode, u32 eip = 0, u32 esp = 0) {
    init_thunks();
    drop_below(sp);
    u32 b = (sp - 0x40 - B_SIZE) & ~15u;
    if (b < cur->gstack + 0x1000) fatal("seh: stack overflow");
    memset(gptr(b), 0, B_SIZE);
    w32(b + B_MAGIC, MAGIC); w32(b + B_MODE, mode); w32(b + B_RECP, b + B_REC);
    if (esp) ctx_capture(b + B_CTX, eip, esp); else ctx_capture(b + B_CTX, r32(sp), sp + 20);
    memcpy(gptr(b + B_FPU0), gptr(b + B_CTX + C_FPU), 108);
    stack_of().push_back(b);
    return b;
}

API("kernel32.dll", RaiseException, 4) {
    u32 sp = a.sp - 4, code = a[0], flags = a[1], n = std::min<u32>(a[2], 15), args = a[3];
    u32 b = new_block(sp, M_DISPATCH), rec = b + B_REC;
    w32(rec, code); w32(rec + 4, flags & EX_NONCONT); w32(rec + 12, r32(sp));
    if (!args) n = 0;
    w32(rec + 16, n);
    for (u32 i = 0; i < n; i++) w32(rec + 20 + 4 * i, r32(args + 4 * i));
    static int logged;
    if (code == 0x406D1388) {  // MSVC thread naming: harmless without a debugger
        if (r32(cur->teb) == END) return finish(b);
    } else if (logged < 20 || g_verbose) { logged++; logf("exception %s", describe(rec).c_str()); }
    return step(b, r32(cur->teb));
}

API("kernel32.dll", RtlUnwind, 4) {
    u32 sp = a.sp - 4, target = a[0], rec = a[2], rv = a[3];
    u32 b = new_block(sp, M_UNWIND);
    if (!rec) { rec = b + B_REC; w32(rec, 0xC0000027); w32(rec + 12, r32(sp)); }
    w32(b + B_RECP, rec); w32(b + B_TARGET, target); w32(b + B_RETV, rv);
    w32(rec + 4, r32(rec + 4) | EX_UNWINDING | (target ? 0 : EX_EXIT_UNWIND));
    TRACE("seh: RtlUnwind to %08x", target);
    return step(b, r32(cur->teb));
}

API("ntdll.dll", NtContinue, 2) { ctx_apply(a[0], 0); return cur->cpu.r[EAX]; }

API("kernel32.dll", SetUnhandledExceptionFilter, 1) { u32 o = top_filter; top_filter = a[0]; return o; }
API("kernel32.dll", UnhandledExceptionFilter, 1) {
    u32 p = a[0];
    if (p) for (u32 b : stack_of()) if (r32(b + B_RECP) == r32(p)) w32(b + B_FILTERED, 1);
    if (top_filter && p) {
        u32 r = guest_call(top_filter, {p});
        if (r != 0) return r;
    }
    return 1;  // EXCEPTION_EXECUTE_HANDLER
}

// ---- CPU faults ----
static u32 t_fault, f_code, f_addr, f_eip, f_info;
static u32 on_fault(const Args& a) {
    u32 sp = a.sp;  // drop the placeholder return address pushed by the hook
    u32 b = new_block(sp, M_DISPATCH, f_eip, sp), rec = b + B_REC;
    w32(rec, f_code); w32(rec + 12, f_addr);
    if (f_code == CPU_EXC_ACCESS_VIOLATION) { w32(rec + 16, 2); w32(rec + 20, 0); w32(rec + 24, 0xffffffff); }
    if (f_code == CPU_EXC_BREAKPOINT) w32(rec + 16, 1);
    static int logged;
    if (logged < 20 || g_verbose) { logged++; logf("cpu exception %08x at %08x%s", f_code, f_addr, f_code == CPU_EXC_ACCESS_VIOLATION ? (" (int " + std::to_string(f_info) + ")").c_str() : ""); }
    return step(b, r32(cur->teb));
}
static bool cpu_hook(Cpu* c, u32 code, u32 addr) {
    if (!cur || c != &cur->cpu) return false;
    u32 head = r32(cur->teb);
    if (head == END || !frame_ok(head)) return false;
    if (c->r[ESP] < cur->gstack + 0x2000 || c->r[ESP] > cur->gstack + cur->gstack_size) return false;
    if (!t_fault) t_fault = api_thunk("<seh fault>", 0, on_fault);
    f_code = code; f_addr = addr; f_eip = c->eip; f_info = cpu_exception_info;
    c->r[ESP] -= 4; w32(c->r[ESP], addr);
    c->eip = t_fault;
    return true;
}
static struct HookReg { HookReg() { cpu_exception_hook = cpu_hook; } } hookreg;

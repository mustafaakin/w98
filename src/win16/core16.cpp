// Win16 core: selectors, global heap, API dispatch, callbacks, handle mapping, scratch memory.
#include "core16.h"


using namespace k16;

namespace k16 { Task16 task; }

// ================= selectors =================
namespace {
constexpr int NSEL = 8192, FIRST = 0x20;
Seg16 ldt[NSEL];
u16 run_len[NSEL];   // selectors remaining in the run starting here (0 = standalone)
u16 run_head[NSEL];
int next_sel = FIRST;
inline u16 mk(int i) { return u16(i << 3 | 7); }

int find_run(int n) {
    if (n < 1 || n > NSEL - FIRST) return 0;
    for (int pass = 0; pass < 2; pass++) {
        int i = pass ? FIRST : next_sel, end = pass ? std::min(NSEL, next_sel + n) : NSEL;
        while (i + n <= end) {
            int k = 0;
            while (k < n && !ldt[i + k].used) k++;
            if (k == n) { next_sel = i + n >= NSEL - 1 ? FIRST : i + n; return i; }
            i += k + 1;
        }
    }
    return 0;
}
void fill_run(int i, int n, u32 base, u32 size, bool code, bool big) {
    for (int k = 0; k < n; k++) {
        Seg16& s = ldt[i + k];
        u32 off = u32(k) << 16;
        s.base = base + off;
        s.limit = size > off ? size - off - 1 : 0;
        s.code = code; s.big = big; s.used = true;
        run_len[i + k] = n - k; run_head[i + k] = i;
    }
}
void clear_sel(int i) { ldt[i] = Seg16{}; run_len[i] = 0; run_head[i] = 0; }
inline int tiles(u32 size) { return size ? int((u64(size) + 0xffff) >> 16) : 1; }
}

u16 seg_alloc(u32 base, u32 size, bool code) {
    int n = tiles(size), i = find_run(n);
    if (!i) { logf("win16: out of selectors"); return 0; }
    fill_run(i, n, base, size, code, false);
    return mk(i);
}
u16 seg_alloc_n(int n) {
    int i = find_run(n);
    if (!i) return 0;
    for (int k = 0; k < n; k++) { ldt[i + k] = Seg16{}; ldt[i + k].used = true; run_len[i + k] = 1; run_head[i + k] = i + k; }
    return mk(i);
}
Seg16* seg_get(u16 sel) {
    if (!(sel & 4)) return nullptr;
    Seg16* s = &ldt[sel >> 3];
    return s->used ? s : nullptr;
}
void seg_free(u16 sel) {
    if (!seg_get(sel)) return;
    int i = sel >> 3, n = std::max<int>(run_len[i], 1);
    for (int k = 0; k < n; k++) clear_sel(i + k);
}
void seg_set(u16 sel, u32 base, u32 size) {
    Seg16* s = seg_get(sel); if (!s) return;
    int i = sel >> 3, n = std::max<int>(run_len[i], 1);
    if (n > 1 && run_head[i] == i) fill_run(i, n, base, size, s->code, s->big);
    else { s->base = base; s->limit = size ? size - 1 : 0; }
}
u32 lin16(u32 p) {
    u16 sel = p >> 16;
    if (!(sel & 4)) return 0;
    Seg16& s = ldt[sel >> 3];
    return s.used ? s.base + (p & 0xffff) : 0;
}

namespace k16 {
int seg_count(u16 sel) { return seg_get(sel) ? std::max<int>(run_len[sel >> 3], 1) : 0; }
void seg_free_one(u16 sel) {
    if (!seg_get(sel)) return;
    int i = sel >> 3, h = run_head[i];
    for (int k = h; k < i; k++) run_len[k] = i - k;
    int rest = run_len[i] - 1;
    for (int k = 1; k <= rest; k++) run_head[i + k] = i + 1;
    clear_sel(i);
}
u16 seg_clone(u16 sel) {
    int n = seg_count(sel); if (!n) return 0;
    int i = find_run(n); if (!i) return 0;
    for (int k = 0; k < n; k++) { ldt[i + k] = ldt[(sel >> 3) + k]; run_len[i + k] = n - k; run_head[i + k] = i; }
    return mk(i);
}

// ================= global heap =================
static GBlock* gtab[NSEL];

GBlock* gblock(u16 h) {
    if (!seg_get(h)) return nullptr;
    int i = h >> 3;
    return gtab[i] ? gtab[i] : gtab[run_head[i]];
}
static u32 round32(u32 n) { return (n + 31) & ~31u; }
// Backing store for 16-bit blocks. The CPU tolerates accesses anywhere in a 64K window, so
// blocks live in private arenas with 64K of slack at the end and no inline headers.
static std::map<u32, u32> afree, aused;
static u32 arena_alloc(u32 n) {
    n = (n + 64 + 255) & ~255u;
    for (int pass = 0; pass < 2; pass++) {
        auto best = afree.end();
        for (auto it = afree.begin(); it != afree.end(); ++it)
            if (it->second >= n && (best == afree.end() || it->second < best->second)) { best = it; if (it->second == n) break; }
        if (best != afree.end()) {
            u32 p = best->first, l = best->second; afree.erase(best);
            if (l > n) afree[p + n] = l - n;
            aused[p] = n; memset(gptr(p), 0, n); return p;
        }
        u32 sz = std::max<u32>(32 << 20, (n + 0x1ffff) & ~0xffffu), b = vm_alloc(0, sz);
        if (!b) return 0;
        afree[b] = sz - 0x10000;
    }
    return 0;
}
static void arena_free(u32 p) {
    auto it = aused.find(p); if (it == aused.end()) return;
    u32 n = it->second; aused.erase(it);
    auto nx = afree.lower_bound(p);
    if (nx != afree.end() && nx->first == p + n) { n += nx->second; nx = afree.erase(nx); }
    if (nx != afree.begin()) { auto pv = std::prev(nx); if (pv->first + pv->second == p) { pv->second += n; return; } }
    afree[p] = n;
}
static u32 back_alloc(u32 n, u32& cap) {
    cap = std::max(cap, n);
    return arena_alloc(cap);
}
u16 galloc16(u32 size, u16 flags, u16 owner, bool code, u32 cap) {
    if (size > 0x10000000) return 0;
    auto* b = new GBlock;
    b->flags = flags; b->owner = owner; b->cap = cap;
    if (!size && (flags & 2)) { b->discarded = true; b->size = 0; b->base = back_alloc(32, b->cap); }
    else { b->size = round32(std::max<u32>(size, 1)); b->base = back_alloc(b->size, b->cap); }
    if (!b->base) { delete b; return 0; }
    b->sel = seg_alloc(b->base, std::max<u32>(b->size, 1), code);
    if (!b->sel) { arena_free(b->base); delete b; return 0; }
    // Leave room behind larger blocks so GlobalReAlloc can usually keep the selector.
    if (size >= 0x4000 && owner == task.psp && !code && next_sel < NSEL - 64) next_sel += std::min(tiles(size) + 3, 32);
    b->kind = code ? 1 : 0;
    gtab[b->sel >> 3] = b;
    return b->sel;
}
u16 gwrap16(u32 base, u32 size, u16 owner, bool code) {
    u16 sel = seg_alloc(base, size, code); if (!sel) return 0;
    auto* b = new GBlock; b->base = base; b->size = b->cap = size; b->sel = sel; b->owner = owner; b->own = false;
    gtab[sel >> 3] = b; return sel;
}
std::vector<GBlock*> gblocks() {
    std::vector<GBlock*> v;
    for (int i = FIRST; i < NSEL; i++) if (gtab[i]) v.push_back(gtab[i]);
    return v;
}

static u32 dosbase;
u32 dosmem() {
    if (!dosbase) {
        dosbase = vm_alloc(0, 0x110000);
        // Minimal BIOS data area.
        w16(dosbase + 0x410, 0x0027); w16(dosbase + 0x413, 640);
        w16(dosbase + 0x41a, 0x1e); w16(dosbase + 0x41c, 0x1e);
        w8(dosbase + 0x449, 3); w16(dosbase + 0x44a, 80); w16(dosbase + 0x463, 0x3d4);
        w16(dosbase + 0x480, 0x1e); w16(dosbase + 0x482, 0x3e);
        memcpy(gptr(dosbase + 0xffff5), "01/01/98", 8); w8(dosbase + 0xffffe, 0xfc);
    }
    w32(dosbase + 0x46c, u32(now_us() * 182065 / 10000000000ull));
    return dosbase;
}
u32 dos_to_lin(u32 a) { return a < 0x110000 ? dosmem() + a : a; }
u32 lin_to_dos(u32 a) { return dosbase && a >= dosbase && a < dosbase + 0x110000 ? a - dosbase : a; }
}  // namespace k16

u16 gmem_alloc(u32 size, u16 flags) {
    w16_init();
    return galloc16(size, flags, task.psp);
}
void gmem_free(u16 h) {
    GBlock* b = gblock(h); if (!b) return;
    local_drop(b->sel);
    gtab[b->sel >> 3] = nullptr;
    seg_free(b->sel);
    if (b->own) arena_free(b->base);
    delete b;
}
u32 gmem_size(u16 h) { GBlock* b = gblock(h); return b ? b->size : 0; }

u16 gmem_realloc(u16 h, u32 size, u16 flags) {
    GBlock* b = gblock(h); if (!b) return 0;
    if (flags & 0x80) {  // GMEM_MODIFY
        if (flags & 2) b->flags |= 2;
        b->flags = (b->flags & ~0x100) | (flags & 0x100);
        return b->sel;
    }
    if (!size) {
        if (!(flags & 2) && !(b->flags & 2)) return 0;
        b->discarded = true; b->size = 0; return b->sel;
    }
    if (size > 0x10000000) return 0;
    u32 n = round32(size);
    if (n == b->size) return b->sel;
    Seg16* s = seg_get(b->sel);
    bool code = s->code, big = s->big;
    int i = b->sel >> 3, oldn = seg_count(b->sel), newn = tiles(n);
    bool inplace = newn <= oldn;
    if (!inplace && i + newn <= NSEL) {
        inplace = true;
        for (int k = oldn; k < newn; k++) if (ldt[i + k].used) { inplace = false; break; }
    }
    if (!b->own) return 0;
    u32 base = b->base;
    if (n > b->cap) {
        u32 cap = n < 0x10000 && b->kind == 2 ? 0x10000 : 0;
        base = back_alloc(n, cap);
        if (!base) return 0;
        memcpy(gptr(base), gptr(b->base), b->size);
        arena_free(b->base); b->base = base; b->cap = cap;
    } else if (n > b->size) memset(gptr(base + b->size), 0, n - b->size);
    int ni = i;
    if (!inplace) {
        ni = find_run(newn);
        if (!ni) { fill_run(i, oldn, base, b->size, code, big); return 0; }
    }
    gtab[i] = nullptr;
    for (int k = 0; k < oldn; k++) clear_sel(i + k);
    fill_run(ni, newn, base, n, code, big);
    gtab[ni] = b; b->sel = mk(ni); b->size = n; b->discarded = false;
    return b->sel;
}

// ================= API table =================
namespace {
const Spec16 specs[] = {
#include "core16_spec.inc"
};
struct Ent {
    std::string mod, name, sig, full;
    int ord = 0;
    Fn16 fn = nullptr;
    std::function<u32(const A16&)> cb;
    u32 stubval = 0;
    enum { Impl, Stub, Missing, Equate, Var } kind = Impl;
    bool weak = false, cdecl_ = false, regs = false, clock = false, known = false;
    u32 val = 0;
    u8 nargs = 0; u16 bytes = 0; u8 offs[16] = {};
    int trap = -1;
    u64 calls = 0;
};
struct BMod { std::map<int, Ent*> ord; std::unordered_map<std::string, Ent*> name; int next = 0x7000; bool impl = false, spec = false; };
struct Reg {
    std::map<std::string, BMod> mods;
    std::vector<Ent*> traps;
    std::unordered_map<std::string, const Spec16*> spec;
    std::vector<std::pair<std::string, std::pair<int, u32>>> stubs;
};
Reg& R() {
    static Reg* r = [] {
        auto* r = new Reg;
        auto* ret = new Ent; ret->name = ret->full = "<return>"; r->traps.push_back(ret);
        for (auto& s : specs) {
            r->spec[std::string(s.mod) + "." + std::to_string(s.ord)] = &s;
            r->spec.emplace(std::string(s.mod) + "!" + upper(s.name), &s);
            r->mods[s.mod].spec = true;
        }
        return r;
    }();
    return *r;
}
inline int argw(char c) { return c == 'w' || c == 's' ? 2 : c == 'd' ? 8 : 4; }
void set_sig(Ent* e, const char* sig, const Spec16* sp) {
    std::string s = sig ? sig : "";
    e->regs = e->cdecl_ = false;
    while (!s.empty() && (s[0] == '!' || s[0] == '@')) { (s[0] == '!' ? e->regs : e->cdecl_) = true; s.erase(0, 1); }
    if (sp && sp->kind == 'c') e->cdecl_ = true;
    e->sig = s;
    int n = s.size(), off = 0;
    e->nargs = std::min(n, 16);
    for (int k = 0; k < n; k++) {
        int i = e->cdecl_ ? k : n - 1 - k;
        if (i < 16) e->offs[i] = off;
        off += argw(s[i]);
    }
    e->bytes = off;
}
Ent* from_spec(const Spec16* sp) {
    auto* e = new Ent; e->mod = sp->mod; e->name = sp->name; e->ord = sp->ord; e->known = true;
    e->full = e->mod + "." + e->name;
    e->kind = sp->kind == 'e' ? Ent::Equate : sp->kind == 'v' ? Ent::Var : sp->kind == 's' ? Ent::Missing : Ent::Stub;
    e->val = sp->val;
    set_sig(e, sp->sig, sp);
    if (sp->kind == 'R') e->regs = true;
    return e;
}
void put(BMod& m, Ent* e) { m.ord[e->ord] = e; m.name[upper(e->name)] = e; }
Ent* lookup(const std::string& mod, int ord, const std::string& name) {
    auto it = R().mods.find(mod);
    if (it == R().mods.end()) return nullptr;
    BMod& m = it->second;
    if (ord <= 0) {
        if (name.size() > 1 && name[0] == '#') ord = atoi(name.c_str() + 1);
        else {
            auto f = m.name.find(upper(name));
            if (f != m.name.end()) return f->second;
            auto* sp = spec_name(mod, name); if (!sp) return nullptr;
            ord = sp->ord;
        }
    }
    auto f = m.ord.find(ord);
    if (f != m.ord.end()) return f->second;
    auto* sp = spec_ord(mod, ord); if (!sp) return nullptr;
    Ent* e = from_spec(sp); put(m, e); return e;
}
u32 addr_of(Ent* e) {
    if (e->kind == Ent::Equate) return mkseg(0xffff, e->val);
    if (e->kind == Ent::Var) {
        if (e->trap < 0) { u16 s = galloc16(std::max<u32>(e->val, 64), 0); e->trap = s; }
        return mkseg(e->trap, 0);
    }
    if (e->trap < 0) {
        auto& t = R().traps;
        if (t.size() >= 0x4000) fatal("win16: too many entry points");
        e->trap = t.size(); t.push_back(e);
    }
    return mkseg(trap16_sel, e->trap * 4);
}
void reg(const char* mod, int ord, const char* name, const char* sig, Fn16 fn, bool weak) {
    std::string mn = canon_mod(mod);
    BMod& m = R().mods[mn];
    std::string nm = name ? name : "";
    const Spec16* sp = ord > 0 ? spec_ord(mn, ord) : spec_name(mn, nm);
    if (ord <= 0) {
        if (sp) ord = sp->ord;
        else if (auto f = m.name.find(upper(nm)); f != m.name.end()) ord = f->second->ord;
        else ord = m.next++;
    }
    Ent* e;
    auto f = m.ord.find(ord);
    if (f != m.ord.end()) {
        e = f->second;
        if (weak && e->kind == Ent::Impl && !e->weak) return;
    } else { e = new Ent; e->mod = mn; e->ord = ord; }
    e->name = nm.empty() && sp ? sp->name : nm;
    e->full = mn + "." + e->name;
    e->fn = fn; e->kind = Ent::Impl; e->weak = weak; e->known = true; e->cb = nullptr;
    set_sig(e, sig, sp);
    std::string l = lower(e->name);
    e->clock = l == "gettickcount" || l == "getcurrenttime" || l == "timegettime" || l == "getsystemmseccount";
    if (!weak) m.impl = true;
    put(m, e);
    if (sp) m.name[upper(sp->name)] = e;
}
}  // namespace

void api16(const char* mod, int ord, const char* name, const char* sig, Fn16 fn) { reg(mod, ord, name, sig, fn, false); }
void api16_equate(const char* mod, int ord, u16 v) { set_equate(canon_mod(mod), ord, v); }
u32 api16_addr(const char* mod, int ord, const char* name) {
    w16_init();
    Ent* e = lookup(canon_mod(mod), ord, name ? name : "");
    return e ? addr_of(e) : 0;
}
u32 thunk16(const char* name, const char* sig, std::function<u32(const A16&)> fn) {
    w16_init();
    auto* e = new Ent; e->name = e->full = name; e->cb = std::move(fn); e->known = true;
    set_sig(e, sig, nullptr);
    return addr_of(e);
}

namespace k16 {
std::string canon_mod(const std::string& m0) {
    std::string m = upper(m0);
    size_t s = m.find_last_of("\\/:"); if (s != m.npos) m = m.substr(s + 1);
    s = m.find('.'); if (s != m.npos) m.resize(s);
    if (m == "KRNL386" || m == "KRNL286") return "KERNEL";
    if (m == "COMDLG") return "COMMDLG";
    return m;
}
const Spec16* spec_ord(const std::string& mod, int ord) {
    auto& t = R().spec; auto i = t.find(mod + "." + std::to_string(ord)); return i == t.end() ? nullptr : i->second;
}
const Spec16* spec_name(const std::string& mod, const std::string& name) {
    auto& t = R().spec; auto i = t.find(mod + "!" + upper(name)); return i == t.end() ? nullptr : i->second;
}
bool builtin_known(const std::string& mod) { return R().mods.count(mod) > 0; }
bool builtin_has_impl(const std::string& mod) { auto i = R().mods.find(mod); return i != R().mods.end() && i->second.impl; }
void api16_weak(const char* mod, int ord, const char* name, const char* sig, Fn16 fn) { reg(mod, ord, name, sig, fn, true); }
void set_equate(const std::string& mod, int ord, u16 v) {
    BMod& m = R().mods[mod];
    Ent* e = lookup(mod, ord, "");
    if (!e) { e = new Ent; e->mod = mod; e->ord = ord; e->name = "#" + std::to_string(ord); e->full = mod + e->name; put(m, e); }
    e->kind = Ent::Equate; e->val = v;
}
u32 builtin_var(const std::string& mod, int ord) { Ent* e = lookup(mod, ord, ""); return e && e->kind == Ent::Var ? lin16(addr_of(e)) : 0; }
void stub16(const char* mod, std::initializer_list<std::pair<int, u32>> l) {
    for (auto& [o, v] : l) {
        Ent* e = lookup(mod, o, "");
        if (!e || e->kind == Ent::Impl) continue;
        e->kind = Ent::Stub; e->stubval = v; e->weak = true; e->known = true;
    }
}
u32 builtin_import(const std::string& mod, int ord, const std::string& name) {
    Ent* e = lookup(mod, ord, name);
    if (!e) {
        BMod& m = R().mods[mod];
        e = new Ent; e->mod = mod; e->ord = ord > 0 ? ord : m.next++;
        e->name = name.empty() ? "#" + std::to_string(ord) : name;
        e->full = mod + "." + e->name; e->kind = Ent::Missing;
        put(m, e);
    }
    if ((e->kind == Ent::Stub && !e->weak) || e->kind == Ent::Missing) {
        if (e->trap < 0) TRACE("win16: missing import %s.%d %s", mod.c_str(), e->ord, e->name.c_str());
    }
    return addr_of(e);
}
}  // namespace k16

// ================= execution =================
namespace {
std::map<Thread*, Ctx16*> ctxs;
Ctx16* last_ctx;
struct Tr { Ent* e; u32 ret, a[4]; };
Tr tring[64]; u32 tri;
u64 slice_end;
Ctx16* borrower;  // foreign fiber running on the task stack

u16 new_stack() {
    u16 s = galloc16(0x10000, 0, 0);
    u32 b = lin16(mkseg(s, 0));
    w16(b + 0xa, 0x100); w16(b + 0xc, 0xfff0); w16(b + 0xe, 0xfff0);
    return s;
}
Ctx16* make_ctx(Thread* t) {
    auto* x = new Ctx16; x->t = t;
    cpu_init(&x->fpu); x->c.fpu = &x->fpu;
    ctxs[t] = x; return x;
}
void ensure_stack(Ctx16* x) {
    if (x->c.s[S_SS] && seg_get(x->c.s[S_SS])) return;
    if (!x->stack) x->stack = new_stack();
    x->c.s[S_SS] = x->stack; x->c.r[ESP] = 0xfff0;
    x->c.s[S_DS] = task.hinst ? task.hinst : x->stack;
}

struct Mark { size_t n; u32 used; };
Mark mark(Ctx16* x) { return {x->tmp.size(), x->tmp.empty() ? 0 : x->tmp.back().used}; }
void release(Ctx16* x, Mark m) {
    while (x->tmp.size() > m.n && !(m.n == 0 && x->tmp.size() == 1)) {
        auto c = x->tmp.back(); x->tmp.pop_back(); seg_free(c.sel); gfree(c.lin);
    }
    if (!x->tmp.empty()) x->tmp.back().used = m.n ? m.used : 0;
}
struct Scope {
    Ctx16* x; Mark m;
    explicit Scope(Ctx16* x) : x(x), m(mark(x)) { x->scopes++; }
    ~Scope() { x->scopes--; release(x, m); }
};
inline u32 conv(char k, u32 p) {
    switch (k) {
    case 'w': return r16(p);
    case 's': return u32(s32(s16(r16(p))));
    case 'p': return lin16(r32(p));
    case 'z': { u32 v = r32(p); return v >> 16 ? lin16(v) : v; }
    default: return r32(p);
    }
}
Ent* cur_ent;
bool trace16;
std::string fmt_args(Ent* e, const A16& a) {
    std::string o; char b[96];
    for (int i = 0; i < e->nargs; i++) {
        if (i) o += ", ";
        char k = e->sig[i];
        if ((k == 'z' || k == 'P') && a.v[i] >= 0x10000) {
            u32 l = k == 'z' ? a.v[i] : lin16(a.v[i]);
            snprintf(b, sizeof b, "\"%.60s\"", gstr(l));
        } else snprintf(b, sizeof b, "%x", a.v[i]);
        o += b;
    }
    return o;
}
void maybe_yield() {
    if (now_us() >= slice_end) { sched_yield(); slice_end = now_us() + 3000; }
}
void wait_borrower(Ctx16* x) {
    // A callback from another fiber is using this stack; let it finish.
    if (borrower && borrower != x && x == task.main) {
        if (!sched_wait([] { return !borrower; }, 2000)) { ONCE("win16: callback blocked on the task stack"); borrower = nullptr; }
    }
}

void dispatch(Ctx16* x, Ent* e) {
    Cpu16* c = &x->c;
    u16 ss = c->s[S_SS], sp = c->r[ESP];
    u32 st = lin16(mkseg(ss, sp));
    if (!st) fatal("win16: bad stack %04x:%04x calling %s", ss, sp, e->full.c_str());
    u32 ret = r32(st);
    A16 a; a.c = c; a.sp = st + 4; a.sig = e->sig.c_str();
    memset(a.v, 0, sizeof a.v);
    for (int i = 0; i < e->nargs; i++) a.v[i] = conv(e->sig[i], a.sp + e->offs[i]);
    tring[tri++ & 63] = {e, ret, {a.v[0], a.v[1], a.v[2], a.v[3]}};
    if (e->kind == Ent::Missing || (e->kind == Ent::Stub && !e->weak && !cfg.lenient))
        fatal("unimplemented win16 import %s.%d %s", e->mod.c_str(), e->ord, e->name.c_str());
    if (e->kind == Ent::Stub && !e->calls) {
        if (e->weak) TRACE("win16 nop %s", e->full.c_str());
        else logf("stub16 %s(%s)", e->full.c_str(), fmt_args(e, a).c_str());
    }
    e->calls++;
    if (cfg.trace || trace16) logf("%s(%s) <- %04x:%04x", e->name.c_str(), fmt_args(e, a).c_str(), ret >> 16, ret & 0xffff);
    const char* prev = cur->in_api; Ent* pe = cur_ent;
    cur->in_api = e->name.c_str(); cur_ent = e;
    x->redirect = false;
    u32 v;
    {
        Scope sc(x);
        v = e->fn ? e->fn(a) : e->cb ? e->cb(a) : e->stubval;
    }
    cur->in_api = prev; cur_ent = pe;
    if (cfg.trace || trace16) logf("  %s = %x", e->name.c_str(), e->regs ? (u32(reg16(c, EDX)) << 16 | reg16(c, EAX)) : v);
    if (x->redirect) { x->redirect = false; return; }
    if (!e->regs) { setreg16(c, EAX, v); setreg16(c, EDX, v >> 16); }
    c->s[S_SS] = ss;
    setreg16(c, ESP, sp + 4 + (e->cdecl_ ? 0 : e->bytes));
    c->s[S_CS] = ret >> 16; c->eip = ret & 0xffff;
    if (e->clock) spin_check(20000);
}
}  // namespace

u32 arg16(const A16& a, int i) {
    // Recompute from the signature; cur_ent may belong to another fiber after a yield.
    bool cd = false;
    if (cur_ent && cur_ent->sig.c_str() == a.sig) cd = cur_ent->cdecl_;
    else
        for (Ent* e : R().traps) if (e->sig.c_str() == a.sig) { cd = e->cdecl_; break; }
    int n = strlen(a.sig), off = 0;
    if (i < 0 || i >= n) return 0;
    if (cd) for (int k = 0; k < i; k++) off += argw(a.sig[k]);
    else for (int k = n - 1; k > i; k--) off += argw(a.sig[k]);
    return argw(a.sig[i]) == 2 ? r16(a.sp + off) : r32(a.sp + off);
}
void api16_redirect() { ctx()->redirect = true; }

namespace k16 {
Ctx16* ctx() {
    if (last_ctx && last_ctx->t == cur) return last_ctx;
    w16_init();
    auto it = ctxs.find(cur);
    Ctx16* x = it != ctxs.end() ? it->second : make_ctx(cur);
    return last_ctx = x;
}
void push16(Cpu16* c, u16 v) { setreg16(c, ESP, c->r[ESP] - 2); w16(stack_lin(c), v); }
u16 pop16(Cpu16* c) { u16 v = r16(stack_lin(c)); setreg16(c, ESP, c->r[ESP] + 2); return v; }

void run16(Ctx16* x) {
    Cpu16* c = &x->c;
    for (;;) {
        int i = cpu16_run(c, 300000);
        if (i == CPU_BUDGET) {
            maybe_yield();
            wait_borrower(x);
            continue;
        }
        if (i == 0) return;
        auto& t = R().traps;
        if (i < 0 || i >= int(t.size())) fatal("win16: bad trap %d", i);
        dispatch(x, t[i]);
        if ((tri & 127) == 0) maybe_yield();
        wait_borrower(x);
    }
}
void unwind16(u16 ss, u16 sp) {
    // MFC throws out of window procedures. The abandoned host frames stay parked; forget them here.
    Ctx16* x = ctx();
    while (!x->frames.empty() && x->frames.back().ss == ss && x->frames.back().sp <= sp) {
        x->frames.pop_back();
        ONCE("win16: Throw across a host callback frame");
    }
}
static std::string where(u32 p) {
    Mod16* m = mod_of(p >> 16);
    if (!m) return "";
    for (size_t i = 0; i < m->segs.size(); i++) if (m->segs[i].sel == ((p >> 16) | 1)) {
        char b[64]; snprintf(b, sizeof b, " %s.%zu:%04x", m->name.c_str(), i + 1, p & 0xffff); return b;
    }
    return " " + m->name;
}
void dump16() {
    for (auto& [t, x] : ctxs) {
        Cpu16* c = &x->c; auto* r = c->r;
        if (!c->s[S_CS]) continue;
        fprintf(stderr, "win16 thread %x cs:ip=%04x:%04x%s ss:sp=%04x:%04x ds=%04x es=%04x\n", t ? t->id : 0, c->s[S_CS], c->eip,
                where(mkseg(c->s[S_CS], c->eip)).c_str(), c->s[S_SS], r[ESP] & 0xffff, c->s[S_DS], c->s[S_ES]);
        fprintf(stderr, "  eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x ebp=%08x fl=%04x\n  frames:", r[0], r[1], r[2], r[3], r[6], r[7], r[5], c->eflags);
        u16 bp = r[EBP] & ~1;
        for (int k = 0; k < 12 && bp; k++) {
            u32 l = lin16(mkseg(c->s[S_SS], bp)); if (!l) break;
            u32 f = r32(l + 2);
            fprintf(stderr, " [%04x:%04x%s]", f >> 16, f & 0xffff, where(f).c_str());
            u16 n = r16(l) & ~1; if (n <= bp) break; bp = n;
        }
        fprintf(stderr, "\n");
    }
    fprintf(stderr, "recent win16 calls:\n");
    for (u32 i = 0; i < 40; i++) {
        auto& e = tring[(tri - 40 + i) & 63];
        if (e.e) fprintf(stderr, "  %s(%x, %x, %x, %x) <- %04x:%04x%s\n", e.e->full.c_str(), e.a[0], e.a[1], e.a[2], e.a[3], e.ret >> 16, e.ret & 0xffff, where(e.ret).c_str());
    }
}
void dump16_stats() {
    std::vector<Ent*> v; for (Ent* e : R().traps) if (e->calls) v.push_back(e);
    std::sort(v.begin(), v.end(), [](Ent* a, Ent* b) { return a->calls > b->calls; });
    for (size_t i = 0; i < v.size() && i < 25; i++) fprintf(stderr, "%10llu %s\n", (unsigned long long)v[i]->calls, v[i]->full.c_str());
}
}  // namespace k16

Cpu16* cpu16_cur() { Ctx16* x = ctx(); ensure_stack(x); return &x->c; }

// ================= callbacks =================
namespace {
u16 inst_for(u32 target, Cpu16* c) {
    u16 sel = target >> 16;
    Mod16* m = mod_of(sel);
    if (m && !m->builtin) {
        if (m->autodata && m->hinst) return m->hinst;
    }
    if (task.hinst) return task.hinst;
    return c->s[S_DS] ? c->s[S_DS] : c->s[S_SS];
}
void do_call(u32 target, const u16* w, int n, Cpu16* io, u32* out) {
    Ctx16* x = ctx(); Cpu16* c = &x->c;
    if (!(target >> 16) || !seg_get(target >> 16)) {
        logf("win16: call to invalid address %08x", target);
        if (out) *out = 0;
        return;
    }
    bool outer = x->depth == 0, borrowed = false;
    if (outer && task.pure && task.main && x != task.main) {
        static int mode = g_game.num_opt("w16cbstack", 1);
        if (mode && !borrower && seg_get(task.main->c.s[S_SS])) {
            borrower = x; borrowed = true;
            c->s[S_SS] = task.main->c.s[S_SS]; c->r[ESP] = (task.main->c.r[ESP] - 32) & 0xfffe;
            c->s[S_DS] = task.hinst;
        } else { c->s[S_SS] = 0; }
    }
    ensure_stack(x);
    Cpu16 saved = *c;
    Mark m = mark(x);
    if (io) {
        for (int i = 0; i < 8; i++) if (i != ESP) c->r[i] = io->r[i];
        for (int i = 0; i < 6; i++) if (i != S_SS && i != S_CS) c->s[i] = io->s[i];
        c->eflags = io->eflags;
    } else {
        u16 ds = inst_for(target, c);
        setreg16(c, EAX, ds); c->s[S_DS] = ds; c->s[S_ES] = ds;
        c->eflags = 0x202;
    }
    for (int i = n - 1; i >= 0; i--) push16(c, w[i]);
    x->frames.push_back({c->s[S_SS], u16(c->r[ESP])});
    push16(c, trap16_sel); push16(c, 0);
    c->s[S_CS] = target >> 16; c->eip = target & 0xffff;
    x->depth++; x->scopes++;
    size_t fr = x->frames.size();
    run16(x);
    x->depth--; x->scopes--;
    if (x->frames.size() >= fr) x->frames.resize(fr - 1);
    if (out) *out = u32(reg16(c, EDX)) << 16 | reg16(c, EAX);
    if (io) *io = *c;
    *c = saved;
    if (outer && !x->scopes) release(x, m);
    if (borrowed) { if (borrower == x) borrower = nullptr; c->s[S_SS] = 0; }
}
}  // namespace

u32 call16_raw(u32 target, const u16* w, int n) { u32 r = 0; do_call(target, w, n, nullptr, &r); return r; }
void call16_regs(u32 target, Cpu16& regs, const u16* w, int n) { do_call(target, w, n, &regs, nullptr); }
u32 call16(u32 target, const char* sig, std::initializer_list<u32> args) {
    u16 w[128]; int n = 0;
    int cnt = std::min<int>(strlen(sig), args.size());
    const u32* a = args.begin();
    bool cd = sig[0] == '@';
    if (cd) { sig++; cnt = std::min<int>(strlen(sig), args.size()); }
    for (int k = 0; k < cnt && n < 126; k++) {
        int i = cd ? k : cnt - 1 - k;
        w[n++] = a[i];
        if (argw(sig[i]) > 2) w[n++] = a[i] >> 16;
    }
    return call16_raw(target, w, n);
}

// ================= Win32 bridge =================
static std::unordered_map<u32, std::shared_ptr<std::function<u32(const Args&)>>>& t32() {
    static std::unordered_map<u32, std::shared_ptr<std::function<u32(const Args&)>>> m; return m;
}
u32 thunk32(const char* name, int nargs, std::function<u32(const Args&)> fn) {
    u32 t = api_thunk(name, nargs, [](const Args& a) -> u32 {
        auto it = t32().find(a.c->eip);
        if (it == t32().end()) return 0;
        auto f = it->second;
        if (!w16_active()) return (*f)(a);
        Scope sc(ctx());
        return (*f)(a);
    });
    t32()[t] = std::make_shared<std::function<u32(const Args&)>>(std::move(fn));
    return t;
}
u32 w32api(const char* dll, const char* name, std::initializer_list<u32> args) {
    static std::unordered_map<std::string, u32> cache;
    std::string k; k.reserve(48); k += dll; k += '!'; k += name;
    u32 f;
    auto it = cache.find(k);
    if (it != cache.end()) f = it->second;
    else {
        f = api_find(dll, name);
        if (!f) f = api_find(dll, (std::string(name) + "A").c_str());
        if (!f) logf("win16: no Win32 API %s", k.c_str());
        cache[k] = f;
    }
    if (!f) return 0;
    return guest_call(f, args);
}

// ================= handles =================
namespace {
std::unordered_map<u32, u16> to16;
u32 to32[0x10000];
std::vector<u16> hpool; size_t hnext;
void hpool_init() {
    if (!hpool.empty()) return;
    // Ranges the Win32 side leaves unused, then the gaps between its 4-aligned handles.
    for (u32 h = 0x400; h < 0x1000; h += 4) hpool.push_back(h);
    for (u32 h = 0xf000; h < 0xfff0; h += 4) hpool.push_back(h);
    for (u32 h = 0x1002; h < 0xfff0; h += 4) if (h < 0x2000 || h > 0x2010) hpool.push_back(h);
}
}
u16 h16(u32 h) {
    if (h < 0x10000) return h;
    if (h >= 0xfffffff0) return u16(h);
    auto it = to16.find(h);
    if (it != to16.end()) return it->second;
    hpool_init();
    for (size_t k = 0; k < hpool.size(); k++) {
        u16 v = hpool[hnext]; hnext = (hnext + 1) % hpool.size();
        if (!to32[v]) { to32[v] = h; to16[h] = v; return v; }
    }
    ONCE("win16: handle table full");
    return 0;
}
u32 h32(u16 h) {
    if (to32[h]) return to32[h];
    if (h >= 0xfff0) return 0xffff0000u | h;
    return h;
}
void h16_drop(u32 h) {
    auto it = to16.find(h); if (it == to16.end()) return;
    to32[it->second] = 0; to16.erase(it);
}

// ================= scratch =================
Tmp16 tmp16(u32 size) {
    Ctx16* x = ctx();
    size = (std::max<u32>(size, 1) + 3) & ~3u;
    if (x->tmp.empty() || x->tmp.back().used + size > std::min<u32>(x->tmp.back().size, 0x10000)) {
        u32 cs = std::max<u32>(size, 0x10000);
        u32 l = galloc(cs + 64);
        x->tmp.push_back({l, seg_alloc(l, cs), cs, 0});
    }
    auto& c = x->tmp.back();
    u32 o = c.used; c.used += size;
    memset(gptr(c.lin + o), 0, size);
    return {c.lin + o, mkseg(c.sel, o)};
}
Tmp16 tmp16_str(const std::string& s) {
    Tmp16 t = tmp16(s.size() + 1); memcpy(gptr(t.lin), s.c_str(), s.size() + 1); return t;
}

u32 seg_from_lin(u32 lin) {
    if (lin < 0x10000) return 0;
    for (auto& [t, x] : ctxs) for (auto& c : x->tmp) if (lin >= c.lin && lin < c.lin + c.size) {
        u32 o = lin - c.lin; return mkseg(c.sel + 8 * (o >> 16), o);
    }
    for (int i = FIRST; i < NSEL; i++) if (GBlock* b = gtab[i]) if (b->own && lin >= b->base && lin < b->base + b->size) {
        u32 o = lin - b->base; return mkseg(b->sel + 8 * (o >> 16), o);
    }
    return 0;
}
namespace { struct MapE { u32 base; u16 sel; int refs; }; std::vector<MapE> maps; }
u32 mapls16(u32 lin) {
    if (lin < 0x10000) return lin;
    w16_init();
    if (u32 s = seg_from_lin(lin)) return s;
    u32 base = lin & ~0x7fffu;
    MapE* fr = nullptr;
    for (auto& m : maps) {
        if (m.base == base) { m.refs++; return mkseg(m.sel, lin - base); }
        if (!m.refs && !fr) fr = &m;
    }
    if (!fr) { u16 s = seg_alloc(base, 0x10000); if (!s) return 0; maps.push_back({base, s, 0}); fr = &maps.back(); }
    fr->base = base; fr->refs = 1; seg_set(fr->sel, base, 0x10000);
    return mkseg(fr->sel, lin - base);
}
void unmapls16(u32 p) { for (auto& m : maps) if (m.sel == (p >> 16) && m.refs > 0) { m.refs--; return; } }

// ================= init =================
extern void (*g_dump_hook)(bool);
static bool active;
bool w16_active() { return active; }
u16 w16_hinst() { return task.hinst; }
u16 w16_task() { w16_init(); return task.htask; }
void w16_init() {
    if (active) return;
    active = true;
    trace16 = getenv("W98_TRACE16") != nullptr;
    u32 tb = galloc(0x10000);
    memset(gptr(tb), 0xcb, 0x10000);  // retf, in case anything inspects an entry point
    trap16_sel = seg_alloc(tb, 0x10000, true);
    cpu16_int = int16;
    g_dump_hook = [](bool st) { if (st) dump16_stats(); else dump16(); };
    krnl_init();
    if (!task.pure) task_create(nullptr, cfg.args);
}

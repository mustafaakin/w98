// Standalone harness for the segmented CPU: guest memory, selector table, runtime stubs.
#pragma once
#include "win16/w16.h"
#include "cpu/internal.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>

u8* MEM;
static bool g_expect_fatal = false;
struct FatalErr { std::string msg; };
void fatal(const char* fmt, ...) {
    char b[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (g_expect_fatal) throw FatalErr{b};
    fprintf(stderr, "FATAL: %s\n", b);
    exit(1);
}
void logf(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}

static Seg16 g_segs[8192];
static int g_nextseg = 0x20;
u16 seg_alloc(u32 base, u32 size, bool code) {
    int n = size > 0x10000 ? (size + 0xFFFF) >> 16 : 1, i0 = g_nextseg;
    if (n > 256) n = 1;
    for (int i = 0; i < n; i++) {
        Seg16& s = g_segs[g_nextseg++];
        s.base = base + i * 0x10000; s.limit = size - i * 0x10000 - 1; s.code = code; s.big = false; s.used = true;
    }
    return i0 << 3 | 7;
}
void seg_free(u16 sel) { g_segs[sel >> 3] = Seg16{}; }
Seg16* seg_get(u16 sel) { Seg16* s = &g_segs[sel >> 3]; return s->used ? s : nullptr; }
void seg_set(u16 sel, u32 base, u32 size) { Seg16& s = g_segs[sel >> 3]; s.base = base; s.limit = size - 1; }
u32 lin16(u32 p) { Seg16* s = seg_get(p >> 16); return s ? s->base + (p & 0xFFFF) : 0; }

static void mem_init() {
    void* m = mmap(nullptr, 1ull << 31, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) { perror("mmap"); exit(1); }
    MEM = (u8*)m;
    mprotect(MEM, 0x10000, PROT_NONE);
    trap16_sel = 0xFF;
}

struct Asm {
    std::vector<u8> b;
    template <class... T> Asm& operator()(T... x) { (b.push_back((u8)x), ...); return *this; }
    Asm& d8(u32 v) { b.push_back((u8)v); return *this; }
    Asm& d16(u32 v) { d8(v); return d8(v >> 8); }
    Asm& d32(u32 v) { d16(v); return d16(v >> 16); }
    Asm& d64(u64 v) { d32((u32)v); return d32((u32)(v >> 32)); }
    Asm& trap(int n = 2) { return (*this)(0xEA).d16(n * 4).d16(trap16_sel); }
    void put(u32 a) { memcpy(MEM + a, b.data(), b.size()); }
    size_t here() { return b.size(); }
};

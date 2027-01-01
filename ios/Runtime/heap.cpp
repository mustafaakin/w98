// Per-session heap and in-place reset of the runtime image.
// The runtime's allocations go to a private malloc zone that is destroyed when the session ends.
// Before any static initializer runs, the image's writable data is copied aside. Restoring that copy
// and running the initializers again gives a pristine runtime for the next session.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include <malloc/malloc.h>
#include <new>

extern "C" const mach_header_64 __dso_handle;

// Bookkeeping that must survive a reset lives in its own section.
struct Sec { uint8_t* p; uint8_t* copy; unsigned long n; };
__attribute__((section("__DATA,__w98keep"))) static struct { malloc_zone_t* zone; Sec sec[12]; int nsec; bool ok; } K;

static malloc_zone_t* zone() { if (!K.zone) K.zone = malloc_create_zone(0, 0); return K.zone; }
static void* grab(size_t n) { return malloc_zone_malloc(zone(), n ? n : 1); }
extern "C" void* w98rt_malloc(size_t n) { return grab(n); }
extern "C" void* w98rt_calloc(size_t a, size_t b) { return malloc_zone_calloc(zone(), a, b); }
extern "C" void* w98rt_realloc(void* p, size_t n) {
    if (!p) return grab(n);
    if (K.zone && malloc_zone_from_ptr(p) == K.zone) return malloc_zone_realloc(K.zone, p, n ? n : 1);
    return realloc(p, n);
}

size_t w98rt_heap_release() {
    if (!K.zone) return 0;
    malloc_statistics_t s{}; malloc_zone_statistics(K.zone, &s);
    malloc_destroy_zone(K.zone); K.zone = nullptr;
    return s.size_in_use;
}

void* operator new(size_t n) { void* p = grab(n); if (!p) throw std::bad_alloc(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return grab(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return grab(n); }
void* operator new(size_t n, std::align_val_t a) {
    void* p = malloc_zone_memalign(zone(), size_t(a) < 16 ? 16 : size_t(a), n ? n : 1); if (!p) throw std::bad_alloc(); return p;
}
void* operator new[](size_t n, std::align_val_t a) { return operator new(n, a); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { free(p); }
void operator delete(void* p, std::align_val_t) noexcept { free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { free(p); }
void operator delete(void* p, size_t, std::align_val_t) noexcept { free(p); }
void operator delete[](void* p, size_t, std::align_val_t) noexcept { free(p); }

__attribute__((constructor(101))) static void snapshot() {
    if (K.nsec) return;  // re-run during a reset
    auto* h = &__dso_handle;
    intptr_t slide = 0;
    auto* lc = (const load_command*)(h + 1);
    bool ok = true;
    for (uint32_t i = 0; i < h->ncmds; i++, lc = (const load_command*)((const char*)lc + lc->cmdsize)) {
        if (lc->cmd != LC_SEGMENT_64) continue;
        auto* sg = (const segment_command_64*)lc;
        if (!strcmp(sg->segname, "__TEXT")) slide = intptr_t(h) - intptr_t(sg->vmaddr);
        if (!(sg->initprot & 2) || (sg->flags & SG_READ_ONLY)) continue;
        auto* s = (const section_64*)(sg + 1);
        for (uint32_t j = 0; j < sg->nsects; j++, s++) {
            uint32_t t = s->flags & SECTION_TYPE;
            if (!strncmp(s->sectname, "__w98keep", 16) || !strncmp(s->sectname, "__objc_selrefs", 16)) continue;
            if (t == S_MOD_INIT_FUNC_POINTERS || t == S_NON_LAZY_SYMBOL_POINTERS || t == S_LAZY_SYMBOL_POINTERS) continue;
            // Thread-local storage, Objective-C classes or anything unexpected can't be reset safely.
            if ((t != S_REGULAR && t != S_ZEROFILL) || !strncmp(s->sectname, "__objc", 6) || K.nsec == 12) { ok = false; continue; }
            Sec& c = K.sec[K.nsec++];
            c.p = (uint8_t*)(s->addr + slide); c.n = s->size; c.copy = nullptr;
            if (t == S_REGULAR) { c.copy = (uint8_t*)malloc(c.n); memcpy(c.copy, c.p, c.n); }
        }
    }
    K.ok = ok && K.nsec > 0;
}

bool w98rt_can_reset() { return K.ok; }
void w98rt_reset() {
    for (int i = 0; i < K.nsec; i++) {
        Sec& c = K.sec[i];
        if (c.copy) memcpy(c.p, c.copy, c.n); else memset(c.p, 0, c.n);
    }
    auto* h = &__dso_handle;
    unsigned long n = 0;
    if (auto* o = (uint32_t*)getsectiondata(h, "__TEXT", "__init_offsets", &n))
        for (unsigned long i = 0; i < n / 4; i++) ((void (*)())((char*)h + o[i]))();
    for (const char* seg : {"__DATA_CONST", "__DATA"})
        if (auto* f = (void (**)())getsectiondata(h, seg, "__mod_init_func", &n))
            for (unsigned long i = 0; i < n / 8; i++) f[i]();
}

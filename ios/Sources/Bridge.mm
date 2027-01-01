#import "Bridge.h"
#import <AudioToolbox/AudioToolbox.h>
#include "games.h"
#include "../Runtime/w98rt.h"
#include <atomic>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#import <Metal/Metal.h>
#include <mach-o/getsect.h>
#include <objc/runtime.h>
#include <mutex>
#include <unistd.h>

static NSString* ns(const char* s) {
    return [NSString stringWithUTF8String:s] ?: [NSString stringWithCString:s encoding:NSWindowsCP1252StringEncoding] ?: @"";
}
static NSString* ns(const std::string& s) { return ns(s.c_str()); }

uint64_t WMemoryFootprint(void) {
    task_vm_info_data_t i; mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n) == KERN_SUCCESS ? i.phys_footprint : 0;
}

@implementation WGameInfo {
@public
    GameDef g;
}
#define STR(sel, f) - (NSString*)sel { return ns(g.f); }
STR(ident, id) STR(title, title) STR(exe, exe) STR(alt, alt) STR(disc, disc) STR(gfx, gfx)
STR(controls, controls) STR(status, status) STR(note, note) STR(touch, touch) STR(touch2, touch2)
- (NSInteger)year { return g.year; }
- (NSInteger)num { return g.num; }
- (BOOL)joystick { return g.joystick; }
- (NSArray*)pad { NSMutableArray* a = [NSMutableArray new]; for (auto& p : g.pad) [a addObject:ns(p)]; return a; }
- (NSDictionary*)options { NSMutableDictionary* d = [NSMutableDictionary new]; for (auto& [k, v] : g.opt) d[ns(k)] = ns(v); return d; }
+ (NSArray*)loadFrom:(NSString*)dir {
    NSMutableArray* a = [NSMutableArray new];
    for (auto& g : games_load(dir.UTF8String)) { WGameInfo* i = [WGameInfo new]; i->g = g; [a addObject:i]; }
    return a;
}
@end

@implementation WState
@end

// ---------------------------------------------------------------- audio
typedef void (*Cb)(int16_t*, int);
static struct {
    std::mutex mu;
    AudioUnit unit;
    std::atomic<Cb> cb{nullptr};
    std::atomic<bool> busy{false}, paused{false}, muted{false};
} A;

static OSStatus render(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    int16_t* out = (int16_t*)io->mBuffers[0].mData;
    memset(out, 0, frames * 4);
    A.busy = true;
    Cb cb = A.cb.load();
    if (cb && !A.paused) { cb(out, int(frames)); if (A.muted) memset(out, 0, frames * 4); }
    A.busy = false;
    return noErr;
}
static void audio_stop() {
    std::lock_guard<std::mutex> l(A.mu);
    A.cb = nullptr;
    while (A.busy) usleep(200);
    if (A.unit) { AudioOutputUnitStop(A.unit); AudioUnitUninitialize(A.unit); AudioComponentInstanceDispose(A.unit); A.unit = nullptr; }
}
static void audio_start(Cb cb) {
    std::lock_guard<std::mutex> l(A.mu);
    A.cb = cb;
    if (A.unit) return;
    AudioComponentDescription d{kAudioUnitType_Output, kAudioUnitSubType_RemoteIO, kAudioUnitManufacturer_Apple, 0, 0};
    AudioComponent c = AudioComponentFindNext(nullptr, &d);
    AudioUnit u = nullptr;
    if (!c || AudioComponentInstanceNew(c, &u) != noErr) { fprintf(stderr, "host: no audio output\n"); return; }
    AudioStreamBasicDescription f{};
    f.mSampleRate = 44100; f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    f.mChannelsPerFrame = 2; f.mBitsPerChannel = 16; f.mBytesPerFrame = f.mBytesPerPacket = 4; f.mFramesPerPacket = 1;
    AURenderCallbackStruct rc{render, nullptr};
    OSStatus s = AudioUnitSetProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f);
    if (!s) s = AudioUnitSetProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &rc, sizeof rc);
    if (!s) s = AudioUnitInitialize(u);
    if (!s) s = AudioOutputUnitStart(u);
    if (s) { fprintf(stderr, "host: audio start failed (%d)\n", int(s)); AudioComponentInstanceDispose(u); return; }
    A.unit = u;
}

// ---------------------------------------------------------------- GPU memory of a session
// The runtime never frees most of its Metal resources. Record the ones its own code allocates
// and hand their storage back to the system once the session is over.
static struct { std::mutex mu; NSHashTable* live; uintptr_t lo, hi; } G;
static void track(id r, void* from) {
    uintptr_t a = uintptr_t(from);
    if (!r || a < G.lo || a >= G.hi) return;
    std::lock_guard<std::mutex> l(G.mu);
    [G.live addObject:r];
}
typedef id (*TexFn)(id, SEL, id) __attribute__((ns_returns_retained));
typedef id (*BufFn)(id, SEL, NSUInteger, NSUInteger) __attribute__((ns_returns_retained));
typedef id (*BufBFn)(id, SEL, const void*, NSUInteger, NSUInteger) __attribute__((ns_returns_retained));
static TexFn o_tex; static BufFn o_buf; static BufBFn o_bufb;
__attribute__((ns_returns_retained, disable_tail_calls)) static id h_tex(id s, SEL c, id d) { id r = o_tex(s, c, d); track(r, __builtin_return_address(0)); return r; }
__attribute__((ns_returns_retained, disable_tail_calls)) static id h_buf(id s, SEL c, NSUInteger n, NSUInteger o) { id r = o_buf(s, c, n, o); track(r, __builtin_return_address(0)); return r; }
__attribute__((ns_returns_retained, disable_tail_calls)) static id h_bufb(id s, SEL c, const void* b, NSUInteger n, NSUInteger o) { id r = o_bufb(s, c, b, n, o); track(r, __builtin_return_address(0)); return r; }

static void gpu_begin(void* sym) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        G.live = [NSHashTable weakObjectsHashTable];
        Class k = [MTLCreateSystemDefaultDevice() class];
        auto hook = [&](SEL s, IMP h) -> IMP { Method m = class_getInstanceMethod(k, s); return m ? method_setImplementation(m, h) : nullptr; };
        o_tex = (TexFn)hook(@selector(newTextureWithDescriptor:), (IMP)h_tex);
        o_buf = (BufFn)hook(@selector(newBufferWithLength:options:), (IMP)h_buf);
        o_bufb = (BufBFn)hook(@selector(newBufferWithBytes:length:options:), (IMP)h_bufb);
    });
    Dl_info i;
    if (!dladdr(sym, &i)) return;
    unsigned long n = 0;
    getsegmentdata((const mach_header_64*)i.dli_fbase, "__TEXT", &n);
    G.lo = uintptr_t(i.dli_fbase); G.hi = G.lo + n;
}
static size_t gpu_end() {
    G.lo = G.hi = 0;
    size_t total = 0;
    @autoreleasepool {
        std::lock_guard<std::mutex> l(G.mu);
        for (id<MTLResource> r in G.live.allObjects) {
            if (r.heap || r.storageMode == MTLStorageModeMemoryless) continue;
            total += r.allocatedSize;
            [r setPurgeableState:MTLPurgeableStateEmpty];
        }
        [G.live removeAllObjects];
    }
    return total;
}

// ---------------------------------------------------------------- session
typedef void (^AskFn)(NSString*, NSString*, NSInteger, void (^)(NSInteger));

@interface WSession () {
@public
    const W98Api* api;
    AskFn ask;
    std::atomic<bool> alive, quitting, bg;
    bool paused;
    CAMetalLayer* layer;
    std::atomic<int> warps;
}
@end

static int cb_ask(void* ctx, const char* t, const char* m, unsigned type) {
    WSession* s = (__bridge WSession*)ctx;
    static const int def[] = {1, 1, 3, 6, 6, 4, 2};
    __block int res = type < 7 ? def[type] : 1;
    if (s->quitting) return res;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    NSString *ti = ns(t), *tx = ns(m);
    dispatch_async(dispatch_get_main_queue(), ^{ s->ask(ti, tx, type, ^(NSInteger r) { res = int(r); dispatch_semaphore_signal(sem); }); });
    while (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC))) if (s->quitting) return res;
    return res;
}
static void* g_audio_owner;  // an abandoned session must not touch its successor's audio
static void cb_audio(void* ctx, Cb cb) {
    if (ctx != g_audio_owner) return;
    if (cb) audio_start(cb); else audio_stop();
}
static void cb_warp(void* ctx, float x, float y) {
    WSession* s = (__bridge WSession*)ctx;
    if (s->warps > 2) return;
    s->warps++;
    dispatch_async(dispatch_get_main_queue(), ^{ s->warps--; if (s.onWarp && s->alive) s.onWarp(x, y); });
}

static NSInteger g_used, g_sessions;
static const W98Api* g_idle;   // a finished runtime that can be reset
static std::string g_triggers;
static NSString* slot_path(NSInteger i) {
    return [NSBundle.mainBundle.privateFrameworksPath stringByAppendingFormat:@"/w98rt%ld.framework/w98rt%ld", long(i), long(i)];
}

@implementation WSession
+ (NSInteger)capacity {
    static NSInteger n = -1;
    if (n < 0) { n = 0; while (access(slot_path(n).fileSystemRepresentation, R_OK) == 0) n++; }
    return n;
}
+ (NSInteger)remaining { return g_idle ? NSIntegerMax : self.capacity - g_used; }
+ (void)setTriggers:(NSArray<NSString*>*)t { g_triggers = [t componentsJoinedByString:@"\n"].UTF8String; }
+ (void)setMuted:(BOOL)m { A.muted = m; }

+ (WSession*)startWithArgs:(NSArray<NSString*>*)args layer:(CAMetalLayer*)layer log:(NSString*)log
    width:(NSInteger)w height:(NSInteger)h joystick:(BOOL)joystick ask:(AskFn)ask ended:(void (^)(NSInteger, NSString*))ended {
    const W98Api* api = g_idle; g_idle = nullptr;
    if (api && !api->reset()) api = nullptr;
    if (!api) {
        if (g_used >= self.capacity) return nil;
        void* hd = dlopen(slot_path(g_used++).fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
        W98ApiFn fn = hd ? (W98ApiFn)dlsym(hd, W98RT_SYMBOL) : nullptr;
        api = fn ? fn() : nullptr;
        if (!api || api->abi != W98RT_ABI) { NSLog(@"w98: cannot load runtime: %s", dlerror() ?: "abi"); return nil; }
    }
    NSInteger slot = g_sessions++;

    int fd = open(log.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { fflush(stderr); dup2(fd, 2); close(fd); }
    fprintf(stderr, "w98rt: session %ld, pid %d, footprint %llu MB\n", long(slot + 1), getpid(), WMemoryFootprint() >> 20);
    NSNumber* freeB = nil;
    [[NSURL fileURLWithPath:NSHomeDirectory()] getResourceValue:&freeB forKey:NSURLVolumeAvailableCapacityForImportantUsageKey error:nil];
    fprintf(stderr, "w98rt: %lld MB free on disk\n", freeB.longLongValue >> 20);

    WSession* s = [WSession new];
    s->api = api; s->ask = [ask copy]; s->layer = layer; s->alive = true;
    audio_stop(); g_audio_owner = (__bridge void*)s;
    A.paused = false;
    api->resize(int(w), int(h));
    W98Pad p{joystick, 0, 0, 0}; api->pad(&p);

    gpu_begin((void*)api->run);
    std::string trig = g_triggers; g_triggers.clear();
    std::vector<std::string> a{"w98"};
    for (NSString* x in args) a.push_back(x.UTF8String);
    NSThread* t = [[NSThread alloc] initWithBlock:^{
        std::vector<std::string> v = a; std::vector<char*> c;
        for (auto& x : v) c.push_back(x.data());
        c.push_back(nullptr);
        W98Host host{(__bridge void*)s, (__bridge void*)s->layer, cb_ask, cb_audio, cb_warp, trig.c_str()};
        const char* fatal = "";
        int code = api->run(&host, int(v.size()), c.data(), &fatal);
        s->alive = false;
        bool mine = g_audio_owner == (__bridge void*)s;
        if (mine) fprintf(stderr, "w98rt: released %zu MB of GPU memory\n", gpu_end() >> 20);
        fprintf(stderr, "w98rt: session ended, code %d, footprint %llu MB\n", code, WMemoryFootprint() >> 20);
        NSString* f = ns(fatal ?: "");
        dispatch_async(dispatch_get_main_queue(), ^{ if (mine) g_idle = api; s->layer.drawableSize = CGSizeMake(1, 1); s->layer = nil; s->ask = nil; s.onWarp = nil; ended(code, f); });
    }];
    t.stackSize = 8 << 20; t.qualityOfService = NSQualityOfServiceUserInteractive; t.name = @"w98";
    [t start];
    return s;
}

- (BOOL)running { return alive; }
- (void)ev:(W98Event)e { if (alive) api->event(&e); }
- (void)key:(NSString*)n down:(BOOL)d { if (alive) api->key(n.UTF8String, d); }
- (void)vk:(NSInteger)vk dik:(NSInteger)dik ch:(NSInteger)ch down:(BOOL)d {
    W98Event e{}; e.type = W98RT_KEY; e.vk = int(vk); e.dik = int(dik); e.ch = int(ch); e.down = d; [self ev:e];
}
- (BOOL)macKey:(NSInteger)mac down:(BOOL)d repeat:(BOOL)r ch:(NSInteger)ch {
    W98Event e{}; e.type = W98RT_KEY;
    if (!api->map_key(int(mac), &e.vk, &e.dik)) return NO;
    e.down = d; e.repeat = r;
    if (e.vk == 13 || e.vk == 8 || e.vk == 9 || e.vk == 27) e.ch = e.vk;
    else if (ch >= 32 && ch < 256 && ch != 127 && !(e.vk >= 0x21 && e.vk <= 0x2e) && !(e.vk >= 0x70 && e.vk <= 0x7b) && e.vk < 0xa0) e.ch = int(ch);
    else if (ch >= 32 && ch < 256 && ch != 127 && e.vk >= 0xba) e.ch = int(ch);
    [self ev:e];
    return YES;
}
- (void)moveX:(double)x y:(double)y dx:(double)dx dy:(double)dy { W98Event e{}; e.type = W98RT_MOVE; e.x = x; e.y = y; e.dx = dx; e.dy = dy; [self ev:e]; }
- (void)pointX:(double)x y:(double)y dx:(double)dx dy:(double)dy { W98Event e{}; e.type = W98RT_POINT; e.x = x; e.y = y; e.dx = dx; e.dy = dy; [self ev:e]; }
- (void)mouseContext:(NSInteger)c lazy:(BOOL)l { W98Event e{}; e.type = W98RT_CONTEXT; e.button = int(c); e.down = l; [self ev:e]; }
- (void)button:(NSInteger)b down:(BOOL)d { W98Event e{}; e.type = W98RT_BUTTON; e.button = int(b); e.down = d; [self ev:e]; }
- (void)wheel:(double)n { W98Event e{}; e.type = W98RT_WHEEL; e.dy = n; [self ev:e]; }
- (void)releaseAll { W98Event e{}; e.type = W98RT_RELEASE; [self ev:e]; }
- (void)pad:(BOOL)on x:(double)x y:(double)y buttons:(uint32_t)b { if (!alive) return; W98Pad p{on, float(x), float(y), b}; api->pad(&p); }
- (void)apply { bool p = paused || bg; if (g_audio_owner == (__bridge void*)self) A.paused = p; if (alive) api->pause(p); }
- (void)setPaused:(BOOL)p { paused = p; [self apply]; }
- (void)setBackground:(BOOL)b {
    bg = b; [self apply];
    if (!alive) return;
    api->visible(!b);
    if (b) {
        // Give the guest a moment to reach the pause loop before iOS suspends us.
        for (int i = 0; i < 50 && alive; i++) { W98State st; api->state(&st); if (st.paused) break; usleep(10000); }
    } else {
        std::lock_guard<std::mutex> l(A.mu);
        if (A.unit) AudioOutputUnitStart(A.unit);
    }
}
- (void)resizeW:(NSInteger)w h:(NSInteger)h { if (alive) api->resize(int(w), int(h)); }
- (void)setUpscale:(NSString*)m { if (alive) api->upscale(m.UTF8String); }
- (void)screenshot { if (alive) api->screenshot(); }
- (void)command:(NSString*)c { if (alive) api->command(c.UTF8String); }
- (void)quit { quitting = true; if (alive) api->quit(); }
- (WState*)state {
    W98State st; api->state(&st);
    WState* o = [WState new];
    o.aspect = st.aspect; o.guestW = st.guest_w; o.guestH = st.guest_h; o.frames = st.frames;
    o.cursor = st.cursor; o.paused = st.paused; o.ai = st.ai; o.scene = st.scene; o.sceneSeq = st.scene_seq; o.mouse = st.mouse; o.upscale = ns(st.upscale); o.status = ns(st.status);
    return o;
}
@end

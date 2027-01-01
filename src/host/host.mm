// Native macOS host: AppKit window, CAMetalLayer presentation, input.
#import <Cocoa/Cocoa.h>
#import <GameController/GameController.h>
#import <Metal/Metal.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#include "hostint.h"
#include "front.h"
#include <dlfcn.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

using namespace hgfx;

// Runtime hooks. Weak fallbacks keep the standalone gfx tests linkable.
__attribute__((weak)) void w98_screenshot() {}
__attribute__((weak)) void w98_set_paused(bool) {}
bool dinput_mouse_active();
__attribute__((weak)) bool dinput_mouse_active() { return false; }
bool dinput_mouse_exclusive();
bool dinput_mouse_abs();
__attribute__((weak)) bool dinput_mouse_exclusive() { return false; }
__attribute__((weak)) bool dinput_mouse_abs() { return false; }
int mouse_mode();  // src/mouse.cpp: 1 and 2 mean the game cursor follows the host pointer
__attribute__((weak)) int mouse_mode() { return 0; }

// ---------------------------------------------------------------- state
@class HGDelegate;
@class HGView;

static struct {
    bool dirty = false;

    NSWindow* win;
    NSView* box;       // content view; centers `view` when integer scaling is on
    HGView* view;
    NSUserDefaults* prefs;
    HGDelegate* del;
    CAMetalLayer* layer;
    CATextLayer* hud;
    NSString* title;
    std::string status;
    double hud_until = 0;

    std::vector<HostEvent> ev;
    bool keys[128] = {};
    bool buttons[3] = {};
    bool focused = false;
    bool want_cursor = true, cursor_hidden = false, captured = false;
    bool warped = false, di_mouse = false, di_excl = false, di_abs = false, modal = false;
    enum Grab { GrabAuto, GrabOn, GrabOff } grab = GrabAuto;
    bool paused = false, pause_pending = false, refocus = false;
    bool show_perf = true, integer = false, fs_anim = false;
    int gw = 640, gh = 480;
    float aspect = 4.f / 3;
    bool hint = false;
    double hint_at = 0;
    bool testing = false;
    std::vector<std::string> test;
    double test_at = 0;
    float mx = 0.5f, my = 0.5f;
    double wheel = 0, ax = 0, ay = 0;
    double last_present = 0;
    bool iso = false;
} H;

static double secs() { return CACurrentMediaTime(); }

// ---------------------------------------------------------------- events
static void push(HostEvent e) {
    if (H.paused && e.type != HostEvent::Quit) return;  // the runtime drops these while paused
    e.x = H.mx; e.y = H.my;
    H.ev.push_back(e);
}
static void push_simple(HostEvent::Type t, bool down) {
    HostEvent e{}; e.type = t; e.down = down; push(e);
}

static int fix_iso(int mac) {
    // Apple ISO keyboards swap the key left of '1' and the one right of left shift.
    if (H.iso && mac == 0x0A) return 0x32;
    if (H.iso && mac == 0x32) return 0x0A;
    return mac;
}

static void key_event(int mac, bool down, bool repeat, int ch) {
    int vk, dik;
    if (!map_key(fix_iso(mac), vk, dik)) return;
    if (!down && !H.keys[mac]) return;
    H.keys[mac] = down;
    HostEvent e{};
    e.type = HostEvent::Key; e.vk = vk; e.dik = dik; e.ch = ch; e.down = down; e.repeat = repeat;
    push(e);
}

static void release_all() {
    for (int i = 0; i < 128; i++) if (H.keys[i]) key_event(i, false, false, 0);
    for (int b = 0; b < 3; b++) if (H.buttons[b]) {
        H.buttons[b] = false;
        HostEvent e{}; e.type = HostEvent::MouseButton; e.button = b; push(e);
    }
}

// WM_CHAR value in the guest ANSI code page (1252).
static int to_ansi(unichar c) {
    if (c < 0x80 || (c >= 0xA0 && c <= 0xFF)) return c;
    static const unichar hi[32] = {0x20AC, 0, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17D, 0,
                                   0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0, 0x17E, 0x178};
    for (int i = 0; i < 32; i++) if (hi[i] && hi[i] == c) return 0x80 + i;
    switch (c) {  // Turkish letters missing from cp1252
    case 0x11E: return 'G'; case 0x11F: return 'g';
    case 0x130: return 'I'; case 0x131: return 'i';
    case 0x15E: return 'S'; case 0x15F: return 's';
    }
    return 0;
}

static int char_of(NSEvent* e) {
    switch (e.keyCode) {
    case 0x24: case 0x4C: return 13;
    case 0x33: return 8;
    case 0x30: return 9;
    case 0x35: return 27;
    }
    NSString* s = e.characters;
    if (!s.length) return 0;
    unichar c = [s characterAtIndex:0];
    if (c >= 0xF700 && c <= 0xF8FF) return 0;  // function / arrow keys
    if (c == 0x7f) return 0;
    return to_ansi(c);
}

// ---------------------------------------------------------------- window helpers
static bool wants_grab() {
    if (H.grab == H.GrabOn) return true;
    if (H.grab == H.GrabOff) return false;
    if (H.di_abs) return false;
    return H.di_excl || (!H.want_cursor && (H.di_mouse || H.warped));
}

static void associate(bool on) { if (!H.testing) CGAssociateMouseAndMouseCursorPosition(on); }

static void warp_to(float nx, float ny) {
    NSSize b = ((NSView*)H.view).bounds.size;
    VRect r = fit(int(b.width), int(b.height), core_aspect());
    NSPoint p = [(NSView*)H.view convertPoint:NSMakePoint(r.x + nx * r.w, b.height - (r.y + ny * r.h)) toView:nil];
    p = [H.win convertPointToScreen:p];
    CGFloat top = NSScreen.screens.firstObject.frame.size.height;
    if (!H.testing) CGWarpMouseCursorPosition(CGPointMake(p.x, top - p.y));
    associate(!H.captured);
}

static void show_hud(NSString* s, double dur = 2.0);
static bool ov_wants_cursor();  // overlay.inc
static bool ov_is_open();
static void ov_layout();
static void ov_toggle(bool pad);

static void update_cursor() {
    if (!H.win) return;
    bool live = H.focused && !H.paused && !H.modal && !ov_is_open();
    bool grab = live && wants_grab();
    bool hide = live && (grab || ((!H.want_cursor || H.di_abs) && H.grab != H.GrabOff && !ov_wants_cursor()));
    if (hide != H.cursor_hidden) {
        if (!H.testing) { if (hide) [NSCursor hide]; else [NSCursor unhide]; }
        H.cursor_hidden = hide;
    }
    if (grab != H.captured) {
        H.captured = grab;
        H.ax = H.ay = 0;
        if (grab) {
            warp_to(0.5f, 0.5f);  // keep the hidden pointer over the window so clicks land in it
            static bool told;
            if (!told && H.grab == H.GrabAuto) { told = true; if (!H.hint && !H.hud_until) show_hud(@"Mouse captured · ⌘. for the game menu · ⌘G to release", 4); }
        } else associate(true);
        logf("host: mouse %s", grab ? "captured" : "released");
    }
}

static void set_focus(bool f) {
    if (f == H.focused) return;
    H.focused = f;
    if (!f) release_all();
    if (H.paused) H.refocus = true;
    update_cursor();
    push_simple(HostEvent::Focus, f);
}

static NSRect view_rect() {
    NSRect b = H.box.bounds;
    if (!H.integer) return b;
    // Largest whole multiple of the guest resolution, in device pixels.
    CGFloat s = H.win.backingScaleFactor;
    int k = int(std::min(b.size.width * s / H.gw, b.size.height * s / H.gh));
    if (k < 1) return b;
    CGFloat w = H.gw * k / s, h = H.gh * k / s;
    return NSMakeRect(round((b.size.width - w) / 2 * s) / s, round((b.size.height - h) / 2 * s) / s, w, h);
}

static void sync_drawable() {
    if (!H.view || !H.box) return;
    NSView* v = (NSView*)H.view;
    NSRect fr = view_rect();
    if (!NSEqualRects(fr, v.frame)) { v.frame = fr; H.dirty = true; }
    CGFloat s = H.win.backingScaleFactor;
    NSSize b = v.bounds.size;
    H.layer.contentsScale = s;
    CGSize sz = CGSizeMake(std::max(1.0, round(b.width * s)), std::max(1.0, round(b.height * s)));
    if (!CGSizeEqualToSize(sz, H.layer.drawableSize)) { H.layer.drawableSize = sz; H.dirty = true; }
}

static void place_hud() {
    if (!H.hud || H.hud.hidden) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    NSSize b = H.box.bounds.size;
    CGSize z = H.hud.preferredFrameSize;
    CGFloat w = std::min<CGFloat>(ceil(z.width) + 28, b.width - 24), h = ceil(z.height) + 12;
    H.hud.frame = CGRectMake(round((b.width - w) / 2), b.height - h - 16, w, h);
    [CATransaction commit];
}

static void show_hud(NSString* s, double dur) {
    if (!H.hud) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    H.hud.string = s;
    H.hud.contentsScale = H.win.backingScaleFactor;
    H.hud.hidden = NO;
    [CATransaction commit];
    place_hud();
    H.hud_until = dur > 0 ? secs() + dur : 0;
}

static void hide_hud() {
    H.hud_until = 0;
    if (H.paused && !ov_is_open()) show_hud(@"Paused · ⌘P to resume", 0);
    else H.hud.hidden = YES;
}

static void present_now();

static bool is_fs() { return H.win.styleMask & NSWindowStyleMaskFullScreen; }
static void toggle_fs() { [H.win toggleFullScreen:nil]; }

struct UpChoice { const char* id; const char* name; };
static const UpChoice kUp[] = {{"off", "Off"}, {"sharp", "Sharp"}, {"auto", "Auto"}, {"ai", "AI"}};
static NSString* up_label(const std::string& m) {
    for (auto& u : kUp) if (m == u.id) return @(u.name);
    return @(m.c_str());
}
static void cycle_upscale() {
    show_hud([@"Upscaler: " stringByAppendingString:up_label(core_cycle_upscale())]);
    H.dirty = true;
}
static void choose_upscale(int i) {
    std::string m = kUp[i].id;
    if (m == "ai" && !ai_available()) { show_hud(@"AI upscaler unavailable"); return; }
    set_upscale(m);
    cfg.upscale = m;
    logf("host: upscale %s", m.c_str());
    show_hud([@"Upscaler: " stringByAppendingString:up_label(m)]);
    H.dirty = true;
}

static NSString* shots_dir() {
    return [[@(cfg.root.c_str()) stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"shots"];
}

static bool write_png(CGImageRef img, NSString* path) {
    CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], CFSTR("public.png"), 1, nullptr);
    if (!d) return false;
    CGImageDestinationAddImage(d, img, nullptr);
    bool ok = CGImageDestinationFinalize(d);
    CFRelease(d);
    return ok;
}

// The runtime only services w98_screenshot() while running, so a paused frame is saved here.
static bool save_paused_shot() {
    std::vector<u32> px; int w, h;
    if (!host_capture(px, w, h)) return false;
    char b[64]; time_t t = time(nullptr); strftime(b, sizeof b, "-%Y%m%d-%H%M%S.png", localtime(&t));
    NSString* path = [shots_dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"%s%s", cfg.id.c_str(), b]];
    mkdir(shots_dir().fileSystemRepresentation, 0755);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(px.data(), w, h, 8, w * 4, cs, (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    CGImageRef img = CGBitmapContextCreateImage(c);
    bool ok = write_png(img, path);
    CGImageRelease(img); CGContextRelease(c); CGColorSpaceRelease(cs);
    if (ok) logf("shot %s %dx%d", path.UTF8String, w, h);
    return ok;
}

static void take_shot() {
    if (!core_has_frame()) { show_hud(@"No frame to capture yet"); return; }
    if (H.paused) { if (!save_paused_shot()) { show_hud(@"Screenshot failed"); return; } }
    else w98_screenshot();
    show_hud(@"Screenshot saved");
}

static void toggle_pause() {
    if (!H.paused && !H.pause_pending) {
        release_all();
        H.pause_pending = true;  // applied after the key releases are delivered
        return;
    }
    H.pause_pending = false;
    if (!H.paused) return;
    H.paused = false;
    w98_set_paused(false);
    logf("host: resumed");
    hide_hud();
    if (H.refocus) { H.refocus = false; push_simple(HostEvent::Focus, H.focused); }
    update_cursor();
}

static void toggle_grab() {
    if (H.paused) return;
    bool on = !H.captured;
    H.grab = on ? H.GrabOn : H.GrabOff;
    // Handing control back to a game that wants capture restores automatic behavior.
    if (on && !H.want_cursor && !H.di_abs && (H.di_mouse || H.warped)) H.grab = H.GrabAuto;
    update_cursor();
    show_hud(H.captured ? @"Mouse captured · ⌘G to release" : @"Mouse released · ⌘G to capture");
}

static void apply_status() {
    H.win.subtitle = H.show_perf ? ([NSString stringWithUTF8String:H.status.c_str()] ?: @"") : @"";
}
static void toggle_perf() {
    H.show_perf = !H.show_perf;
    [H.prefs setBool:H.show_perf forKey:@"host.perf"];
    apply_status();
    show_hud(H.show_perf ? @"Performance info on" : @"Performance info off");
}

static void save_size() {
    if (!H.win || H.fs_anim || is_fs() || (H.testing && !getenv("W98_PREFS"))) return;
    NSSize s = H.box.bounds.size;
    [H.prefs setObject:NSStringFromSize(s) forKey:@"host.size"];
}

static NSSize max_content() {
    NSScreen* sc = H.win.screen ?: NSScreen.mainScreen;
    return [H.win contentRectForFrameRect:sc.visibleFrame].size;
}
static NSSize preset_size(int k) {
    NSSize m = max_content();
    if (k > 0) return NSMakeSize(H.gw * k, H.gh * k);
    VRect r = fit(int(m.width), int(m.height), H.aspect);
    return NSMakeSize(r.w, r.h);
}
static bool preset_fits(int k) {
    NSSize s = preset_size(k), m = max_content();
    return s.width <= m.width && s.height <= m.height;
}
static void set_preset(int k) {
    if (is_fs() || H.fs_anim) return;
    if (!preset_fits(k)) { show_hud(@"That size doesn't fit this screen"); return; }
    NSSize s = preset_size(k);
    NSRect old = H.win.frame, vis = (H.win.screen ?: NSScreen.mainScreen).visibleFrame;
    NSRect f = [H.win frameRectForContentRect:NSMakeRect(0, 0, s.width, s.height)];
    f.origin.x = std::clamp<CGFloat>(round(NSMidX(old) - f.size.width / 2), NSMinX(vis), std::max(NSMinX(vis), NSMaxX(vis) - f.size.width));
    f.origin.y = std::clamp<CGFloat>(round(NSMaxY(old) - f.size.height), NSMinY(vis), std::max(NSMinY(vis), NSMaxY(vis) - f.size.height));
    [H.win setFrame:f display:YES];
    sync_drawable();
    save_size();
    show_hud([NSString stringWithFormat:@"Window %d×%d", int(s.width), int(s.height)]);
}
static void toggle_integer() {
    H.integer = !H.integer;
    [H.prefs setBool:H.integer forKey:@"host.integer"];
    sync_drawable();
    H.dirty = true;
    show_hud(H.integer ? @"Integer scaling on" : @"Integer scaling off");
}

@interface HGHud : CATextLayer
@end
@implementation HGHud
- (void)drawInContext:(CGContextRef)c {
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, 0, self.contentsAreFlipped ? 6 : -6);
    [super drawInContext:c];
    CGContextRestoreGState(c);
}
@end

@interface HGView : NSView
@end
@implementation HGView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }
- (void)keyDown:(NSEvent*)e {}  // handled in host_poll; swallow to avoid beeps
- (void)keyUp:(NSEvent*)e {}
- (void)viewDidChangeBackingProperties { [super viewDidChangeBackingProperties]; sync_drawable(); }
@end

@interface HGBox : NSView
@end
@implementation HGBox
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }
- (void)setFrameSize:(NSSize)s {
    [super setFrameSize:s];
    sync_drawable();
    place_hud();
    ov_layout();
    if (self.inLiveResize) present_now();
}
@end

@interface HGDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate, NSMenuItemValidation>
@end
@implementation HGDelegate
- (BOOL)windowShouldClose:(NSWindow*)w { push_simple(HostEvent::Quit, true); return NO; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)a {
    push_simple(HostEvent::Quit, true);
    return NSTerminateCancel;
}
- (void)windowDidBecomeKey:(NSNotification*)n { set_focus(true); }
- (void)windowDidResignKey:(NSNotification*)n { set_focus(false); }
- (void)windowDidChangeOcclusionState:(NSNotification*)n { H.dirty = true; }
- (void)windowDidResize:(NSNotification*)n { sync_drawable(); H.dirty = true; if (!H.win.inLiveResize) save_size(); }
- (void)windowDidEndLiveResize:(NSNotification*)n { save_size(); }
- (void)windowWillEnterFullScreen:(NSNotification*)n { H.fs_anim = true; }
- (void)windowDidFailToEnterFullScreen:(NSWindow*)w { H.fs_anim = false; }
- (void)windowDidEnterFullScreen:(NSNotification*)n { H.fs_anim = false; sync_drawable(); H.dirty = true; if (H.captured) warp_to(0.5f, 0.5f); }
- (void)windowWillExitFullScreen:(NSNotification*)n { H.fs_anim = true; }
- (void)windowDidExitFullScreen:(NSNotification*)n { H.fs_anim = false; sync_drawable(); H.dirty = true; if (H.captured) warp_to(0.5f, 0.5f); }
- (void)doQuit:(id)s { push_simple(HostEvent::Quit, true); }
- (void)doFull:(id)s { toggle_fs(); }
- (void)doUpscale:(id)s { cycle_upscale(); }
- (void)doSetUpscale:(NSMenuItem*)s { choose_upscale(int(s.tag)); }
- (void)doShot:(id)s { take_shot(); }
- (void)doShowShots:(id)s {
    mkdir(shots_dir().fileSystemRepresentation, 0755);
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:shots_dir()]];
}
- (void)doPause:(id)s { if (ov_is_open()) ov_toggle(false); else toggle_pause(); }
- (void)doMenu:(id)s { ov_toggle(false); }
- (void)doGrab:(id)s { toggle_grab(); }
- (void)doPerf:(id)s { toggle_perf(); }
- (void)doInteger:(id)s { toggle_integer(); }
- (void)doSize:(NSMenuItem*)s { set_preset(int(s.tag)); }
- (BOOL)validateMenuItem:(NSMenuItem*)i {
    SEL a = i.action;
    auto check = [&](bool on) { i.state = on ? NSControlStateValueOn : NSControlStateValueOff; };
    if (a == @selector(doPause:)) i.title = H.paused ? @"Resume" : @"Pause";
    else if (a == @selector(doGrab:)) { i.title = H.captured ? @"Release Mouse" : @"Capture Mouse"; return !H.paused; }
    else if (a == @selector(doPerf:)) check(H.show_perf);
    else if (a == @selector(doInteger:)) check(H.integer);
    else if (a == @selector(doSetUpscale:)) {
        check(upscale_mode() == kUp[i.tag].id);
        if (i.tag == 3) return ai_available();
    } else if (a == @selector(doSize:)) {
        int k = int(i.tag);
        NSSize s = preset_size(k);
        if (k) i.title = [NSString stringWithFormat:@"%d× (%d×%d)", k, int(s.width), int(s.height)];
        check(k && !is_fs() && NSEqualSizes(s, H.box.bounds.size));
        return !is_fs() && preset_fits(k);
    }
    return YES;
}
@end

static NSMenuItem* item(NSMenu* m, NSString* t, SEL a, NSString* k = @"", NSEventModifierFlags f = NSEventModifierFlagCommand, int tag = 0) {
    NSMenuItem* i = [m addItemWithTitle:t action:a keyEquivalent:k];
    i.target = H.del;
    i.keyEquivalentModifierMask = f;
    i.tag = tag;
    return i;
}
static NSMenu* submenu(NSMenu* m, NSString* t) {
    NSMenu* s = [[NSMenu alloc] initWithTitle:t];
    [m addItemWithTitle:t action:nil keyEquivalent:@""].submenu = s;
    return s;
}

static void build_menu() {
    NSMenu* bar = [NSMenu new];
    NSMenu* app = submenu(bar, H.title);
    [app addItemWithTitle:[@"Hide " stringByAppendingString:H.title] action:@selector(hide:) keyEquivalent:@"h"];
    [app addItem:[NSMenuItem separatorItem]];
    item(app, getenv("W98_LAUNCHER") ? @"Quit to Library" : [@"Quit " stringByAppendingString:H.title], @selector(doQuit:), @"q");

    NSMenu* game = submenu(bar, @"Game");
    item(game, @"Game Menu", @selector(doMenu:), @".");
    [game addItem:[NSMenuItem separatorItem]];
    item(game, @"Pause", @selector(doPause:), @"p");
    item(game, @"Capture Mouse", @selector(doGrab:), @"g");
    [game addItem:[NSMenuItem separatorItem]];
    item(game, @"Take Screenshot", @selector(doShot:), @"s");
    item(game, @"Show Screenshots", @selector(doShowShots:));

    NSMenu* view = submenu(bar, @"View");
    item(view, @"Toggle Full Screen", @selector(doFull:), @"f");
    NSMenuItem* alt = item(view, @"Toggle Full Screen", @selector(doFull:), @"f", NSEventModifierFlagCommand | NSEventModifierFlagControl);
    alt.hidden = YES;
    alt.allowsKeyEquivalentWhenHidden = YES;
    NSMenu* size = submenu(view, @"Window Size");
    for (int k = 1; k <= 4; k++) item(size, [NSString stringWithFormat:@"%d×", k], @selector(doSize:), [NSString stringWithFormat:@"%d", k], NSEventModifierFlagCommand, k);
    [size addItem:[NSMenuItem separatorItem]];
    item(size, @"Fit to Screen", @selector(doSize:), @"0");
    item(view, @"Integer Scaling", @selector(doInteger:));
    [view addItem:[NSMenuItem separatorItem]];
    NSMenu* up = submenu(view, @"Upscaler");
    for (int i = 0; i < 4; i++) item(up, @(kUp[i].name), @selector(doSetUpscale:), @"", NSEventModifierFlagCommand, i);
    [up addItem:[NSMenuItem separatorItem]];
    item(up, @"Next Upscaler", @selector(doUpscale:), @"u");
    item(view, @"Show Performance Info", @selector(doPerf:), @"i");

    NSMenu* win = submenu(bar, @"Window");
    [win addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = win;
}

#include "overlay.inc"

static void detect_iso() {
    void* h = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY);
    if (!h) return;
    auto last = (UInt8 (*)())dlsym(h, "LMGetKbdType");
    auto type = (OSType (*)(SInt16))dlsym(h, "KBGetLayoutType");
    if (last && type) H.iso = type(last()) == 'ISO ';
}

static void make_window() {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    H.del = [HGDelegate new];
    NSApp.delegate = H.del;
    build_menu();
    [NSApp finishLaunching];

    const char* suite = getenv("W98_PREFS");
    H.prefs = [[NSUserDefaults alloc] initWithSuiteName:suite ? @(suite) : @"com.w98.prefs"];
    [H.prefs registerDefaults:@{@"host.perf": @YES}];
    H.show_perf = [H.prefs boolForKey:@"host.perf"];
    H.integer = [H.prefs boolForKey:@"host.integer"];
    H.hint = ![H.prefs boolForKey:@"host.menuHintShown"] && !cfg.id.empty();
    if (const char* t = getenv("W98_HOST_TEST")) {
        H.testing = true;
        std::stringstream ss(t); std::string c;
        while (std::getline(ss, c, ';')) H.test.push_back(c);
        H.test_at = secs() + 1.5;
    }

    NSRect vis = NSScreen.mainScreen.visibleFrame;
    CGFloat h = std::min(960.0, floor(vis.size.height * 0.8)), w = floor(h * 4 / 3);
    NSSize saved = NSSizeFromString([H.prefs stringForKey:@"host.size"] ?: @"");
    if (saved.width >= 320 && saved.height >= 240) {
        w = std::min(saved.width, vis.size.width);
        h = std::min(saved.height, vis.size.height - 40);
    }
    H.win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, w, h)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                          backing:NSBackingStoreBuffered defer:NO];
    H.win.releasedWhenClosed = NO;
    H.win.title = H.title;
    H.win.delegate = H.del;
    H.win.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    H.win.acceptsMouseMovedEvents = YES;
    H.win.contentMinSize = NSMakeSize(320, 240);
    H.win.backgroundColor = NSColor.blackColor;
    H.win.tabbingMode = NSWindowTabbingModeDisallowed;

    H.layer = [CAMetalLayer layer];
    H.layer.device = device();
    H.layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    H.layer.framebufferOnly = YES;
    H.layer.opaque = YES;
    H.layer.maximumDrawableCount = 3;
    H.layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    H.layer.colorspace = cs;
    CGColorSpaceRelease(cs);

    HGBox* box = [[HGBox alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    box.wantsLayer = YES;
    box.layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    H.view = [[HGView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    H.view.layer = H.layer;
    H.view.wantsLayer = YES;
    [box addSubview:H.view];
    H.box = box;
    H.win.contentView = box;

    H.hud = [HGHud layer];
    H.hud.font = (__bridge CFTypeRef)[NSFont systemFontOfSize:14 weight:NSFontWeightMedium];
    H.hud.fontSize = 14;
    H.hud.alignmentMode = kCAAlignmentCenter;
    H.hud.truncationMode = kCATruncationEnd;
    H.hud.foregroundColor = CGColorGetConstantColor(kCGColorWhite);
    CGColorRef bg = CGColorCreateGenericGray(0.08, 0.78);
    H.hud.backgroundColor = bg;
    CGColorRelease(bg);
    H.hud.cornerRadius = 8;
    H.hud.zPosition = 10;
    H.hud.hidden = YES;
    [box.layer addSublayer:H.hud];
    ov_install();

    [H.win center];
    [H.win makeKeyAndOrderFront:nil];
    [H.win makeFirstResponder:H.view];
    [NSApp activateIgnoringOtherApps:YES];
    H.hint_at = secs() + 1.0;
    sync_drawable();
    detect_iso();
    (void)GCController.controllers;  // starts discovery
    if (cfg.fullscreen) toggle_fs();
}

// ---------------------------------------------------------------- presentation
static void encode_window(id<MTLCommandBuffer> cb) {
    if (!H.layer) return;
    int gw, gh; core_guest_size(gw, gh);
    if (gw > 0 && gh > 0 && (gw != H.gw || gh != H.gh || H.aspect != core_aspect())) {
        H.gw = gw; H.gh = gh; H.aspect = core_aspect();
        if (H.integer) sync_drawable();
    }
    H.dirty = false;
    H.last_present = secs();
    if (!(H.win.occlusionState & NSWindowOcclusionStateVisible)) return;
    id<CAMetalDrawable> d = [H.layer nextDrawable];
    if (!d) return;
    core_encode(cb, d.texture);
    [cb presentDrawable:d];
}

static void present_now() { if (H.layer) core_redraw(); }

static void display_size(int& w, int& h) {
    sync_drawable();
    CGSize s = H.layer.drawableSize;
    // Before the fullscreen transition completes, report the screen it will occupy.
    if (cfg.fullscreen && !(H.win.styleMask & NSWindowStyleMaskFullScreen) && !core_has_frame()) {
        NSScreen* sc = H.win.screen ?: NSScreen.mainScreen;
        s = CGSizeMake(sc.frame.size.width * sc.backingScaleFactor, sc.frame.size.height * sc.backingScaleFactor);
    }
    w = int(s.width); h = int(s.height);
}

void host_init(const std::string& title, bool headless) {
    PlatformHooks hooks;
    if (!headless) { hooks.present = encode_window; hooks.display_size = display_size; }
    if (!core_init(headless, hooks) || headless) return;
    main_stack([&] {
        @autoreleasepool {
            H.title = [NSString stringWithUTF8String:title.empty() ? "w98" : title.c_str()] ?: @"w98";
            make_window();
        }
    });
}

// ---------------------------------------------------------------- input
static void mouse_pos(NSEvent* e) {
    if (H.captured) return;
    NSSize b = H.view.bounds.size;
    CGFloat s = H.win.backingScaleFactor;
    VRect r = fit(int(b.width * s), int(b.height * s), core_aspect());
    NSPoint p = [H.view convertPoint:e.locationInWindow fromView:nil];
    double x = p.x * s, y = (b.height - p.y) * s;
    H.mx = std::clamp(float((x - r.x) / r.w), 0.f, 1.f);
    H.my = std::clamp(float((y - r.y) / r.h), 0.f, 1.f);
}

static bool in_view(NSEvent* e) {
    return e.window == H.win && NSPointInRect([H.box convertPoint:e.locationInWindow fromView:nil], H.box.bounds);
}

static void modifier(NSEvent* e) {
    struct M { int mac; NSUInteger dev, gen; };
    static const M mods[] = {
        {0x38, 0x02, NSEventModifierFlagShift}, {0x3C, 0x04, NSEventModifierFlagShift},
        {0x3B, 0x01, NSEventModifierFlagControl}, {0x3E, 0x2000, NSEventModifierFlagControl},
        {0x3A, 0x20, NSEventModifierFlagOption}, {0x3D, 0x40, NSEventModifierFlagOption},
    };
    NSUInteger f = e.modifierFlags;
    if (e.keyCode == 0x39) {  // caps lock only reports toggles
        key_event(0x39, true, false, 0);
        key_event(0x39, false, false, 0);
        return;
    }
    for (auto& m : mods) {
        bool down = (f & m.gen) && ((f & 0xffff) ? (f & m.dev) != 0 : m.mac == e.keyCode);
        if (down != H.keys[m.mac]) key_event(m.mac, down, false, 0);
    }
}

// Returns true if the event was consumed.
static bool handle(NSEvent* e) {
    if (int r = ov_event(e); r >= 0) return r;
    switch (e.type) {
    case NSEventTypeKeyDown: {
        NSEventModifierFlags f = e.modifierFlags;
        if (f & NSEventModifierFlagCommand) {
            NSString* c = e.charactersIgnoringModifiers.lowercaseString;
            unichar k = c.length == 1 ? [c characterAtIndex:0] : 0;
            if (!k || !strchr("qfuspgi01234", k)) return e.isARepeat;
            if (e.isARepeat) return true;
            switch (k) {
            case 'q': push_simple(HostEvent::Quit, true); break;
            case 'f': toggle_fs(); break;
            case 'u': cycle_upscale(); break;
            case 's': take_shot(); break;
            case 'p': toggle_pause(); break;
            case 'g': toggle_grab(); break;
            case 'i': toggle_perf(); break;
            default: set_preset(k - '0');
            }
            return true;
        }
        if (e.window != H.win && e.window) return false;
        if (H.paused || H.pause_pending) return true;
        key_event(e.keyCode, true, e.isARepeat, char_of(e));
        return true;
    }
    case NSEventTypeKeyUp:
        key_event(e.keyCode, false, false, 0);
        return true;
    case NSEventTypeFlagsChanged:
        if (!H.paused && !H.pause_pending) modifier(e);
        return false;
    case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged:
    case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged: {
        if (H.paused || H.pause_pending) return false;
        bool any = H.buttons[0] || H.buttons[1] || H.buttons[2];
        if (!H.captured && !any && !in_view(e)) return false;
        NSSize b = H.view.bounds.size;
        VRect r = fit(int(b.width), int(b.height), core_aspect());
        HostEvent ev{};
        ev.type = HostEvent::MouseMove;
        ev.relative = H.captured;
        // Consumers truncate to whole pixels, so carry the remainder.
        int gw, gh; core_guest_size(gw, gh);
        H.ax += e.deltaX * gw / r.w; H.ay += e.deltaY * gh / r.h;
        ev.dx = float(trunc(H.ax)); ev.dy = float(trunc(H.ay));
        H.ax -= ev.dx; H.ay -= ev.dy;
        if (H.captured) {
            H.mx = std::clamp(H.mx + ev.dx / gw, 0.f, 1.f);
            H.my = std::clamp(H.my + ev.dy / gh, 0.f, 1.f);
        } else mouse_pos(e);
        push(ev);
        return false;
    }
    case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown:
    case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp: {
        bool down = e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeOtherMouseDown;
        int b = int(e.buttonNumber);
        if (b > 2 || H.paused || H.pause_pending) return false;
        if (down ? !(H.captured || in_view(e)) : !H.buttons[b]) return false;
        mouse_pos(e);
        H.buttons[b] = down;
        HostEvent ev{};
        ev.type = HostEvent::MouseButton; ev.button = b; ev.down = down;
        push(ev);
        return false;
    }
    case NSEventTypeScrollWheel: {
        if (H.paused || !(H.captured || in_view(e)) || e.momentumPhase != NSEventPhaseNone) return false;
        double d = e.scrollingDeltaY;
        if (e.isDirectionInvertedFromDevice) d = -d;
        H.wheel += e.hasPreciseScrollingDeltas ? d / 20.0 : d;
        int n = int(H.wheel);
        if (n) {
            H.wheel -= n;
            mouse_pos(e);
            HostEvent ev{};
            ev.type = HostEvent::Wheel; ev.dy = float(n);
            push(ev);
        }
        return true;
    }
    default: return false;
    }
}

// W98_HOST_TEST="cmd s;cmd p;up 1;int;state" drives the menu actions for smoke tests.
static void run_test(const std::string& c) {
    if (c.starts_with("cmd ")) {
        NSString* k = @(c.c_str() + 4);
        NSEvent* e = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagCommand
                                     timestamp:0 windowNumber:H.win.windowNumber context:nil characters:k
                   charactersIgnoringModifiers:k isARepeat:NO keyCode:0];
        handle(e);
    } else if (c.starts_with("up ")) choose_upscale(atoi(c.c_str() + 3));
    else if (c == "int") toggle_integer();
    else if (c.starts_with("ov ")) ov_test(c.substr(3));
    else if (c == "focus") set_focus(true);
    else if (c.starts_with("cap ")) {
        auto fn = (CGImageRef (*)(CGRect, uint32_t, uint32_t, uint32_t))dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
        if (CGImageRef im = fn ? fn(CGRectNull, 1 << 3, uint32_t(H.win.windowNumber), 1) : nullptr) { write_png(im, @(c.c_str() + 4)); CGImageRelease(im); }
    }
    NSSize b = H.box.bounds.size, v = H.view.frame.size;
    logf("test [%s] paused=%d captured=%d di=%d cursor=%d focus=%d up=%s win=%.0fx%.0f view=%.0fx%.0f guest=%dx%d sub='%s' hud='%s'",
         c.c_str(), H.paused || H.pause_pending, H.captured, H.di_mouse, H.want_cursor, H.focused, upscale_mode().c_str(),
         b.width, b.height, v.width, v.height, H.gw, H.gh, H.win.subtitle.UTF8String,
         H.hud.hidden ? "" : [(NSString*)H.hud.string UTF8String]);
}

void host_poll(std::vector<HostEvent>& out) {
    if (!H.win) return;
    main_stack([&] {
        @autoreleasepool {
            for (int i = 0; i < 256; i++) {
                NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:NSDate.distantPast
                                                   inMode:NSDefaultRunLoopMode dequeue:YES];
                if (!e) break;
                if (!handle(e)) [NSApp sendEvent:e];
            }
            double now = secs();
            if (H.hud_until && now > H.hud_until) hide_hud();
            if (H.hint && now > H.hint_at && core_has_frame()) {
                H.hint = false;
                [H.prefs setBool:YES forKey:@"host.menuHintShown"];
                ov_hint();
            }
            bool di = dinput_mouse_active();
            int mm = mouse_mode();
            bool ex = dinput_mouse_exclusive(), ab = dinput_mouse_abs() || mm == 1 || mm == 2;
            if (di != H.di_mouse || ex != H.di_excl || ab != H.di_abs) { H.di_mouse = di; H.di_excl = ex; H.di_abs = ab; update_cursor(); }
            if (H.testing && !H.test.empty() && now > H.test_at) {
                std::string c = H.test.front(); H.test.erase(H.test.begin());
                H.test_at = now + 0.5;
                run_test(c);
            }
            ov_tick(now);
            if (H.dirty) present_now();
        }
    });
    out.insert(out.end(), H.ev.begin(), H.ev.end());
    H.ev.clear();
    if (H.pause_pending) {
        H.pause_pending = false;
        H.paused = true;
        w98_set_paused(true);
        logf("host: paused");
        main_stack([&] { @autoreleasepool { update_cursor(); hide_hud(); } });
    }
}

HostPad host_pad() {
    HostPad p;
    if (!H.win) return p;
    main_stack([&] {
        @autoreleasepool {
            GCExtendedGamepad* g = GCController.current.extendedGamepad;
            if (!g) for (GCController* c in GCController.controllers) if ((g = c.extendedGamepad)) break;
            if (!g) return;
            p.on = true;
            p.x = g.leftThumbstick.xAxis.value;
            p.y = -g.leftThumbstick.yAxis.value;  // Windows convention: down is positive
            GCControllerButtonInput* b[14] = {g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder,
                                              g.buttonOptions, g.buttonMenu, g.dpad.up, g.dpad.down, g.dpad.left, g.dpad.right,
                                              g.leftTrigger, g.rightTrigger};
            for (int i = 0; i < 14; i++) if (b[i].pressed) p.buttons |= 1u << i;
            ov_filter_pad(p);
        }
    });
    return p;
}

void host_show_cursor(bool show) {
    if (!H.win) return;
    if (show == H.want_cursor) return;
    main_stack([&] { @autoreleasepool { H.want_cursor = show; if (show) H.warped = false; update_cursor(); } });
}

void host_warp_mouse(float nx, float ny) {
    if (!H.win) return;
    main_stack([&] {
        @autoreleasepool {
            H.mx = std::clamp(nx, 0.f, 1.f);
            H.my = std::clamp(ny, 0.f, 1.f);
            // A game that hides the cursor and recentres it wants relative motion.
            if (!H.want_cursor) H.warped = true;
            if (!H.focused || H.modal || H.grab == H.GrabOff) return;
            update_cursor();
            if (!H.captured) warp_to(H.mx, H.my);
        }
    });
}

int host_ask(const std::string& title, const std::string& text, unsigned type) {
    struct B { const char* t; int r; };
    std::vector<B> bs;
    switch (type) {
    case 1: bs = {{"OK", 1}, {"Cancel", 2}}; break;
    case 2: bs = {{"Abort", 3}, {"Retry", 4}, {"Ignore", 5}}; break;
    case 3: bs = {{"Yes", 6}, {"No", 7}, {"Cancel", 2}}; break;
    case 4: bs = {{"Yes", 6}, {"No", 7}}; break;
    case 5: bs = {{"Retry", 4}, {"Cancel", 2}}; break;
    default: bs = {{"OK", 1}};
    }
    int res = bs[0].r;
    if (!H.win) return res;
    main_stack([&] {
        @autoreleasepool {
            release_all();
            H.modal = true; update_cursor();
            auto str = [](const std::string& s) {
                return [NSString stringWithUTF8String:s.c_str()] ?: [NSString stringWithCString:s.c_str() encoding:NSWindowsCP1252StringEncoding] ?: @"";
            };
            NSAlert* a = [NSAlert new];
            a.messageText = str(title); a.informativeText = str(text);
            for (auto& b : bs) [a addButtonWithTitle:@(b.t)];
            long i = [a runModal] - NSAlertFirstButtonReturn;
            if (i >= 0 && i < long(bs.size())) res = bs[i].r;
            H.modal = false; update_cursor(); H.dirty = true;
        }
    });
    return res;
}

void host_message(const std::string& title, const std::string& text) {
    logf("host: [%s] %s", title.c_str(), text.c_str());
    if (!H.win) return;
    main_stack([&] {
        @autoreleasepool {
            release_all();
            H.modal = true;
            update_cursor();
            auto str = [](const std::string& s) {
                return [NSString stringWithUTF8String:s.c_str()] ?: [NSString stringWithCString:s.c_str() encoding:NSWindowsCP1252StringEncoding] ?: @"";
            };
            NSAlert* a = [NSAlert new];
            a.messageText = str(title);
            a.informativeText = str(text);
            [a runModal];
            H.modal = false;
            update_cursor();
            H.dirty = true;
        }
    });
}

void host_set_status(const std::string& s) {
    if (!H.win || s == H.status) return;
    H.status = s;
    main_stack([&] {
        @autoreleasepool { if (H.show_perf) apply_status(); }
    });
}

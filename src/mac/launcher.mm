// Mac library window: cover grid, details and per-game settings.
#import <GameController/GameController.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#include "mac.h"
#include "package.h"
#include "library.h"
#include "front.h"
#include "games.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <dlfcn.h>
#include <map>
#include <sstream>

using namespace mac;

// ---------------------------------------------------------------- model
namespace {

struct Game {
    GameDef def;
    NSString *id, *title, *gfx, *status, *note, *genre, *hay;
    NSImage *cover, *shot, *glow;
    bool cover_is_shot = false;
    double played = 0;
    std::string missing;   // why the game can't be played; empty when installed
    std::string pkg;       // .w98 file backing this entry
    uint64_t pkg_size = 0;
    bool installed() const { return missing.empty(); }
    bool playable() const { return def.status == "playable"; }
    bool is3d() const { return !game_is_dos(def) && def.gfx != "ddraw" && def.gfx != "gdi" && def.gfx != "dos"; }
};

struct Opt { const char* key; const char* label; std::vector<std::pair<const char*, const char*>> vals; int dflt; bool toggle; };
enum { OFull, OScale, OMsaa, OUp, OSoft, OInterp, OCount };
const Opt kOpts[OCount] = {
    {"fullscreen", "Full Screen", {{"", "Off"}, {"1", "On"}}, 0, true},
    {"scale", "3D Resolution", {{"", "Auto"}, {"1", "1× (Native)"}, {"2", "2×"}, {"3", "3×"}, {"4", "4×"}, {"5", "5×"}, {"6", "6×"}}, 0, false},
    {"msaa", "Anti-Aliasing", {{"1", "Off"}, {"2", "2× MSAA"}, {"4", "4× MSAA"}, {"8", "8× MSAA"}}, 2, false},
    {"upscale", "Upscaler", {{"off", "Off"}, {"sharp", "Sharp"}, {"auto", "Auto"}, {"ai", "AI"}}, 2, false},
    {"soft", "Software Renderer", {{"", "Off"}, {"1", "On"}}, 0, true},
    {"nojit", "CPU", {{"", "JIT"}, {"1", "Interpreter"}}, 0, false},
};

enum Sort { SortCollection, SortTitle, SortYearNew, SortYearOld, SortRecent, SortStatus, SortCount };
const char* kSorts[SortCount] = {"Collection Order", "Title", "Newest First", "Oldest First", "Recently Played", "Playable First"};

struct Cell { int game; NSRect frame, art; int row; bool compact = false; };
struct Header { NSString* text; NSString* detail; CGFloat y; };

NSColor* rgb(int h, CGFloat a = 1) { return [NSColor colorWithSRGBRed:(h >> 16 & 255) / 255.0 green:(h >> 8 & 255) / 255.0 blue:(h & 255) / 255.0 alpha:a]; }
NSColor* kBg() { return rgb(0x15171c); }
NSColor* kPane() { return rgb(0x1c1f26); }
NSColor* kCard() { return rgb(0x252932); }
NSColor* kText() { return rgb(0xf2f3f5); }
NSColor* kDim() { return rgb(0x9aa0ab); }
NSColor* kFaint() { return rgb(0x6b717d); }
NSColor* kAccent() { return rgb(0x3d8bff); }
NSColor* kLine() { return rgb(0xffffff, 0.08); }

NSString* gfx_name(const std::string& g) {
    static std::map<std::string, NSString*> m = {{"glide", @"3dfx Glide"}, {"d3d", @"Direct3D"}, {"ddraw", @"DirectDraw"},
                                                 {"gdi", @"GDI"}, {"dos", @"MS-DOS"}, {"opengl", @"OpenGL"}, {"gl", @"OpenGL"}};
    auto i = m.find(g);
    return i != m.end() ? i->second : g.empty() ? @"Unknown" : S(g);
}
NSString* genre_name(const std::string& g) {
    static std::map<std::string, NSString*> m = {{"race", @"Racing"}, {"action", @"Action"}, {"mouse", @"Mouse"}, {"soccer", @"Sports"}, {"flight", @"Flight"}};
    auto i = m.find(g);
    return i != m.end() ? i->second : S(g).capitalizedString;
}
int status_rank(const std::string& s) {
    static const char* o[] = {"playable", "menus", "boots", "untested", "broken", "blocked"};
    for (int i = 0; i < 6; i++) if (s == o[i]) return i;
    return 3;
}
NSString* status_name(const std::string& s) {
    static NSString* n[] = {@"Playable", @"Menus Only", @"Boots", @"Untested", @"Broken", @"Blocked"};
    return n[status_rank(s)];
}
NSColor* status_color(const std::string& s) {
    static int c[] = {0x34c77b, 0xe8b339, 0xe8893a, 0x8a909c, 0xeb5757, 0xeb5757};
    return rgb(c[status_rank(s)]);
}
NSString* status_blurb(const std::string& s) {
    static NSString* n[] = {@"Runs well from start to finish.", @"Reaches the menus; gameplay may not work yet.",
                            @"Starts up, but doesn't get far yet.", @"This game hasn't been tested yet. It may not run.",
                            @"Known to be broken.", @"Blocked and can't be played right now."};
    return n[status_rank(s)];
}

NSString* ago(double t) {
    double d = NSDate.date.timeIntervalSince1970 - t;
    if (d < 90) return @"Just now";
    if (d < 3600) return [NSString stringWithFormat:@"%d min ago", int(d / 60)];
    if (d < 86400) return [NSString stringWithFormat:@"%d hr ago", int(d / 3600)];
    int days = int(d / 86400);
    if (days == 1) return @"Yesterday";
    if (days < 30) return [NSString stringWithFormat:@"%d days ago", days];
    NSDateFormatter* f = [NSDateFormatter new]; f.dateStyle = NSDateFormatterMediumStyle;
    return [f stringFromDate:[NSDate dateWithTimeIntervalSince1970:t]];
}

// ---------------------------------------------------------------- drawing helpers
NSDictionary* attrs(CGFloat size, NSFontWeight w, NSColor* c, NSTextAlignment al = NSTextAlignmentLeft, bool wrap = false) {
    NSMutableParagraphStyle* p = [NSMutableParagraphStyle new];
    p.alignment = al;
    p.lineBreakMode = wrap ? NSLineBreakByWordWrapping : NSLineBreakByTruncatingTail;
    return @{NSFontAttributeName: [NSFont systemFontOfSize:size weight:w], NSForegroundColorAttributeName: c, NSParagraphStyleAttributeName: p};
}
void text(NSString* s, NSRect r, NSDictionary* a) {
    [s drawWithRect:r options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine attributes:a];
}
CGFloat text_h(NSString* s, CGFloat w, NSDictionary* a) {
    return ceil([s boundingRectWithSize:NSMakeSize(w, 10000) options:NSStringDrawingUsesLineFragmentOrigin attributes:a].size.height);
}
CGFloat text_w(NSString* s, NSDictionary* a) { return ceil([s sizeWithAttributes:a].width); }
void fill(NSRect r, CGFloat rad, NSColor* c) { [c setFill]; [[NSBezierPath bezierPathWithRoundedRect:r xRadius:rad yRadius:rad] fill]; }
void stroke(NSRect r, CGFloat rad, NSColor* c, CGFloat w = 1) {
    NSBezierPath* p = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(r, w / 2, w / 2) xRadius:rad yRadius:rad];
    p.lineWidth = w; [c setStroke]; [p stroke];
}
void image(NSImage* im, NSRect r, bool cover, CGFloat alpha = 1) {
    NSSize s = im.size;
    if (s.width <= 0 || s.height <= 0) return;
    NSRect src = NSMakeRect(0, 0, s.width, s.height);
    if (cover) {
        CGFloat k = std::max(r.size.width / s.width, r.size.height / s.height);
        CGFloat w = r.size.width / k, h = r.size.height / k;
        src = NSMakeRect((s.width - w) / 2, (s.height - h) / 2, w, h);
    }
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [im drawInRect:r fromRect:src operation:NSCompositingOperationSourceOver fraction:alpha respectFlipped:YES hints:nil];
}
void symbol(NSString* name, NSRect r, CGFloat size, NSColor* c, NSFontWeight w = NSFontWeightSemibold) {
    NSImage* im = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    im = [im imageWithSymbolConfiguration:[[NSImageSymbolConfiguration configurationWithPointSize:size weight:w]
                                              configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:@[c]]]];
    NSSize s = im.size;
    [im drawInRect:NSMakeRect(round(NSMidX(r) - s.width / 2), round(NSMidY(r) - s.height / 2), s.width, s.height)
          fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
}

NSImage* decode_image(CGImageSourceRef src, int maxpx, bool crop_chrome) {
    if (!src) return nil;
    NSDictionary* o = @{(id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceThumbnailMaxPixelSize: @(maxpx),
                        (id)kCGImageSourceShouldCacheImmediately: @YES};
    CGImageRef im = CGImageSourceCreateThumbnailAtIndex(src, 0, (__bridge CFDictionaryRef)o);
    CFRelease(src);
    if (!im) return nil;
    size_t w = CGImageGetWidth(im), h = CGImageGetHeight(im);
    if (crop_chrome && w == 800 && h > 600 && h < 760) {
        // Reference captures from 86Box include its toolbar and status bar.
        CGImageRef c = CGImageCreateWithImageInRect(im, CGRectMake(0, 70, 800, h - 70 - 33));
        CGImageRelease(im); im = c; h = CGImageGetHeight(im);
    }
    NSImage* r = [[NSImage alloc] initWithCGImage:im size:NSMakeSize(w, h)];
    CGImageRelease(im);
    return r;
}
NSImage* load_image(const std::string& path, int maxpx, bool crop_chrome = false) {
    NSURL* u = [NSURL fileURLWithPath:S(path)];
    if (![NSFileManager.defaultManager fileExistsAtPath:u.path]) return nil;
    return decode_image(CGImageSourceCreateWithURL((__bridge CFURLRef)u, nullptr), maxpx, crop_chrome);
}
NSImage* load_bytes(const std::string& b, int maxpx, bool crop_chrome = false) {
    if (b.empty()) return nil;
    NSData* d = [NSData dataWithBytes:b.data() length:b.size()];
    return decode_image(CGImageSourceCreateWithData((__bridge CFDataRef)d, nullptr), maxpx, crop_chrome);
}
bool file_exists(const std::string& p) { return [NSFileManager.defaultManager fileExistsAtPath:S(p)]; }
// A tiny downscale that reads as a soft glow when stretched.
NSImage* glow_of(NSImage* im) {
    if (!im) return nil;
    CGImageRef cg = [im CGImageForProposedRect:nil context:nil hints:nil];
    if (!cg) return nil;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    auto scaled = [&](CGImageRef in, int w, int h) {
        CGContextRef c = CGBitmapContextCreate(nullptr, w, h, 8, 0, cs, kCGImageAlphaPremultipliedLast);
        CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
        CGContextDrawImage(c, CGRectMake(0, 0, w, h), in);
        CGImageRef o = CGBitmapContextCreateImage(c);
        CGContextRelease(c);
        return o;
    };
    CGImageRef a = scaled(cg, 48, 36), b = scaled(a, 6, 4), c = scaled(b, 96, 64);
    NSImage* r = [[NSImage alloc] initWithCGImage:c size:NSMakeSize(96, 64)];
    CGImageRelease(a); CGImageRelease(b); CGImageRelease(c); CGColorSpaceRelease(cs);
    return r;
}

}  // namespace

@class LController;
@interface LView : NSView
@end
@interface LGrid : LView
@end
@interface LHeader : LView
@end
@interface LDetail : LView
@end
@interface LFooter : LView
@end

enum Pad { PUp, PDown, PLeft, PRight, PA, PB, PX, PY, PLB, PRB, PStart, PCount };

static struct {
    std::string root;
    std::vector<Game> games;
    int ninstalled = 0;
    std::string stamp;     // of the files the list was built from
    std::vector<int> shown;
    std::vector<Cell> cells;
    std::vector<Header> headers;
    int nrecent = 0;
    int sel = -1;          // index into cells
    int hover = -1;
    int cols = 4;
    bool only_playable = false;
    Sort sort = SortStatus;
    NSString* query = @"";
    int opt_focus = -1;    // settings row focused by keyboard/gamepad, -1 = grid
    bool pad_mode = false, pad_on = false;
    bool chosen = false;
    std::vector<std::string> argv;
    std::string last;
    std::deque<std::string> script;
    bool script_on = false;

    NSWindow* win;
    LController* ctl;
    LView* rootv;
    LHeader* header;
    LFooter* footer;
    NSScrollView *scroll, *dscroll;
    LGrid* grid;
    LDetail* detail;
    NSSearchField* search;
    NSSegmentedControl* filter;
    NSPopUpButton* sortb;
    NSTimer* timer;
} L;

static Game* cur_game() { return L.sel >= 0 && L.sel < int(L.cells.size()) ? &L.games[L.cells[L.sel].game] : nullptr; }

// ---------------------------------------------------------------- settings
static NSString* opt_key(Game& g) { return [@"game." stringByAppendingString:g.id]; }
static int get_opt(Game& g, int o) {
    NSString* v = [prefs() dictionaryForKey:opt_key(g)][@(kOpts[o].key)];
    if (v) for (int i = 0; i < int(kOpts[o].vals.size()); i++) if ([v isEqualToString:@(kOpts[o].vals[i].first)]) return i;
    return kOpts[o].dflt;
}
static void set_opt(Game& g, int o, int i) {
    NSMutableDictionary* d = [[prefs() dictionaryForKey:opt_key(g)] mutableCopy] ?: [NSMutableDictionary new];
    if (i == kOpts[o].dflt) [d removeObjectForKey:@(kOpts[o].key)]; else d[@(kOpts[o].key)] = @(kOpts[o].vals[i].first);
    if (d.count) [prefs() setObject:d forKey:opt_key(g)]; else [prefs() removeObjectForKey:opt_key(g)];
}
static bool opt_visible(Game& g, int o) {
    if (o == OSoft) return !g.def.alt.empty();
    if (o == OScale || o == OMsaa) return g.is3d();
    if (o == OInterp) return game_has_jit(g.def);
    return true;
}
static bool opt_enabled(Game& g, int o) {
    if (o == OScale || o == OMsaa) return g.is3d() && !(opt_visible(g, OSoft) && get_opt(g, OSoft));
    return true;
}
static std::vector<int> opt_rows(Game& g, bool enabled_only) {
    std::vector<int> v;
    for (int o = 0; o < OCount; o++) if (opt_visible(g, o) && (!enabled_only || opt_enabled(g, o))) v.push_back(o);
    return v;
}
static std::vector<std::string> argv_for(Game& g) {
    std::vector<std::string> a{g.pkg.empty() ? g.def.id : g.pkg};
    auto val = [&](int o) { return std::string(kOpts[o].vals[get_opt(g, o)].first); };
    auto changed = [&](int o) { return opt_visible(g, o) && opt_enabled(g, o) && get_opt(g, o) != kOpts[o].dflt; };
    if (changed(OFull)) a.push_back("--fullscreen");
    if (changed(OScale)) { a.push_back("--scale"); a.push_back(val(OScale)); }
    if (changed(OMsaa)) { a.push_back("--msaa"); a.push_back(val(OMsaa)); }
    if (changed(OUp)) { a.push_back("--upscale"); a.push_back(val(OUp)); }
    if (changed(OSoft)) a.push_back("--soft");
    if (changed(OInterp)) a.push_back("--nojit");
    return a;
}

// ---------------------------------------------------------------- actions
static void refresh();
static void layout_grid();
static void layout_detail();
static void select_cell(int i, bool scroll = true);
static void play();
static void finish(bool chosen);
static void set_filter(bool playable);
static void set_sort(Sort s);
static void set_query(NSString* q);
static void reload(bool force = false);
static void remove_package();
static void show_guide(Game& g);
static std::string guide_for(Game& g);
static void redraw_all() {
    for (NSView* v : @[(NSView*)L.grid, L.detail, L.header, L.footer]) v.needsDisplay = YES;
}

static void step_opt(int d, bool wrap) {
    Game* g = cur_game();
    if (!g || L.opt_focus < 0) return;
    int n = int(kOpts[L.opt_focus].vals.size()), i = get_opt(*g, L.opt_focus) + d;
    if (kOpts[L.opt_focus].toggle) i = wrap ? !get_opt(*g, L.opt_focus) : d > 0;
    else i = wrap ? (i + n) % n : std::clamp(i, 0, n - 1);
    set_opt(*g, L.opt_focus, i);
    L.detail.needsDisplay = YES;
}
static void focus_opts(bool on);
static void move_opt(int d);

static void move_sel(int dx, int dy) {
    int n = int(L.cells.size());
    if (!n) return;
    if (L.sel < 0) { select_cell(0); return; }
    if (dx) { select_cell(std::clamp(L.sel + dx, 0, n - 1)); return; }
    const Cell& c = L.cells[L.sel];
    int row = c.row + dy, best = -1;
    row = std::clamp(row, 0, L.cells.back().row);
    if (row == c.row) return;
    for (int i = 0; i < n; i++)
        if (L.cells[i].row == row && (best < 0 || fabs(NSMidX(L.cells[i].frame) - NSMidX(c.frame)) < fabs(NSMidX(L.cells[best].frame) - NSMidX(c.frame)))) best = i;
    if (best >= 0) select_cell(best);
}

static void nav(Pad p) {
    bool in_opts = L.opt_focus >= 0;
    switch (p) {
    case PUp: in_opts ? move_opt(-1) : move_sel(0, -1); break;
    case PDown: in_opts ? move_opt(1) : move_sel(0, 1); break;
    case PLeft: in_opts ? step_opt(-1, false) : move_sel(-1, 0); break;
    case PRight: in_opts ? step_opt(1, false) : move_sel(1, 0); break;
    case PA: in_opts ? step_opt(1, true) : play(); break;
    case PStart: play(); break;
    case PB:
        if (in_opts) focus_opts(false);
        else if (L.query.length) set_query(@"");
        break;
    case PX: focus_opts(!in_opts); break;
    case PY: set_sort(Sort((L.sort + 1) % SortCount)); break;
    case PLB: set_filter(false); break;
    case PRB: set_filter(true); break;
    default: break;
    }
}

// ---------------------------------------------------------------- views
@implementation LView
- (BOOL)isFlipped { return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
@end

static const CGFloat kTop = 52, kFoot = 34, kPaneW = 348, kPad = 28;

@interface LRoot : LView
@end
@implementation LRoot
- (BOOL)isOpaque { return YES; }
- (void)drawRect:(NSRect)r {
    [kBg() setFill]; NSRectFill(self.bounds);
    [kPane() setFill]; NSRectFill(NSMakeRect(self.bounds.size.width - kPaneW, 0, kPaneW, self.bounds.size.height));
    [kLine() setFill]; NSRectFillUsingOperation(NSMakeRect(self.bounds.size.width - kPaneW, 0, 1, self.bounds.size.height), NSCompositingOperationSourceOver);
}
- (void)resizeSubviewsWithOldSize:(NSSize)o { [self relayout]; }
- (void)relayout {
    CGFloat W = self.bounds.size.width, H = self.bounds.size.height, lw = W - kPaneW;
    L.header.frame = NSMakeRect(0, 0, lw, kTop);
    L.scroll.frame = NSMakeRect(0, kTop, lw, H - kTop - kFoot);
    L.footer.frame = NSMakeRect(0, H - kFoot, lw, kFoot);
    L.dscroll.frame = NSMakeRect(lw + 1, 0, kPaneW - 1, H);
    CGFloat x = lw - 20;
    NSSize s = L.sortb.fittingSize; s.width = std::max<CGFloat>(s.width, 150);
    x -= s.width; L.sortb.frame = NSMakeRect(x, round((kTop - s.height) / 2), s.width, s.height);
    s = L.filter.fittingSize;
    x -= s.width + 10; L.filter.frame = NSMakeRect(x, round((kTop - s.height) / 2), s.width, s.height);
    CGFloat sw = std::clamp<CGFloat>(x - 10 - 230, 140, 240);
    s = L.search.fittingSize;
    L.search.frame = NSMakeRect(x - 10 - sw, round((kTop - s.height) / 2), sw, s.height);
    layout_grid();
    layout_detail();
    self.needsDisplay = YES;
}
@end

@implementation LHeader
- (BOOL)mouseDownCanMoveWindow { return YES; }
- (void)drawRect:(NSRect)r {
    NSDictionary* a = attrs(17, NSFontWeightBold, kText());
    text(@"Library", NSMakeRect(92, 15, 120, 24), a);
    [kLine() setFill];
    NSRectFillUsingOperation(NSMakeRect(0, kTop - 1, self.bounds.size.width, 1), NSCompositingOperationSourceOver);
}
- (void)mouseUp:(NSEvent*)e { if (e.clickCount == 2) [self.window performZoom:nil]; }
@end

@implementation LFooter
- (void)drawRect:(NSRect)r {
    [kLine() setFill];
    NSRectFillUsingOperation(NSMakeRect(0, 0, self.bounds.size.width, 1), NSCompositingOperationSourceOver);
    std::vector<std::pair<NSString*, NSString*>> h;
    bool o = L.opt_focus >= 0;
    Game* cg = cur_game();
    if (cg && !cg->installed()) {
        if (L.pad_mode) h = {{@"✥", @"Move"}, {@"Y", @"Sort"}, {@"LB RB", @"Filter"}};
        else h = {{@"←↑↓→", @"Move"}, {@"⌘F", @"Search"}, {@"⇧⌘O", @"Open Game Package"}};
    } else if (L.pad_mode) {
        if (o) h = {{@"✥", @"Adjust"}, {@"A", @"Change"}, {@"B", @"Back"}, {@"☰", @"Play"}};
        else h = {{@"✥", @"Move"}, {@"A", @"Play"}, {@"X", @"Settings"}, {@"Y", @"Sort"}, {@"LB RB", @"Filter"}};
    } else if (o) h = {{@"↑↓", @"Select"}, {@"←→", @"Change"}, {@"esc", @"Back"}, {@"↩", @"Play"}};
    else h = {{@"←↑↓→", @"Move"}, {@"↩", @"Play"}, {@"⇥", @"Settings"}, {@"⌘F", @"Search"}};
    CGFloat x = kPad;
    NSDictionary *ka = attrs(11, NSFontWeightSemibold, kText(), NSTextAlignmentCenter), *la = attrs(12, NSFontWeightRegular, kDim());
    for (auto& [k, l] : h) {
        CGFloat w = std::max<CGFloat>(20, text_w(k, ka) + 10);
        fill(NSMakeRect(x, 8, w, 18), 5, rgb(0xffffff, 0.1));
        text(k, NSMakeRect(x, 10, w, 15), ka);
        x += w + 6;
        CGFloat lw = text_w(l, la);
        text(l, NSMakeRect(x, 9.5, lw + 2, 16), la);
        x += lw + 18;
    }
    if (L.pad_on) {
        NSString* s = @"Controller connected";
        CGFloat w = text_w(s, la), rx = self.bounds.size.width - 20 - w;
        if (rx - 30 > x) {
            symbol(@"gamecontroller.fill", NSMakeRect(rx - 26, 8, 22, 18), 12, kDim());
            text(s, NSMakeRect(rx, 9.5, w + 2, 16), la);
        }
    }
}
@end

// ----- grid
static const CGFloat kGapX = 22, kGapY = 22, kLabel = 44, kAspect = 1.18;

namespace {
enum { HPlay, HOpt, HReset, HOpen, HReveal, HRemove, HGuide, HFolder, HCopy };
struct Hit { NSRect r; int kind, arg; };
}
static std::vector<Hit> g_ghits;
static bool g_welcome, g_copied;

static NSString* make_cmd(Game* g) {
    if (!g) return @"tools/w98make game.iso";
    if (game_is_dos(g->def)) return [NSString stringWithFormat:@"tools/w98make /path/to/game --id %@", g->id];
    return [NSString stringWithFormat:@"tools/w98make game.iso --id %@", g->id];
}
static bool has_maker() { return file_exists(L.root + "/tools/w98make"); }
static void copy_cmd(Game* g) {
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:make_cmd(g) forType:NSPasteboardTypeString];
    g_copied = true;
    L.grid.needsDisplay = L.detail.needsDisplay = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        g_copied = false; L.grid.needsDisplay = L.detail.needsDisplay = YES;
    });
}
static void open_folder() {
    NSString* d = S(pkg_user_dir());
    [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:d]];
}
static void button(NSRect r, NSString* t, NSString* icon, bool primary) {
    if (primary) [[[NSGradient alloc] initWithStartingColor:rgb(0x4a93ff) endingColor:rgb(0x2f74e6)] drawInBezierPath:[NSBezierPath bezierPathWithRoundedRect:r xRadius:9 yRadius:9] angle:90];
    else fill(r, 9, rgb(0xffffff, 0.1));
    NSDictionary* a = attrs(13.5, NSFontWeightSemibold, NSColor.whiteColor);
    CGFloat tw = text_w(t, a), x = round(NSMidX(r) - (tw + 24) / 2);
    symbol(icon, NSMakeRect(x, r.origin.y, 18, r.size.height), 13, NSColor.whiteColor);
    text(t, NSMakeRect(x + 24, round(NSMidY(r) - 9), tw + 4, 18), a);
}
// A command line that copies itself when clicked.
static void cmd_box(NSRect r, NSString* cmd) {
    fill(r, 7, rgb(0, 0.35));
    NSMutableDictionary* a = [attrs(12, NSFontWeightRegular, rgb(0xc9cdd5)) mutableCopy];
    a[NSFontAttributeName] = [NSFont monospacedSystemFontOfSize:r.size.width < 320 ? 11 : 12 weight:NSFontWeightRegular];
    ((NSMutableParagraphStyle*)a[NSParagraphStyleAttributeName]).lineBreakMode = NSLineBreakByTruncatingMiddle;
    text(g_copied ? @"Copied" : cmd, NSMakeRect(r.origin.x + 10, round(NSMidY(r) - 8), r.size.width - 40, 16), a);
    symbol(g_copied ? @"checkmark" : @"doc.on.doc", NSMakeRect(NSMaxX(r) - 28, r.origin.y, 20, r.size.height), 11, kDim());
}

// Shown above the catalog while nothing is installed.
static CGFloat welcome_pass(bool draw, CGFloat W) {
    CGFloat w = std::min<CGFloat>(W - 2 * kPad, 640), x = round((W - w) / 2), y = 28, ix = x + 28, iw = w - 56;
    bool maker = has_maker();
    CGFloat h = maker ? 372 : 262;
    auto hit = [&](NSRect r, int k) { if (!draw) g_ghits.push_back({r, k, 0}); };
    NSRect box = NSMakeRect(x, y, w, h);
    if (draw) {
        fill(box, 16, rgb(0xffffff, 0.04));
        NSBezierPath* p = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(box, 0.75, 0.75) xRadius:16 yRadius:16];
        CGFloat dash[] = {6, 5}; [p setLineDash:dash count:2 phase:0]; p.lineWidth = 1.5;
        [rgb(0xffffff, 0.18) setStroke]; [p stroke];
        symbol(@"shippingbox", NSMakeRect(x, y + 24, w, 44), 34, kAccent(), NSFontWeightRegular);
        text(@"Add your first game", NSMakeRect(ix, y + 80, iw, 28), attrs(21, NSFontWeightBold, kText(), NSTextAlignmentCenter));
        text(@"w98 doesn't include any games. Drag a .w98 game package into this window, or choose one from your Mac.",
             NSMakeRect(ix + 20, y + 114, iw - 40, 40), attrs(13.5, NSFontWeightRegular, kDim(), NSTextAlignmentCenter, true));
    }
    CGFloat bw = std::min<CGFloat>(216, floor((iw - 12) / 2));
    NSRect b1 = NSMakeRect(round(W / 2) - 6 - bw, y + 168, bw, 38), b2 = NSMakeRect(round(W / 2) + 6, y + 168, bw, 38);
    hit(b1, HOpen); hit(b2, HFolder);
    if (draw) {
        button(b1, @"Open Game Package…", @"plus", true);
        button(b2, bw < 210 ? @"Packages Folder" : @"Show Packages Folder", @"folder", false);
        text(@"Packages you put in that folder appear here automatically.", NSMakeRect(ix, y + 218, iw, 18), attrs(12, NSFontWeightRegular, kFaint(), NSTextAlignmentCenter));
    }
    if (maker) {
        NSRect c = NSMakeRect(round(W / 2) - 170, y + 316, 340, 32);
        hit(c, HCopy);
        if (draw) {
            [kLine() setFill]; NSRectFillUsingOperation(NSMakeRect(ix, y + 256, iw, 1), NSCompositingOperationSourceOver);
            text(@"Make a package from your own disc", NSMakeRect(ix, y + 272, iw, 18), attrs(13.5, NSFontWeightSemibold, kText(), NSTextAlignmentCenter));
            text(@"Run this in Terminal from the w98 folder:", NSMakeRect(ix, y + 292, iw, 18), attrs(12, NSFontWeightRegular, kDim(), NSTextAlignmentCenter));
            cmd_box(c, make_cmd(nullptr));
        }
    }
    return NSMaxY(box);
}

static void layout_grid() {
    if (!L.grid) return;
    NSSize vs = L.scroll.contentSize;
    CGFloat avail = vs.width - 2 * kPad;
    L.cols = std::max(2, int((avail + kGapX) / (150 + kGapX)));
    CGFloat cw = floor((avail - (L.cols - 1) * kGapX) / L.cols), ah = round(cw * kAspect), ch = ah + kLabel;

    int keep = cur_game() ? L.cells[L.sel].game : -1;
    bool keep_recent = L.sel >= 0 && L.sel < L.nrecent;
    L.cells.clear(); L.headers.clear(); L.hover = -1;

    std::vector<int> recent;
    if (!L.query.length && L.sort != SortRecent)
        for (int g : L.shown) if (L.games[g].played > 0 && L.games[g].installed()) recent.push_back(g);
    std::sort(recent.begin(), recent.end(), [](int a, int b) { return L.games[a].played > L.games[b].played; });
    int rcols = std::max(2, int((avail + 14) / (230 + 14)));
    if (int(recent.size()) > rcols) recent.resize(rcols);
    L.nrecent = int(recent.size());

    CGFloat y = 18; int row = 0;
    auto section = [&](NSString* t, NSString* d, const std::vector<int>& v, bool compact = false) {
        L.headers.push_back({t, d, y});
        y += 34;
        if (compact) {
            CGFloat rw = floor((avail - (rcols - 1) * 14) / rcols);
            for (int i = 0; i < int(v.size()); i++) {
                NSRect f = NSMakeRect(kPad + i * (rw + 14), y, rw, 76);
                L.cells.push_back({v[i], f, NSMakeRect(f.origin.x + 8, y + 8, 80, 60), row, true});
            }
            y += 76 + 26; row++;
            return;
        }
        for (int i = 0; i < int(v.size()); i++) {
            int c = i % L.cols;
            if (i && !c) { y += ch + kGapY; row++; }
            NSRect f = NSMakeRect(kPad + c * (cw + kGapX), y, cw, ch);
            NSRect art = NSMakeRect(f.origin.x, y, cw, ah);
            L.cells.push_back({v[i], f, art, row});
        }
        if (!v.empty()) { y += ch + kGapY + 6; row++; }
    };
    g_welcome = !L.ninstalled && !L.query.length;
    g_ghits.clear();
    if (g_welcome) y = welcome_pass(false, vs.width) + 28;
    if (!recent.empty()) section(@"Recently Played", @"", recent, true);
    std::vector<int> have, lack;
    for (int g : L.shown) (L.games[g].installed() ? have : lack).push_back(g);
    NSString* t = L.query.length ? @"Results" : L.only_playable ? @"Playable Games" : @"All Games";
    auto count = [](const std::vector<int>& v) { return [NSString stringWithFormat:@"%d", int(v.size())]; };
    if (lack.empty()) { if (!g_welcome) section(t, count(have), have); }
    else {
        if (!have.empty()) section(L.query.length ? t : @"Installed", count(have), have);
        section(g_welcome ? @"Supported Games" : @"Not Installed", count(lack), lack);
    }
    [L.grid setFrameSize:NSMakeSize(vs.width, std::max(y, vs.height))];

    L.sel = -1;
    for (int i = 0; i < int(L.cells.size()); i++)
        if (L.cells[i].game == keep && (L.sel < 0 || (keep_recent == (i < L.nrecent)))) { L.sel = i; if (keep_recent == (i < L.nrecent)) break; }
    if (L.sel < 0 && !L.cells.empty()) L.sel = 0;
    L.grid.needsDisplay = YES;
}

static int cell_at(NSPoint p) {
    for (int i = 0; i < int(L.cells.size()); i++) if (NSPointInRect(p, NSInsetRect(L.cells[i].frame, -6, -6))) return i;
    return -1;
}

@implementation LGrid
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea* t in self.trackingAreas) [self removeTrackingArea:t];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                                                    NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
}
- (void)setHover:(int)i {
    if (i == L.hover) return;
    for (int k : {L.hover, i}) if (k >= 0 && k < int(L.cells.size())) [self setNeedsDisplayInRect:NSInsetRect(L.cells[k].frame, -20, -20)];
    L.hover = i;
}
- (void)mouseMoved:(NSEvent*)e { [self setHover:cell_at([self convertPoint:e.locationInWindow fromView:nil])]; }
- (void)mouseExited:(NSEvent*)e { [self setHover:-1]; }
- (void)mouseDown:(NSEvent*)e {
    [self.window makeFirstResponder:self];
    if (L.pad_mode || L.opt_focus >= 0) { L.pad_mode = false; L.opt_focus = -1; redraw_all(); }
    NSPoint pt = [self convertPoint:e.locationInWindow fromView:nil];
    for (auto& h : g_ghits) if (NSPointInRect(pt, h.r)) {
        if (h.kind == HOpen) pkg_choose(L.win); else if (h.kind == HFolder) open_folder(); else copy_cmd(nullptr);
        return;
    }
    int i = cell_at(pt);
    if (i < 0) return;
    select_cell(i, false);
    if (e.clickCount == 2) play();
}
- (NSMenu*)menuForEvent:(NSEvent*)e {
    int i = cell_at([self convertPoint:e.locationInWindow fromView:nil]);
    if (i < 0) return nil;
    select_cell(i, false);
    Game& g = *cur_game();
    NSMenu* m = [NSMenu new];
    auto add = [&](NSString* t, SEL s) { [m addItemWithTitle:t action:s keyEquivalent:@""].target = L.ctl; };
    if (!g.installed()) {
        add(@"Open Game Package…", @selector(doOpenPackage:));
        if (!guide_for(g).empty()) add(@"Show Install Guide", @selector(doGuide:));
        return m;
    }
    add(@"Play", @selector(doPlay:));
    [m addItem:[NSMenuItem separatorItem]];
    add(@"Reset Settings", @selector(doReset:));
    if (g.played > 0) add(@"Remove from Recently Played", @selector(doForget:));
    if ([NSFileManager.defaultManager fileExistsAtPath:log_path(g.def.id)]) add(@"Show Last Log", @selector(doLog:));
    if (!g.pkg.empty()) {
        [m addItem:[NSMenuItem separatorItem]];
        add(@"Show in Finder", @selector(doReveal:));
        add(@"Remove from Library", @selector(doRemove:));
    }
    return m;
}
- (void)keyDown:(NSEvent*)e {
    if (child_running()) return;
    NSEventModifierFlags f = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
    if (L.pad_mode) { L.pad_mode = false; redraw_all(); }
    bool o = L.opt_focus >= 0;
    switch (e.keyCode) {
    case 123: nav(PLeft); return;
    case 124: nav(PRight); return;
    case 125: nav(PDown); return;
    case 126: nav(PUp); return;
    case 36: case 76: if (!e.isARepeat) play(); return;
    case 48: focus_opts(!o); return;
    case 53: nav(PB); return;
    case 49: if (o) { step_opt(1, true); return; } break;
    case 115: select_cell(0); return;
    case 119: select_cell(int(L.cells.size()) - 1); return;
    case 116: case 121: {
        int rows = L.cells.empty() ? 1 : std::max(1, int(L.scroll.contentSize.height / (L.cells[0].frame.size.height + kGapY)));
        move_sel(0, e.keyCode == 116 ? -rows : rows); return;
    }
    }
    NSString* c = e.characters;
    if (!f && c.length && !o) {
        unichar ch = [c characterAtIndex:0];
        if ([NSCharacterSet.alphanumericCharacterSet characterIsMember:ch]) {  // type to search
            set_query([L.query stringByAppendingString:c]);
            [self.window makeFirstResponder:L.search];
            L.search.currentEditor.selectedRange = NSMakeRange(L.search.stringValue.length, 0);
            return;
        }
    }
    if (f) [super keyDown:e];
}
- (void)drawRect:(NSRect)dirty {
    if (g_welcome) welcome_pass(true, self.bounds.size.width);
    NSDictionary *ha = attrs(15, NSFontWeightSemibold, kText()), *da = attrs(13, NSFontWeightMedium, kFaint());
    for (auto& h : L.headers) {
        CGFloat w = text_w(h.text, ha);
        text(h.text, NSMakeRect(kPad, h.y, w + 4, 20), ha);
        text(h.detail, NSMakeRect(kPad + w + 8, h.y + 2, 60, 18), da);
    }
    if (L.cells.empty()) {
        if (g_welcome) return;
        CGFloat W = self.bounds.size.width, y = std::max<CGFloat>(120, self.bounds.size.height * 0.32);
        symbol(@"magnifyingglass", NSMakeRect(W / 2 - 30, y, 60, 50), 34, kFaint(), NSFontWeightRegular);
        NSString* t = L.games.empty() ? @"No games found" : L.query.length ? [NSString stringWithFormat:@"No results for “%@”", L.query] : @"No playable games yet";
        NSString* s = L.games.empty() ? [@"Looked in " stringByAppendingString:S(L.root + "/games")]
                    : L.only_playable ? @"Switch to All to see every game." : @"Try a different title, year or renderer.";
        text(t, NSMakeRect(20, y + 62, W - 40, 24), attrs(16, NSFontWeightSemibold, kText(), NSTextAlignmentCenter));
        text(s, NSMakeRect(20, y + 88, W - 40, 20), attrs(13, NSFontWeightRegular, kDim(), NSTextAlignmentCenter));
        return;
    }
    NSDictionary *ta = attrs(13, NSFontWeightMedium, kText()), *sa = attrs(11.5, NSFontWeightRegular, kDim());
    for (int i = 0; i < int(L.cells.size()); i++) {
        const Cell& c = L.cells[i];
        if (!NSIntersectsRect(NSInsetRect(c.frame, -20, -20), dirty)) continue;
        Game& g = L.games[c.game];
        bool sel = i == L.sel, hov = i == L.hover;
        NSRect a = c.art;
        const CGFloat rad = 8;
        if (c.compact) {
            fill(c.frame, 12, sel ? [kAccent() colorWithAlphaComponent:0.18] : rgb(0xffffff, hov ? 0.09 : 0.05));
            stroke(c.frame, 12, sel ? (L.opt_focus >= 0 ? kFaint() : kAccent()) : kLine(), sel ? 2.5 : 1);
            [NSGraphicsContext saveGraphicsState];
            [[NSBezierPath bezierPathWithRoundedRect:a xRadius:6 yRadius:6] addClip];
            if (NSImage* im = g.shot ?: g.cover) image(im, a, true);
            else { [kCard() setFill]; NSRectFill(a); }
            [NSGraphicsContext restoreGraphicsState];
            CGFloat x = NSMaxX(a) + 12, w = NSMaxX(c.frame) - x - 10;
            text(g.title, NSMakeRect(x, c.frame.origin.y + 20, w, 17), attrs(13, NSFontWeightSemibold, kText()));
            text(ago(g.played), NSMakeRect(x, c.frame.origin.y + 40, w, 16), sa);
            continue;
        }
        [NSGraphicsContext saveGraphicsState];
        NSShadow* sh = [NSShadow new];
        sh.shadowColor = sel ? [kAccent() colorWithAlphaComponent:0.55] : rgb(0, 0.5);
        sh.shadowBlurRadius = sel ? 16 : 10;
        sh.shadowOffset = NSMakeSize(0, sel ? 0 : -4);
        [sh set];
        fill(a, rad, kCard());
        [NSGraphicsContext restoreGraphicsState];

        [NSGraphicsContext saveGraphicsState];
        [[NSBezierPath bezierPathWithRoundedRect:a xRadius:rad yRadius:rad] addClip];
        if (g.cover) {
            CGFloat k = g.cover.size.height / g.cover.size.width;
            if (k > kAspect * 0.84 && k < kAspect * 1.16) image(g.cover, a, true);
            else {  // unusually shaped art: show all of it over a soft backdrop
                if (g.glow) image(g.glow, a, true, 0.7);
                CGFloat w = k < kAspect ? a.size.width : round(a.size.height / k), h = k < kAspect ? round(a.size.width * k) : a.size.height;
                image(g.cover, NSMakeRect(round(NSMidX(a) - w / 2), round(NSMidY(a) - h / 2), w, h), false);
            }
        }
        else {
            [[[NSGradient alloc] initWithStartingColor:rgb(0x3a4150) endingColor:rgb(0x23262e)] drawInRect:a angle:90];
            symbol(@"opticaldisc", NSMakeRect(a.origin.x, a.origin.y + a.size.height * 0.22, a.size.width, 50), 36, kFaint(), NSFontWeightLight);
            text(g.title, NSMakeRect(a.origin.x + 12, NSMidY(a) + 16, a.size.width - 24, 60), attrs(14, NSFontWeightSemibold, kDim(), NSTextAlignmentCenter, true));
        }
        if (!g.installed() && g.cover) { [rgb(0x15171c, 0.6) setFill]; NSRectFillUsingOperation(a, NSCompositingOperationSourceOver); }
        if (hov && !sel) { [rgb(0xffffff, 0.08) setFill]; NSRectFillUsingOperation(a, NSCompositingOperationSourceOver); }
        [NSGraphicsContext restoreGraphicsState];
        stroke(a, rad, rgb(0xffffff, 0.12));
        if (sel) stroke(NSInsetRect(a, -5, -5), rad + 5, L.opt_focus >= 0 ? kFaint() : kAccent(), 3);

        CGFloat ty = NSMaxY(c.frame) - kLabel + 10;
        if (!g.installed()) {
            text(g.title, NSMakeRect(c.frame.origin.x + 1, ty, c.frame.size.width - 2, 17), attrs(13, NSFontWeightMedium, kDim()));
            stroke(NSMakeRect(c.frame.origin.x + 2, ty + 23, 7, 7), 3.5, kFaint(), 1.5);
            NSString* sub = g.def.status == "blocked" ? @"Not installed · Blocked" : g.def.year ? [NSString stringWithFormat:@"Not installed · %d", g.def.year] : @"Not installed";
            text(sub, NSMakeRect(c.frame.origin.x + 14, ty + 19, c.frame.size.width - 14, 16), attrs(11.5, NSFontWeightRegular, kFaint()));
            continue;
        }
        text(g.title, NSMakeRect(c.frame.origin.x + 1, ty, c.frame.size.width - 2, 17), ta);
        fill(NSMakeRect(c.frame.origin.x + 2, ty + 23, 7, 7), 3.5, status_color(g.def.status));
        NSString* sub;
        if (i < L.nrecent || (L.sort == SortRecent && g.played > 0)) sub = ago(g.played);
        else {
            NSString* second = g.playable() || g.def.status == "untested" ? g.gfx : status_name(g.def.status);
            sub = g.def.year ? [NSString stringWithFormat:@"%d · %@", g.def.year, second] : second;
        }
        text(sub, NSMakeRect(c.frame.origin.x + 14, ty + 19, c.frame.size.width - 14, 16), sa);
    }
}
@end

// ----- detail pane
static std::vector<Hit> g_hits;
static int g_dhover = -1;
static bool g_pressed;
static const CGFloat kDW = kPaneW - 1, kDP = 22, kRowH = 36;

static int hit_at(NSPoint p) {
    for (int i = 0; i < int(g_hits.size()); i++) if (NSPointInRect(p, g_hits[i].r)) return i;
    return -1;
}

// Lays out the pane; draws too when `draw` is set. Returns the content height.
static CGFloat detail_pass(bool draw, CGFloat minh) {
    if (!draw) g_hits.clear();
    auto hit = [&](NSRect r, int k, int a = 0) { if (!draw) g_hits.push_back({r, k, a}); };
    auto hovered = [&](int k, int a = 0) { return g_dhover >= 0 && g_dhover < int(g_hits.size()) && g_hits[g_dhover].kind == k && g_hits[g_dhover].arg == a; };
    Game* gp = cur_game();
    CGFloat w = kDW - 2 * kDP;
    if (!gp) {
        if (draw) {
            symbol(@"gamecontroller", NSMakeRect(0, minh * 0.38, kDW, 50), 34, kFaint(), NSFontWeightLight);
            text(@"Select a game", NSMakeRect(0, minh * 0.38 + 58, kDW, 20), attrs(14, NSFontWeightMedium, kDim(), NSTextAlignmentCenter));
        }
        return minh;
    }
    Game& g = *gp;
    NSImage* shot = g.shot ?: g.cover;
    CGFloat y = 28;
    NSRect sr = NSMakeRect(kDP, y, w, round(w * 0.75));
    if (draw) {
        if (g.glow) {
            NSRect gr = NSMakeRect(0, 0, kDW, NSMaxY(sr) + 150);
            image(g.glow, gr, true, 0.6);
            [[[NSGradient alloc] initWithColorsAndLocations:[kPane() colorWithAlphaComponent:0.25], 0.0, [kPane() colorWithAlphaComponent:0.7], 0.6, kPane(), 1.0, nil] drawInRect:NSInsetRect(gr, 0, -1) angle:90];
        }
        [NSGraphicsContext saveGraphicsState];
        NSShadow* sh = [NSShadow new]; sh.shadowColor = rgb(0, 0.5); sh.shadowBlurRadius = 14; sh.shadowOffset = NSMakeSize(0, -5); [sh set];
        fill(sr, 10, kCard());
        [NSGraphicsContext restoreGraphicsState];
        [NSGraphicsContext saveGraphicsState];
        [[NSBezierPath bezierPathWithRoundedRect:sr xRadius:10 yRadius:10] addClip];
        if (shot) image(shot, sr, true);
        else symbol(@"photo", sr, 36, kFaint(), NSFontWeightLight);
        [NSGraphicsContext restoreGraphicsState];
        stroke(sr, 10, rgb(0xffffff, 0.14));
    }
    y = NSMaxY(sr) + 18;

    NSDictionary* ta = attrs(21, NSFontWeightBold, kText(), NSTextAlignmentLeft, true);
    CGFloat th = std::min<CGFloat>(text_h(g.title, w, ta), 54);
    if (draw) text(g.title, NSMakeRect(kDP, y, w, th), ta);
    y += th + 8;

    if (draw) {
        NSColor* sc = g.installed() ? status_color(g.def.status) : kDim();
        NSDictionary* pa = attrs(12, NSFontWeightSemibold, sc);
        CGFloat pw = text_w(g.status, pa) + 28;
        fill(NSMakeRect(kDP, y, pw, 22), 11, [sc colorWithAlphaComponent:0.16]);
        fill(NSMakeRect(kDP + 9, y + 7.5, 7, 7), 3.5, sc);
        text(g.status, NSMakeRect(kDP + 21, y + 3.5, pw - 24, 16), pa);
        if (g.played > 0 && g.installed()) text([@"Played " stringByAppendingString:[ago(g.played) stringByReplacingCharactersInRange:NSMakeRange(0, 1)
                                                                 withString:[ago(g.played) substringToIndex:1].lowercaseString]],
                               NSMakeRect(kDP + pw + 10, y + 3.5, w - pw - 10, 16), attrs(12, NSFontWeightRegular, kDim()));
    }
    y += 22 + 14;

    if (draw) {
        NSRect mr = NSMakeRect(kDP, y, w, 50);
        fill(mr, 9, rgb(0xffffff, 0.05));
        NSString* k[3] = {@"YEAR", @"RENDERER", @"CONTROLS"};
        NSString* v[3] = {g.def.year ? [NSString stringWithFormat:@"%d", g.def.year] : @"—", g.gfx, g.genre.length ? g.genre : @"—"};
        CGFloat cw[3] = {0.26, 0.42, 0.32}, x = kDP;
        for (int i = 0; i < 3; i++) {
            CGFloat cwi = w * cw[i];
            text(k[i], NSMakeRect(x + 12, y + 9, cwi - 14, 13), attrs(10, NSFontWeightSemibold, kFaint()));
            text(v[i], NSMakeRect(x + 12, y + 24, cwi - 14, 18), attrs(13, NSFontWeightMedium, kText()));
            if (i) { [kLine() setFill]; NSRectFillUsingOperation(NSMakeRect(x, y + 11, 1, 28), NSCompositingOperationSourceOver); }
            x += cwi;
        }
    }
    y += 50 + 12;

    if (!g.installed()) {
        auto para = [&](NSString* s, NSDictionary* a, CGFloat gap) {
            CGFloat ph = text_h(s, w, a);
            if (draw) text(s, NSMakeRect(kDP, y, w, ph), a);
            y += ph + gap;
        };
        bool maker = has_maker() && g.def.status != "blocked";
        para(g.def.status == "blocked" ? g.note : @"To play this game, add its .w98 package. You can also drag the file into this window.",
             attrs(13, NSFontWeightRegular, rgb(0xc9cdd5), NSTextAlignmentLeft, true), 16);
        if (g.def.status != "blocked") {
            NSRect b = NSMakeRect(kDP, y, w, 40); hit(b, HOpen);
            if (draw) button(b, @"Open Game Package…", @"plus", !g_welcome);
            y += 56;
        }
        if (maker) {
            para(@"Make one from your own copy", attrs(13, NSFontWeightSemibold, kText(), NSTextAlignmentLeft, true), 8);
            NSRect c = NSMakeRect(kDP, y, w, 32); hit(c, HCopy);
            if (draw) cmd_box(c, make_cmd(&g));
            y += 44;
        }
        if (!guide_for(g).empty()) {
            NSRect b = NSMakeRect(kDP, y, w, 34); hit(b, HGuide);
            if (draw) button(b, @"Show Install Guide", @"book", false);
            y += 50;
        }
        if (file_exists(L.root + "/data")) para(S(g.missing), attrs(11.5, NSFontWeightRegular, kFaint(), NSTextAlignmentLeft, true), 16);
        return std::max(y + 8, minh);
    }

    NSString* note = g.note.length ? g.note : status_blurb(g.def.status);
    NSDictionary* na = attrs(13, NSFontWeightRegular, g.note.length ? rgb(0xc9cdd5) : kDim(), NSTextAlignmentLeft, true);
    CGFloat nh = text_h(note, w, na);
    if (draw) text(note, NSMakeRect(kDP, y, w, nh), na);
    y += nh + 16;

    NSRect pr = NSMakeRect(kDP, y, w, 42);
    hit(pr, 0);
    if (draw) {
        bool h = hovered(0);
        NSColor* top = h && g_pressed ? rgb(0x2f6fd6) : h ? rgb(0x5a9dff) : rgb(0x4a93ff);
        NSColor* bot = h && g_pressed ? rgb(0x2a63c2) : h ? rgb(0x3a80f0) : rgb(0x2f74e6);
        [[[NSGradient alloc] initWithStartingColor:top endingColor:bot] drawInBezierPath:[NSBezierPath bezierPathWithRoundedRect:pr xRadius:10 yRadius:10] angle:90];
        NSDictionary* a = attrs(15, NSFontWeightSemibold, NSColor.whiteColor);
        NSString* t = g.playable() ? @"Play" : @"Try Anyway";
        CGFloat tw = text_w(t, a), x = round(NSMidX(pr) - (tw + 22) / 2);
        symbol(@"play.fill", NSMakeRect(x, y, 16, 42), 14, NSColor.whiteColor);
        text(t, NSMakeRect(x + 22, y + 11.5, tw + 4, 20), a);
    }
    y += 42 + 22;

    if (draw) text(@"Settings", NSMakeRect(kDP + 2, y, 200, 18), attrs(13, NSFontWeightSemibold, kText()));
    if ([prefs() dictionaryForKey:opt_key(g)].count) {
        NSDictionary* a = attrs(12, NSFontWeightMedium, hovered(2) ? rgb(0x7fb3ff) : kAccent(), NSTextAlignmentRight);
        NSRect rr = NSMakeRect(kDP + w - 60, y - 2, 60, 20);
        hit(rr, 2);
        if (draw) text(@"Reset", NSMakeRect(rr.origin.x, y + 1, 58, 16), a);
    }
    y += 26;

    auto rows = opt_rows(g, false);
    if (draw) fill(NSMakeRect(kDP, y, w, rows.size() * kRowH), 10, rgb(0xffffff, 0.05));
    for (size_t i = 0; i < rows.size(); i++) {
        int o = rows[i];
        const Opt& op = kOpts[o];
        bool en = opt_enabled(g, o);
        NSRect r = NSMakeRect(kDP, y + i * kRowH, w, kRowH);
        if (en) hit(r, 1, o);
        if (!draw) continue;
        if (i) { [kLine() setFill]; NSRectFillUsingOperation(NSMakeRect(r.origin.x + 12, r.origin.y, w - 24, 1), NSCompositingOperationSourceOver); }
        if (L.opt_focus == o) { fill(NSInsetRect(r, 2, 2), 8, [kAccent() colorWithAlphaComponent:0.22]); stroke(NSInsetRect(r, 2, 2), 8, kAccent(), 2); }
        else if (en && hovered(1, o)) fill(NSInsetRect(r, 2, 2), 8, rgb(0xffffff, 0.06));
        text(@(op.label), NSMakeRect(r.origin.x + 12, r.origin.y + 10, w - 120, 17), attrs(13, NSFontWeightRegular, en ? kText() : kFaint()));
        int v = get_opt(g, o);
        CGFloat rx = NSMaxX(r) - 12;
        if (op.toggle) {
            NSRect t = NSMakeRect(rx - 36, r.origin.y + 8, 36, 20);
            fill(t, 10, v ? kAccent() : rgb(0xffffff, 0.16));
            fill(NSMakeRect(v ? NSMaxX(t) - 18 : t.origin.x + 2, t.origin.y + 2, 16, 16), 8, NSColor.whiteColor);
        } else {
            NSString* s = en ? @(op.vals[v].second) : @"Not used";
            NSColor* c = !en ? kFaint() : v != op.dflt ? rgb(0x7fb3ff) : kDim();
            CGFloat pad = en ? 18 : 0;
            text(s, NSMakeRect(rx - 140 - pad, r.origin.y + 10, 140, 17), attrs(13, NSFontWeightMedium, c, NSTextAlignmentRight));
            if (en) symbol(L.opt_focus == o ? @"chevron.left.chevron.right" : @"chevron.up.chevron.down", NSMakeRect(rx - 14, r.origin.y, 16, kRowH), 10, kDim());
        }
    }
    y += rows.size() * kRowH + 24;
    if (!g.pkg.empty()) {
        if (draw) {
            text(@"Package", NSMakeRect(kDP + 2, y, 200, 18), attrs(13, NSFontWeightSemibold, kText()));
            NSString* sz = [NSByteCountFormatter stringFromByteCount:int64_t(g.pkg_size) countStyle:NSByteCountFormatterCountStyleFile];
            text([NSString stringWithFormat:@"%@ · %@", S(g.pkg).lastPathComponent, sz], NSMakeRect(kDP + 2, y + 22, w - 4, 16), attrs(12, NSFontWeightRegular, kDim()));
        }
        y += 48;
        CGFloat hw = floor((w - 10) / 2);
        NSRect b1 = NSMakeRect(kDP, y, hw, 32), b2 = NSMakeRect(kDP + w - hw, y, hw, 32);
        hit(b1, HReveal); hit(b2, HRemove);
        if (draw) { button(b1, @"Show in Finder", @"folder", false); button(b2, @"Remove", @"minus.circle", false); }
        y += 56;
    }
    return std::max(y, minh);
}

static void layout_detail() {
    if (!L.detail) return;
    CGFloat mh = L.dscroll.contentSize.height;
    [L.detail setFrameSize:NSMakeSize(kDW, detail_pass(false, mh))];
    L.detail.needsDisplay = YES;
}

static void scroll_to_opt() {
    for (auto& h : g_hits) if (h.kind == 1 && h.arg == L.opt_focus) [L.detail scrollRectToVisible:NSInsetRect(h.r, 0, -24)];
}
static void focus_opts(bool on) {
    Game* g = cur_game();
    L.opt_focus = on && g && g->installed() ? opt_rows(*g, true)[0] : -1;
    if (L.opt_focus >= 0) { [L.win makeFirstResponder:L.grid]; scroll_to_opt(); }
    redraw_all();
}
static void move_opt(int d) {
    Game* g = cur_game();
    if (!g) return;
    auto r = opt_rows(*g, true);
    int i = int(std::find(r.begin(), r.end(), L.opt_focus) - r.begin());
    L.opt_focus = r[std::clamp(i + d, 0, int(r.size()) - 1)];
    scroll_to_opt();
    L.detail.needsDisplay = YES;
}

@implementation LDetail
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }
- (void)drawRect:(NSRect)r { detail_pass(true, L.dscroll.contentSize.height); }
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea* t in self.trackingAreas) [self removeTrackingArea:t];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                                                    NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
}
- (void)mouseMoved:(NSEvent*)e {
    int i = hit_at([self convertPoint:e.locationInWindow fromView:nil]);
    if (i != g_dhover) { g_dhover = i; self.needsDisplay = YES; }
}
- (void)mouseExited:(NSEvent*)e { g_dhover = -1; self.needsDisplay = YES; }
- (void)mouseDown:(NSEvent*)e {
    [self.window makeFirstResponder:L.grid];
    if (L.opt_focus >= 0 || L.pad_mode) { L.opt_focus = -1; L.pad_mode = false; redraw_all(); }
    int i = hit_at([self convertPoint:e.locationInWindow fromView:nil]);
    Game* g = cur_game();
    if (i < 0 || !g) return;
    Hit h = g_hits[i];
    g_dhover = i;
    if (h.kind == 0) {
        g_pressed = true; self.needsDisplay = YES;
        bool in = true;
        for (;;) {
            NSEvent* n = [self.window nextEventMatchingMask:NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDragged];
            in = NSPointInRect([self convertPoint:n.locationInWindow fromView:nil], h.r);
            g_pressed = in; self.needsDisplay = YES;
            if (n.type == NSEventTypeLeftMouseUp) break;
        }
        g_pressed = false;
        if (in) play();
    } else if (h.kind == HOpen) pkg_choose(L.win);
    else if (h.kind == HGuide) show_guide(*g);
    else if (h.kind == HCopy) copy_cmd(g);
    else if (h.kind == HReveal) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:S(g->pkg)]]];
    else if (h.kind == HRemove) remove_package();
    else if (h.kind == 2) {
        [prefs() removeObjectForKey:opt_key(*g)];
        g_dhover = -1;
        layout_detail();
    } else if (kOpts[h.arg].toggle) {
        set_opt(*g, h.arg, !get_opt(*g, h.arg));
        layout_detail();
    } else {
        NSMenu* m = [NSMenu new];
        NSMenuItem* cur = nil;
        const Opt& op = kOpts[h.arg];
        for (int k = 0; k < int(op.vals.size()); k++) {
            NSMenuItem* it = [m addItemWithTitle:@(op.vals[k].second) action:@selector(doOpt:) keyEquivalent:@""];
            it.target = L.ctl; it.tag = h.arg * 100 + k;
            if (k == get_opt(*g, h.arg)) { it.state = NSControlStateValueOn; cur = it; }
        }
        m.minimumWidth = 140;
        [m popUpMenuPositioningItem:cur atLocation:NSMakePoint(NSMaxX(h.r) - 150, NSMidY(h.r) + 10) inView:self];
        g_dhover = -1; self.needsDisplay = YES;
    }
}
@end

// ---------------------------------------------------------------- state changes
static void select_cell(int i, bool scroll) {
    if (i < 0 || i >= int(L.cells.size())) return;
    bool changed = !cur_game() || L.cells[L.sel].game != L.cells[i].game;
    L.sel = i;
    L.last = cur_game()->def.id;
    if (scroll) {
        NSRect r = NSInsetRect(L.cells[i].frame, 0, -18);
        if (L.cells[i].row == 0 && !g_welcome) { r.size.height += r.origin.y; r.origin.y = 0; }
        [L.grid scrollRectToVisible:r];
    }
    L.grid.needsDisplay = YES;
    if (changed) {
        L.footer.needsDisplay = YES;
        g_dhover = -1;
        layout_detail();
        [L.detail scrollPoint:NSZeroPoint];
    }
}

static void refresh() {
    std::string keep = cur_game() ? cur_game()->def.id : L.last;
    NSArray* words = [L.query.lowercaseString componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    L.shown.clear();
    for (int i = 0; i < int(L.games.size()); i++) {
        Game& g = L.games[i];
        if (L.only_playable && !(g.playable() && g.installed())) continue;
        bool ok = true;
        for (NSString* w in words) if (w.length && [g.hay rangeOfString:w options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch].location == NSNotFound) ok = false;
        if (ok) L.shown.push_back(i);
    }
    auto G = [](int i) -> Game& { return L.games[i]; };
    auto by_title = [&](int a, int b) { return [G(a).title localizedStandardCompare:G(b).title] == NSOrderedAscending; };
    std::stable_sort(L.shown.begin(), L.shown.end(), [&](int a, int b) {
        Game &x = G(a), &y = G(b);
        if (x.installed() != y.installed()) return x.installed();
        switch (L.sort) {
        case SortTitle: return by_title(a, b);
        case SortYearNew: return x.def.year != y.def.year ? x.def.year > y.def.year : by_title(a, b);
        case SortYearOld: return x.def.year != y.def.year ? x.def.year < y.def.year : by_title(a, b);
        case SortRecent: return x.played != y.played ? x.played > y.played : by_title(a, b);
        case SortStatus: { int p = status_rank(x.def.status), q = status_rank(y.def.status); return p != q ? p < q : by_title(a, b); }
        default: return x.def.num < y.def.num;
        }
    });
    L.cells.clear(); L.sel = -1;
    layout_grid();
    for (int i = 0; i < int(L.cells.size()); i++) if (G(L.cells[i].game).def.id == keep) { L.sel = i; break; }
    if (!cur_game() || !cur_game()->installed()) L.opt_focus = -1;
    L.filter.selectedSegment = L.only_playable;
    [L.sortb selectItemAtIndex:L.sort];
    if (![L.search.stringValue isEqualToString:L.query]) L.search.stringValue = L.query;
    g_dhover = -1;
    layout_detail();
    redraw_all();
}

static void set_filter(bool p) {
    L.only_playable = p;
    [prefs() setBool:p forKey:@"lib.playable"];
    refresh();
    [L.grid scrollPoint:NSZeroPoint];
    select_cell(L.sel);
}
static void set_sort(Sort s) {
    L.sort = s;
    [prefs() setInteger:s forKey:@"lib.sort"];
    refresh();
    [L.grid scrollPoint:NSZeroPoint];
    select_cell(L.sel);
}
static void set_query(NSString* q) {
    L.query = [q copy] ?: @"";
    refresh();
    [L.grid scrollPoint:NSZeroPoint];
    if (L.query.length && !L.cells.empty()) {
        // Prefer a title that starts with the query.
        int best = 0;
        bool inst = L.games[L.cells[0].game].installed();
        for (int i = 0; i < int(L.cells.size()); i++)
            if (L.games[L.cells[i].game].installed() == inst && [L.games[L.cells[i].game].title.lowercaseString hasPrefix:L.query.lowercaseString]) { best = i; break; }
        L.sel = -1;
        select_cell(best);
    } else select_cell(L.sel);
}

static void launch(Game* g) {
    L.argv = argv_for(*g);
    L.last = g->def.id;
    g->played = NSDate.date.timeIntervalSince1970;
    NSMutableDictionary* d = [[prefs() dictionaryForKey:@"lib.recent"] mutableCopy] ?: [NSMutableDictionary new];
    d[g->id] = @(g->played);
    [prefs() setObject:d forKey:@"lib.recent"];
    [prefs() setObject:g->id forKey:@"lib.last"];
    [prefs() synchronize];
    finish(true);
}

static void play() {
    Game* g = cur_game();
    if (L.chosen || child_running()) return;
    if (!g || !g->installed()) { if (!L.script_on) NSBeep(); return; }
    launch(g);
}

static Game make_game(const GameDef& d);
static void reveal(const std::string& id) {
    L.query = @""; L.last = id; L.cells.clear(); L.sel = -1; L.opt_focus = -1;
    for (auto& g : L.games) if (g.def.id == id && !g.playable()) L.only_playable = false;
    refresh();
    select_cell(L.sel);
}

// A .w98 opened from Finder plays at once; one chosen or dropped is added to the library. Both are remembered.
static Game g_pkg;
static void open_package(const std::string& path, bool now) {
    if (L.chosen || child_running()) return;
    PackMeta m;
    if (!pkg_read(path, m)) return;
    g_pkg = make_game(m.def);
    g_pkg.pkg = pkg_remember(path, m.def.id);
    reload(true);
    if (now) { launch(&g_pkg); return; }
    reveal(m.def.id);
}

static void remove_package() {
    Game* g = cur_game();
    if (!g || g->pkg.empty()) return;
    if (!L.script_on) {
        NSAlert* a = [NSAlert new];
        a.messageText = [NSString stringWithFormat:@"Remove “%@” from the library?", g->title];
        a.informativeText = [NSString stringWithFormat:@"The file “%@” and your saved games are kept. Open the package again to bring it back.", S(g->pkg).lastPathComponent];
        [a addButtonWithTitle:@"Remove"]; [a addButtonWithTitle:@"Cancel"];
        if ([a runModal] != NSAlertFirstButtonReturn) return;
    }
    pkg_forget(std::string(g->pkg));
    L.opt_focus = -1;
    reload(true);
}

static std::string guide_for(Game& g) {
    std::string p = L.root + "/docs/install/" + g.def.id + ".md";
    return file_exists(p) ? p : "";
}
static void show_guide(Game& g) {
    std::string p = guide_for(g);
    if (p.empty()) return;
    NSURL* u = [NSURL fileURLWithPath:S(p)];
    if (![NSWorkspace.sharedWorkspace openURL:u]) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[u]];
}

static void finish(bool chosen) {
    L.chosen = chosen;
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                    windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}

// ---------------------------------------------------------------- gamepad
static void poll_pad() {
    static uint32_t held;
    static double next[4];
    static bool armed;
    GCExtendedGamepad* g = GCController.current.extendedGamepad;
    if (!g) for (GCController* c in GCController.controllers) if ((g = c.extendedGamepad)) break;
    if (!g != !L.pad_on) { L.pad_on = g != nil; if (!g) L.pad_mode = false; redraw_all(); }
    if (!g) { held = 0; return; }
    float x = g.leftThumbstick.xAxis.value, y = g.leftThumbstick.yAxis.value;
    bool b[PCount] = {g.dpad.up.pressed || y > 0.55f, g.dpad.down.pressed || y < -0.55f, g.dpad.left.pressed || x < -0.55f,
                      g.dpad.right.pressed || x > 0.55f, g.buttonA.pressed, g.buttonB.pressed, g.buttonX.pressed, g.buttonY.pressed,
                      g.leftShoulder.pressed, g.rightShoulder.pressed, g.buttonMenu.pressed};
    uint32_t s = 0;
    for (int i = 0; i < PCount; i++) if (b[i]) s |= 1u << i;
    // Ignore input while inactive, and buttons still held from the game that just exited.
    if (!NSApp.active || !L.win.isVisible || child_running()) { armed = false; held = s; return; }
    if (!armed) { held = s; if (!s) armed = true; return; }
    double now = CACurrentMediaTime();
    uint32_t down = s & ~held;
    held = s;
    for (int i = 0; i < PCount; i++) {
        bool fire = down >> i & 1;
        if (i < 4) {
            if (fire) next[i] = now + 0.38;
            else if ((s >> i & 1) && now >= next[i]) { fire = true; next[i] = now + 0.11; }
        }
        if (!fire) continue;
        if (NSApp.modalWindow) {
            if (i == PA || i == PB) [NSApp stopModalWithCode:i == PA ? NSAlertFirstButtonReturn : NSAlertSecondButtonReturn];
            continue;
        }
        if (!L.pad_mode) { L.pad_mode = true; [L.win makeFirstResponder:L.grid]; redraw_all(); }
        nav(Pad(i));
        if (L.chosen) { armed = false; return; }
    }
}

// ---------------------------------------------------------------- controller
@interface LController : NSObject <NSWindowDelegate, NSApplicationDelegate, NSSearchFieldDelegate, NSMenuItemValidation>
@end
@implementation LController
- (BOOL)windowShouldClose:(NSWindow*)w { if (!child_running()) finish(false); return NO; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)a {
    if (child_running()) { kill_child(); return NSTerminateNow; }
    finish(false);
    return NSTerminateCancel;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication*)a hasVisibleWindows:(BOOL)v {
    if (child_running()) { focus_child(); return NO; }
    return YES;
}
- (void)application:(NSApplication*)a openURLs:(NSArray<NSURL*>*)urls { pkg_open(urls); }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return pkg_drag(d); }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d { return pkg_drop(d); }
- (void)doOpenPackage:(id)s { pkg_choose(L.win); }
- (void)doRemove:(id)s { remove_package(); }
- (void)doReveal:(id)s { if (Game* g = cur_game(); g && !g->pkg.empty()) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:S(g->pkg)]]]; }
- (void)doGuide:(id)s { if (Game* g = cur_game()) show_guide(*g); }
- (void)doFolder:(id)s { open_folder(); }
- (void)doReload:(id)s { reload(true); }
- (void)applicationDidBecomeActive:(NSNotification*)n { if (L.win && !L.chosen && !child_running() && !L.script_on) reload(); }
- (void)doQuit:(id)s { if (child_running()) { kill_child(); exit(0); } finish(false); }
- (void)doPlay:(id)s { play(); }
- (void)doFind:(id)s { [L.win makeFirstResponder:L.search]; }
- (void)doFilter:(NSSegmentedControl*)s { set_filter(s.selectedSegment == 1); [L.win makeFirstResponder:L.grid]; }
- (void)doFilterItem:(NSMenuItem*)s { set_filter(s.tag == 1); }
- (void)doSort:(NSPopUpButton*)s { set_sort(Sort(s.indexOfSelectedItem)); [L.win makeFirstResponder:L.grid]; }
- (void)doSortItem:(NSMenuItem*)s { set_sort(Sort(s.tag)); }
- (void)doSettings:(id)s { focus_opts(L.opt_focus < 0); }
- (void)doOpt:(NSMenuItem*)s { if (Game* g = cur_game()) { set_opt(*g, int(s.tag / 100), int(s.tag % 100)); layout_detail(); } }
- (void)doReset:(id)s { if (Game* g = cur_game()) { [prefs() removeObjectForKey:opt_key(*g)]; layout_detail(); } }
- (void)doForget:(id)s {
    Game* g = cur_game(); if (!g) return;
    g->played = 0;
    NSMutableDictionary* d = [[prefs() dictionaryForKey:@"lib.recent"] mutableCopy];
    [d removeObjectForKey:g->id];
    if (d) [prefs() setObject:d forKey:@"lib.recent"];
    refresh();
}
- (void)doLog:(id)s { if (Game* g = cur_game()) [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:log_path(g->def.id)]]; }
- (void)doLogs:(id)s {
    [NSFileManager.defaultManager createDirectoryAtPath:log_dir() withIntermediateDirectories:YES attributes:nil error:nil];
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:log_dir()]];
}
- (BOOL)validateMenuItem:(NSMenuItem*)i {
    if (child_running()) return i.action == @selector(doQuit:);
    Game* g = cur_game();
    SEL a = i.action;
    if (a == @selector(doFilterItem:)) i.state = (i.tag == 1) == L.only_playable;
    if (a == @selector(doSortItem:)) i.state = i.tag == L.sort;
    if (a == @selector(doPlay:) || a == @selector(doSettings:)) return g && g->installed();
    if (a == @selector(doRemove:) || a == @selector(doReveal:)) return g && !g->pkg.empty();
    if (a == @selector(doReset:)) return g && [prefs() dictionaryForKey:opt_key(*g)].count;
    if (a == @selector(doLog:)) return g && [NSFileManager.defaultManager fileExistsAtPath:log_path(g->def.id)];
    return YES;
}
- (void)controlTextDidChange:(NSNotification*)n { set_query(L.search.stringValue); }
- (void)doSearch:(id)s { if (![L.search.stringValue isEqualToString:L.query]) set_query(L.search.stringValue); }
- (BOOL)control:(NSControl*)c textView:(NSTextView*)tv doCommandBySelector:(SEL)s {
    if (child_running()) return YES;
    if (s == @selector(insertNewline:)) { play(); return YES; }
    if (s == @selector(moveDown:)) { [L.win makeFirstResponder:L.grid]; return YES; }
    if (s == @selector(cancelOperation:)) { set_query(@""); [L.win makeFirstResponder:L.grid]; return YES; }
    return NO;
}
@end

static NSMenuItem* mitem(NSMenu* m, NSString* t, SEL a, NSString* k = @"", int tag = 0, bool own = true) {
    NSMenuItem* i = [m addItemWithTitle:t action:a keyEquivalent:k];
    if (own) i.target = L.ctl;
    i.tag = tag;
    return i;
}
static NSMenu* msub(NSMenu* m, NSString* t) {
    NSMenu* s = [[NSMenu alloc] initWithTitle:t];
    [m addItemWithTitle:t action:nil keyEquivalent:@""].submenu = s;
    return s;
}
static void build_menu() {
    NSMenu* bar = [NSMenu new];
    NSMenu* app = msub(bar, @"w98");
    mitem(app, @"About w98", @selector(orderFrontStandardAboutPanel:), @"", 0, false);
    [app addItem:NSMenuItem.separatorItem];
    mitem(app, @"Hide w98", @selector(hide:), @"h", 0, false);
    [app addItem:NSMenuItem.separatorItem];
    mitem(app, @"Quit w98", @selector(doQuit:), @"q");

    NSMenu* file = msub(bar, @"Game");
    mitem(file, @"Play", @selector(doPlay:), @"o");
    mitem(file, @"Open Game Package…", @selector(doOpenPackage:), @"O");
    mitem(file, @"Show Packages Folder", @selector(doFolder:));
    mitem(file, @"Show in Finder", @selector(doReveal:));
    mitem(file, @"Remove from Library…", @selector(doRemove:));
    [file addItem:NSMenuItem.separatorItem];
    mitem(file, @"Game Settings", @selector(doSettings:), @",");
    mitem(file, @"Reset Settings", @selector(doReset:));
    [file addItem:NSMenuItem.separatorItem];
    mitem(file, @"Show Last Log", @selector(doLog:), @"l");
    mitem(file, @"Open Logs Folder", @selector(doLogs:));
    [file addItem:NSMenuItem.separatorItem];
    mitem(file, @"Close", @selector(performClose:), @"w", 0, false);

    NSMenu* edit = msub(bar, @"Edit");
    mitem(edit, @"Cut", @selector(cut:), @"x", 0, false);
    mitem(edit, @"Copy", @selector(copy:), @"c", 0, false);
    mitem(edit, @"Paste", @selector(paste:), @"v", 0, false);
    mitem(edit, @"Select All", @selector(selectAll:), @"a", 0, false);
    [edit addItem:NSMenuItem.separatorItem];
    mitem(edit, @"Find", @selector(doFind:), @"f");

    NSMenu* view = msub(bar, @"View");
    mitem(view, @"All Games", @selector(doFilterItem:), @"1", 0);
    mitem(view, @"Playable Games", @selector(doFilterItem:), @"2", 1);
    [view addItem:NSMenuItem.separatorItem];
    NSMenu* sort = msub(view, @"Sort By");
    for (int i = 0; i < SortCount; i++) mitem(sort, @(kSorts[i]), @selector(doSortItem:), @"", i);
    mitem(view, @"Refresh", @selector(doReload:), @"r");

    NSMenu* win = msub(bar, @"Window");
    mitem(win, @"Minimize", @selector(performMiniaturize:), @"m", 0, false);
    mitem(win, @"Zoom", @selector(performZoom:), @"", 0, false);
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = win;
}

// ---------------------------------------------------------------- test hooks
static void capture(NSWindow* w, NSString* path) {
    [w displayIfNeeded];
    [CATransaction flush];
    NSData* png = nil;
    // The window server's composite of our own window is the most faithful; fall back to offscreen drawing.
    typedef CGImageRef (*Fn)(CGRect, uint32_t, uint32_t, uint32_t);
    auto fn = getenv("W98_SHOT_OFFSCREEN") ? nullptr : (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (fn) if (CGImageRef im = fn(CGRectNull, 1 << 3, uint32_t(w.windowNumber), 1)) {
        if (CGImageGetWidth(im) > 1)
            png = [[[NSBitmapImageRep alloc] initWithCGImage:im] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        CGImageRelease(im);
    }
    if (!png) {
        NSView* v = w.contentView.superview ?: w.contentView;
        NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
        [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
        png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    }
    [png writeToFile:path atomically:YES];
    fprintf(stderr, "launcher: shot %s\n", path.UTF8String);
}

static void after(double s, void (^b)()) {
    NSTimer* t = [NSTimer timerWithTimeInterval:s repeats:NO block:^(NSTimer*) { b(); }];
    [NSRunLoop.mainRunLoop addTimer:t forMode:NSRunLoopCommonModes];
}

static void send_key(const std::string& k) {
    static std::map<std::string, std::pair<int, unichar>> m = {{"left", {123, NSLeftArrowFunctionKey}}, {"right", {124, NSRightArrowFunctionKey}},
        {"down", {125, NSDownArrowFunctionKey}}, {"up", {126, NSUpArrowFunctionKey}}, {"return", {36, 13}}, {"tab", {48, 9}},
        {"esc", {53, 27}}, {"space", {49, ' '}}, {"end", {119, NSEndFunctionKey}}, {"home", {115, NSHomeFunctionKey}}};
    auto it = m.find(k);
    int code = it != m.end() ? it->second.first : 0;
    unichar ch = it != m.end() ? it->second.second : unichar(k[0]);
    NSString* s = [NSString stringWithCharacters:&ch length:1];
    for (NSEventType t : {NSEventTypeKeyDown, NSEventTypeKeyUp})
        [L.win sendEvent:[NSEvent keyEventWithType:t location:NSZeroPoint modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
                                      windowNumber:L.win.windowNumber context:nil characters:s charactersIgnoringModifiers:s isARepeat:NO keyCode:code]];
}
static void send_click(NSView* v, NSPoint p, int n) {
    NSPoint w = [v convertPoint:p toView:nil];
    for (int i = 1; i <= n; i++) {
        auto ev = [&](NSEventType t) { return [NSEvent mouseEventWithType:t location:w modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
                                                             windowNumber:L.win.windowNumber context:nil eventNumber:0 clickCount:i pressure:1]; };
        [NSApp postEvent:ev(NSEventTypeLeftMouseUp) atStart:NO];
        [v mouseDown:ev(NSEventTypeLeftMouseDown)];
    }
}

static void run_script();
static void script_cmd(const std::string& line) {
    std::istringstream in(line); std::string c, a; in >> c; std::getline(in >> std::ws, a);
    auto find = [&](const std::string& id) { for (int i = int(L.cells.size()) - 1; i >= 0; i--) if (L.games[L.cells[i].game].def.id == id) return i; return -1; };
    if (c == "shot") capture(L.win, S(a));
    else if (c == "key") send_key(a);
    else if (c == "type") for (char ch : a) send_key(std::string(1, ch));
    else if (c == "search") set_query(S(a));
    else if (c == "filter") set_filter(a == "playable");
    else if (c == "sort") set_sort(Sort(atoi(a.c_str())));
    else if (c == "select") select_cell(find(a));
    else if (c == "click" || c == "dclick") { int i = find(a); if (i >= 0) { select_cell(i); send_click(L.grid, NSMakePoint(NSMidX(L.cells[i].art), NSMidY(L.cells[i].art)), c == "click" ? 1 : 2); } }
    else if (c == "press") { for (auto h : g_hits) if (h.kind == 0) send_click(L.detail, NSMakePoint(NSMidX(h.r), NSMidY(h.r)), 1); }
    else if (c == "toggle") { for (auto h : g_hits) if (h.kind == 1 && a == kOpts[h.arg].key) send_click(L.detail, NSMakePoint(NSMidX(h.r), NSMidY(h.r)), 1); }
    else if (c == "opt") {
        std::istringstream o(a); std::string k; int v = 0; o >> k >> v;
        for (int i = 0; i < OCount; i++) if (k == kOpts[i].key && cur_game()) set_opt(*cur_game(), i, v);
        layout_detail();
    }
    else if (c == "recent") {
        std::istringstream o(a); std::string id; double t = NSDate.date.timeIntervalSince1970 - 600;
        for (; o >> id; t -= 40000) for (auto& g : L.games) if (g.def.id == id) g.played = t;
        refresh();
    }
    else if (c == "note") { if (cur_game()) { cur_game()->note = S(a); layout_detail(); } }
    else if (c == "size") { int w = 0, h = 0; sscanf(a.c_str(), "%d %d", &w, &h); [L.win setContentSize:NSMakeSize(w, h)]; }
    else if (c == "pad") {
        static const char* n[PCount] = {"up", "down", "left", "right", "a", "b", "x", "y", "lb", "rb", "start"};
        L.pad_mode = L.pad_on = true; redraw_all();
        for (int i = 0; i < PCount; i++) if (a == n[i]) nav(Pad(i));
    }
    else if (c == "state") {
        std::string av; if (cur_game()) for (auto& s : argv_for(*cur_game())) av += s + " ";
        fprintf(stderr, "launcher: state shown=%zu recent=%d sel=%s opt=%d filter=%d sort=%d query='%s' visible=%d active=%d argv=%s\n", L.shown.size(), L.nrecent,
                cur_game() ? cur_game()->def.id.c_str() : "-", L.opt_focus, L.only_playable, int(L.sort), L.query.UTF8String, int(L.win.isVisible), int(NSApp.active), av.c_str());
    }
    else if (c == "hits") {
        for (NSView* v : @[(NSView*)L.search, L.filter, L.sortb]) {
            NSPoint p = [v convertPoint:NSMakePoint(NSMidX(v.bounds), NSMidY(v.bounds)) toView:nil];
            NSView* h = [L.win.contentView.superview hitTest:p];
            fprintf(stderr, "launcher: hit %s -> %s\n", v.className.UTF8String, h.className.UTF8String);
        }
    }
    else if (c == "lib") {
        int pk = 0; for (auto& g : L.games) pk += !g.pkg.empty();
        std::string o; if (cur_game() && cur_game()->installed()) for (int r : opt_rows(*cur_game(), false)) o += std::string(kOpts[r].key) + ",";
        fprintf(stderr, "launcher: lib total=%zu installed=%d packages=%d welcome=%d sel=%s opts=%s\n", L.games.size(), L.ninstalled, pk, g_welcome,
                cur_game() ? cur_game()->def.id.c_str() : "-", o.c_str());
    }
    else if (c == "remove") remove_package();
    else if (c == "reload") reload();
    else if (c == "open") [L.ctl application:NSApp openURLs:@[[NSURL fileURLWithPath:S(a)]]];
    else if (c == "drop") { fprintf(stderr, "launcher: drop %s\n", pkg_test_drop(L.win, a) ? "accepted" : "refused"); L.script.push_front("wait"); }
    else if (c == "quit") finish(false);
}
static void run_script() {
    after(0.25, ^{
        if (L.script.empty()) { finish(false); return; }
        std::string c = L.script.front(); L.script.pop_front();
        script_cmd(c);
        if (!L.chosen && c != "quit") run_script();
    });
}

// ---------------------------------------------------------------- setup
static Game make_game(const GameDef& d) {
    Game g; g.def = d;
    if (g.def.gfx.empty() && game_is_dos(d)) g.def.gfx = "dos";
    g.id = S(d.id); g.title = S(d.title.empty() ? d.id : d.title);
    g.gfx = gfx_name(g.def.gfx); g.status = status_name(d.status); g.note = S(d.note); g.genre = genre_name(d.controls);
    g.hay = [NSString stringWithFormat:@"%@ %@ %d %@ %s %@ %@", g.title, g.id, d.year, g.gfx, g.def.gfx.c_str(), g.status, g.genre];
    return g;
}

static std::string lib_stamp() {
    std::string s = pkg_stamp(L.root);
    for (auto& d : games_load(L.root + "/games")) s += game_missing(d, L.root).empty() ? '1' : '0';
    return s;
}

static void load_games() {
    NSDictionary* recent = [prefs() dictionaryForKey:@"lib.recent"];
    L.stamp = lib_stamp();
    L.games.clear(); L.ninstalled = 0;
    std::map<std::string, Package> pkgs;
    for (auto& p : pkg_scan(L.root)) { std::string id = p.meta.def.id; pkgs[id] = std::move(p); }
    auto add = [&](Game g) {
        const std::string& id = g.def.id;
        if (!g.pkg.empty()) {
            std::string c, s; pkg_art(g.pkg, c, s);
            g.shot = load_bytes(s, 1000, true); g.cover = load_bytes(c, 600);
        }
        if (!g.shot) g.shot = load_image(L.root + "/data/art/shots/" + id + ".jpg", 1000, true);
        if (!g.cover) g.cover = load_image(L.root + "/data/art/covers/" + id + ".jpg", 600);
        if (!g.cover) { g.cover = g.shot; g.cover_is_shot = true; }
        g.glow = glow_of(g.shot ?: g.cover);
        g.played = [recent[g.id] doubleValue];
        if (g.installed()) L.ninstalled++;
        else g.status = @"Not Installed";
        L.games.push_back(g);
    };
    auto from_pkg = [&](Package& p) { Game g = make_game(p.meta.def); g.pkg = p.path; g.pkg_size = p.size; return g; };
    int top = 0;
    for (auto& d : games_load(L.root + "/games")) {
        top = std::max(top, d.num);
        std::string miss = game_missing(d, L.root);
        auto it = pkgs.find(d.id);
        // A package stands in for a catalog game that isn't installed; a working local install keeps its own saves.
        if (it != pkgs.end()) {
            if (!miss.empty()) {
                Game g = from_pkg(it->second);
                if (!g.def.num) g.def.num = d.num;
                pkgs.erase(it);
                add(g);
                continue;
            }
            pkgs.erase(it);
        }
        Game g = make_game(d); g.missing = miss;
        add(g);
    }
    for (auto& [id, p] : pkgs) {
        Game g = from_pkg(p);
        if (!g.def.num) g.def.num = ++top;
        add(g);
    }
}

static void reload(bool force) {
    if (!force && lib_stamp() == L.stamp) return;
    if (cur_game()) L.last = cur_game()->def.id;
    L.cells.clear(); L.sel = -1; L.hover = -1;
    load_games();
    refresh();
}

static NSScrollView* make_scroll(NSView* doc) {
    NSScrollView* s = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 400, 400)];
    s.drawsBackground = NO;
    s.hasVerticalScroller = YES;
    s.autohidesScrollers = YES;
    s.scrollerStyle = NSScrollerStyleOverlay;
    s.automaticallyAdjustsContentInsets = NO;
    s.documentView = doc;
    return s;
}

static void build() {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    L.ctl = [LController new];
    pkg_listen(open_package);
    if (pkg_hidden()) [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    NSApp.delegate = L.ctl;
    build_menu();
    [NSApp finishLaunching];

    if (testing() && !getenv("W98_PREFS")) [prefs() removePersistentDomainForName:@"com.w98.prefs.test"];
    load_games();
    [prefs() registerDefaults:@{@"lib.sort": @(int(SortStatus))}];
    L.only_playable = [prefs() boolForKey:@"lib.playable"];
    L.sort = Sort(std::clamp<long>([prefs() integerForKey:@"lib.sort"], 0, SortCount - 1));
    L.last = C([prefs() stringForKey:@"lib.last"]);

    NSRect vis = NSScreen.mainScreen.visibleFrame;
    NSSize sz = NSMakeSize(std::min(1240.0, vis.size.width - 40), std::min(820.0, vis.size.height - 40));
    NSWindow* w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, sz.width, sz.height)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                                                        NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView
                                                backing:NSBackingStoreBuffered defer:NO];
    L.win = w;
    w.releasedWhenClosed = NO;
    w.title = @"w98 Library";
    w.titleVisibility = NSWindowTitleHidden;
    w.titlebarAppearsTransparent = YES;
    w.toolbar = [[NSToolbar alloc] initWithIdentifier:@"lib"];  // empty toolbar: centers the traffic lights in the header
    w.toolbarStyle = NSWindowToolbarStyleUnified;
    w.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    w.backgroundColor = kBg();
    w.contentMinSize = NSMakeSize(940, 560);
    w.tabbingMode = NSWindowTabbingModeDisallowed;
    w.delegate = L.ctl;
    pkg_accept_drops(w);

    LRoot* root = [[LRoot alloc] initWithFrame:NSMakeRect(0, 0, sz.width, sz.height)];
    L.rootv = root;
    L.header = [LHeader new];
    L.footer = [LFooter new];
    L.grid = [[LGrid alloc] initWithFrame:NSMakeRect(0, 0, 400, 400)];
    L.detail = [[LDetail alloc] initWithFrame:NSMakeRect(0, 0, kDW, 400)];
    L.scroll = make_scroll(L.grid);
    L.dscroll = make_scroll(L.detail);
    for (NSView* v : @[(NSView*)L.header, L.scroll, L.footer, L.dscroll]) [root addSubview:v];

    L.search = [NSSearchField new];
    L.search.placeholderString = @"Search games";
    L.search.delegate = L.ctl;
    L.search.target = L.ctl; L.search.action = @selector(doSearch:);
    L.search.sendsSearchStringImmediately = YES;
    L.filter = [NSSegmentedControl segmentedControlWithLabels:@[@"All", @"Playable"] trackingMode:NSSegmentSwitchTrackingSelectOne
                                                       target:L.ctl action:@selector(doFilter:)];
    L.sortb = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (auto s : kSorts) [L.sortb addItemWithTitle:@(s)];
    L.sortb.target = L.ctl; L.sortb.action = @selector(doSort:);
    L.sortb.toolTip = @"Sort games";
    L.filter.refusesFirstResponder = L.sortb.refusesFirstResponder = YES;
    for (NSView* v : @[(NSView*)L.search, L.filter, L.sortb]) [L.header addSubview:v];

    w.contentView = root;
    [w center];
    if (!testing()) [w setFrameAutosaveName:@"W98Library"];
    [root relayout];
    refresh();

    if (const char* s = getenv("W98_LAUNCHER_TEST")) {
        std::stringstream ss(s); std::string c;
        while (std::getline(ss, c, ';')) if (c.find_first_not_of(' ') != c.npos) L.script.push_back(c.substr(c.find_first_not_of(' ')));
        L.script_on = true;
    } else if (const char* s = getenv("W98_LAUNCHER_SHOT")) {
        L.script = {"wait", std::string("shot ") + s};
        L.script_on = true;
    }
    if (!L.script_on) {
        (void)GCController.controllers;
        L.timer = [NSTimer timerWithTimeInterval:1 / 60.0 repeats:YES block:^(NSTimer*) { poll_pad(); }];
        [NSRunLoop.mainRunLoop addTimer:L.timer forMode:NSRunLoopCommonModes];
    }
}

static void show_error(Game* g, const RunResult& r) {
    NSAlert* a = [NSAlert new];
    a.alertStyle = NSAlertStyleWarning;
    a.messageText = [NSString stringWithFormat:@"%@ quit unexpectedly", g ? g->title : @"The game"];
    a.informativeText = S(r.reason);
    NSScrollView* sv = [NSTextView scrollableTextView];
    sv.frame = NSMakeRect(0, 0, 560, 260);
    NSTextView* tv = sv.documentView;
    tv.editable = NO;
    tv.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    tv.textContainerInset = NSMakeSize(8, 8);
    sv.wantsLayer = YES; sv.layer.cornerRadius = 8; sv.layer.masksToBounds = YES;
    tv.string = r.tail.empty() ? @"(The log is empty.)" : S(r.tail);
    a.accessoryView = sv;
    [a addButtonWithTitle:@"OK"];
    [a addButtonWithTitle:@"Open Log"];
    [tv scrollRangeToVisible:NSMakeRange(tv.string.length, 0)];
    if (L.script_on) {
        fprintf(stderr, "launcher: error shown: %s\n%s", r.reason.c_str(), r.tail.c_str());
        after(0.6, ^{
            if (!L.script.empty() && L.script.front().starts_with("shot ")) { capture(a.window, S(L.script.front().substr(5))); L.script.pop_front(); }
            [NSApp stopModalWithCode:NSAlertFirstButtonReturn];
        });
    }
    NSModalResponse m = [a runModal];
    if (m == NSAlertSecondButtonReturn) [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:S(r.log)]];
}

static RunResult g_pending;
static bool g_has_pending;

bool mac_launcher(const std::string& root, std::vector<std::string>& argv) {
    @autoreleasepool {
        if (!L.win) { L.root = root; build(); }
        else { L.opt_focus = -1; L.cells.clear(); L.sel = -1; reload(); refresh(); }
        L.chosen = false; L.argv.clear();
        if (!pkg_hidden()) [L.win makeKeyAndOrderFront:nil];
        [L.win makeFirstResponder:L.grid];
        if (!pkg_hidden()) [NSApp activateIgnoringOtherApps:YES];
        select_cell(L.sel, !g_welcome);
        if (g_has_pending) {
            g_has_pending = false;
            after(0.15, ^{
                Game* g = nullptr;
                for (auto& x : L.games) if (x.def.id == L.last) g = &x;
                if (!g && g_pkg.def.id == L.last) g = &g_pkg;
                show_error(g, g_pending);
                if (L.script_on) run_script();
            });
        } else if (L.script_on) after(0.5, ^{ run_script(); });
        pkg_ready(true);
    }
    if (!L.chosen) [NSApp run];
    pkg_ready(false);
    @autoreleasepool {
        if (!L.chosen) {
            [L.timer invalidate];
            [L.win orderOut:nil];
            return false;
        }
        argv = L.argv;
    }
    return true;
}

// Called by main() with the argv mac_launcher returned. Blocks until the game exits.
void mac_run_game(const std::vector<std::string>& argv) {
    @autoreleasepool {
        if (argv.empty()) return;
        if (L.script_on) { std::string s; for (auto& a : argv) s += a + " "; fprintf(stderr, "launcher: run %s(active=%d)\n", s.c_str(), int(NSApp.active)); }
        L.win.ignoresMouseEvents = YES;
        RunResult r = run_child(argv, L.root, L.win);
        L.win.ignoresMouseEvents = NO;
        if (L.script_on) fprintf(stderr, "launcher: child done after %.1fs crashed=%d\n", r.seconds, r.crashed);
        if (r.crashed) { g_pending = r; g_has_pending = true; }
    }
}

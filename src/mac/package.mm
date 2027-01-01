#include "package.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace mac {

static OpenFn g_open;
static std::string g_wait;
static bool g_ready;

bool pkg_hidden() { return testing() && getenv("W98_LAUNCHER_HIDDEN"); }

static bool is_pkg(NSURL* u) { return u.isFileURL && [u.pathExtension.lowercaseString isEqualToString:@"w98"]; }

static void deliver(const std::string& p) {
    if (g_ready && g_open) g_open(p, true); else g_wait = p;
}
static void add_later(NSArray<NSURL*>* urls) {
    // Start after the drag session or sheet has ended.
    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSURL* u in urls) if (g_ready && g_open) g_open(u.fileSystemRepresentation, false);
    });
}
void pkg_listen(OpenFn fn) { g_open = std::move(fn); }
void pkg_open(NSArray<NSURL*>* urls) {
    for (NSURL* u in urls) if (is_pkg(u)) { deliver(u.fileSystemRepresentation); return; }
    if (urls.count && g_ready && g_open) g_open(urls[0].fileSystemRepresentation, true);  // reports why it can't be opened
}
bool pkg_ready(bool ready) {
    g_ready = ready;
    if (!ready || g_wait.empty() || !g_open) return false;
    std::string p; p.swap(g_wait);
    g_open(p, true);
    return true;
}

static NSArray<NSURL*>* dragged(NSPasteboard* pb) {
    NSMutableArray* v = [NSMutableArray new];
    for (NSURL* u in [pb readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}])
        if (is_pkg(u)) [v addObject:u];
    return v;
}
void pkg_accept_drops(NSWindow* w) { [w registerForDraggedTypes:@[NSPasteboardTypeFileURL]]; }
NSDragOperation pkg_drag(id<NSDraggingInfo> d) { return g_ready && !child_running() && dragged(d.draggingPasteboard).count ? NSDragOperationGeneric : NSDragOperationNone; }
bool pkg_drop(id<NSDraggingInfo> d) {
    NSArray* v = dragged(d.draggingPasteboard);
    if (!v.count || !g_ready || child_running()) return false;
    add_later(v);
    return true;
}

void pkg_choose(NSWindow* w) {
    NSOpenPanel* p = [NSOpenPanel openPanel];
    p.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"w98"]];
    p.allowsMultipleSelection = YES;
    p.message = @"Choose game packages to add to your library";
    p.prompt = @"Add";
    [p beginSheetModalForWindow:w completionHandler:^(NSModalResponse r) {
        if (r == NSModalResponseOK) add_later(p.URLs);
    }];
}

bool pkg_read(const std::string& path, PackMeta& m) {
    std::string err;
    if (pack_meta(path, m, err, false)) return true;
    if (testing()) { fprintf(stderr, "launcher: cannot open package: %s\n", err.c_str()); return false; }
    NSAlert* a = [NSAlert new];
    a.alertStyle = NSAlertStyleWarning;
    a.messageText = [NSString stringWithFormat:@"“%@” can’t be opened", S(path).lastPathComponent];
    NSString* e = S(err);
    a.informativeText = e.length ? [[[e substringToIndex:1] uppercaseString] stringByAppendingFormat:@"%@.", [e substringFromIndex:1]] : @"";
    [a runModal];
    return false;
}

std::string pkg_log_id(const std::string& arg) {
    if (arg.find('/') == arg.npos) return arg;
    PackMeta m; std::string err;
    return pack_meta(arg, m, err, false) ? m.def.id : "package";
}

}  // namespace mac

// Stand-in for a real drag, used by the launcher test script.
@interface PkgTestDrag : NSObject
@property NSPasteboard* draggingPasteboard;
@end
@implementation PkgTestDrag
@end

bool mac::pkg_test_drop(NSWindow* w, const std::string& path) {
    PkgTestDrag* d = [PkgTestDrag new];
    d.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    [d.draggingPasteboard writeObjects:@[[NSURL fileURLWithPath:S(path)]]];
    id<NSDraggingDestination> t = (id)w.delegate;
    bool ok = [t draggingEntered:(id)d] != NSDragOperationNone && [t performDragOperation:(id)d];
    [d.draggingPasteboard releaseGlobally];
    return ok;
}

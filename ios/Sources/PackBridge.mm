#import "PackBridge.h"

// The reader is compiled into the app itself, so listing packages needs no runtime copy.
#if __has_include("pack/meta.cpp")
#include "pack/zip.cpp"
#include "pack/meta.cpp"
__asm__(".linker_option \"-lz\"");
#define HAVE_PACK 1
#endif

@interface WPackage ()
@property (readwrite) NSString *ident, *title;
@property (readwrite) NSData* ini;
@property (readwrite) BOOL hasAlt, hasDisc;
@property (readwrite) NSInteger files;
@end

#ifdef HAVE_PACK
static NSString* str(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: [NSString stringWithCString:s.c_str() encoding:NSWindowsCP1252StringEncoding] ?: @"";
}
static NSData* bytes(const std::string& s) { return [NSData dataWithBytes:s.data() length:s.size()]; }
// Later lines win in the ini parser, so the normalized fields go last.
static NSData* normalized(const PackMeta& m) {
    return bytes(m.ini + "\nid=" + m.def.id + "\ntitle=" + m.def.title + "\nstatus=" + m.def.status + "\n");
}
#endif

@implementation WPackage
+ (WPackage*)read:(NSString*)path error:(NSString**)error {
#ifdef HAVE_PACK
    PackMeta m; std::string err;
    if (!pack_meta(path.fileSystemRepresentation, m, err, false)) { if (error) *error = str(err); return nil; }
    WPackage* p = [WPackage new];
    p.ident = str(m.def.id); p.title = str(m.def.title); p.ini = normalized(m);
    p.files = m.files; p.hasAlt = !m.def.alt.empty(); p.hasDisc = !m.def.disc.empty();
    return p;
#else
    if (error) *error = @"this build of w98 cannot read packages";
    return nil;
#endif
}
+ (BOOL)extract:(NSString*)path to:(NSString*)dir {
#ifdef HAVE_PACK
    PackMeta m; std::string err;
    if (!pack_meta(path.fileSystemRepresentation, m, err, true)) return NO;
    NSFileManager* fm = NSFileManager.defaultManager;
    [fm removeItemAtPath:dir error:nil];
    for (NSString* s in @[@"covers", @"shots"])
        [fm createDirectoryAtPath:[dir stringByAppendingPathComponent:s] withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* i = str(m.def.id);
    if (!m.cover.empty()) [bytes(m.cover) writeToFile:[dir stringByAppendingFormat:@"/covers/%@.jpg", i] atomically:YES];
    if (!m.shot.empty()) [bytes(m.shot) writeToFile:[dir stringByAppendingFormat:@"/shots/%@.jpg", i] atomically:YES];
    if (!m.model.empty()) {
        [fm createDirectoryAtPath:[dir stringByAppendingPathComponent:@"models"] withIntermediateDirectories:YES attributes:nil error:nil];
        [bytes(m.model) writeToFile:[dir stringByAppendingPathComponent:@"models/ArtCNN_C4F16.onnx"] atomically:YES];
    }
    return [normalized(m) writeToFile:[dir stringByAppendingFormat:@"/%@.ini", i] atomically:YES];
#else
    return NO;
#endif
}
@end

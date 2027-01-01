// Objective-C face of the catalog loader and the runtime session, used from Swift.
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import "PackBridge.h"

NS_ASSUME_NONNULL_BEGIN

@interface WGameInfo : NSObject
@property (readonly) NSString *ident, *title, *exe, *alt, *disc, *gfx, *controls, *status, *note, *touch, *touch2;
@property (readonly) NSInteger year, num;
@property (readonly) BOOL joystick;
@property (readonly) NSArray<NSString*>* pad;
@property (readonly) NSDictionary<NSString*, NSString*>* options;
+ (NSArray<WGameInfo*>*)loadFrom:(NSString*)dir;
@end

typedef NS_ENUM(NSInteger, WEventType) { WEventKey, WEventMove, WEventButton, WEventWheel, WEventRelease };

@interface WState : NSObject
@property double aspect;
@property NSInteger guestW, guestH;
@property uint64_t frames;
@property BOOL cursor, paused;
@property NSInteger ai;
@property NSString *upscale, *status;
@property NSInteger scene, sceneSeq;
/// 0 native, 1 searching for the game cursor, 2 cursor follows touches, 3 relative motion only.
@property NSInteger mouse;
@end

@interface WSession : NSObject
/// Sessions that can still be started in this process; NSIntegerMax when the runtime can be reset.
+ (NSInteger)remaining;
/// Guest path substrings that select a control scene in the next session.
+ (void)setTriggers:(NSArray<NSString*>*)t;
+ (void)setMuted:(BOOL)m;
/// Loads a fresh runtime and starts it on its own thread. nil if none is left or loading failed.
+ (nullable WSession*)startWithArgs:(NSArray<NSString*>*)args layer:(CAMetalLayer*)layer log:(NSString*)log
    width:(NSInteger)w height:(NSInteger)h joystick:(BOOL)joystick
    ask:(void (^)(NSString* title, NSString* text, NSInteger type, void (^reply)(NSInteger)))ask
    ended:(void (^)(NSInteger code, NSString* fatal))ended;
@property (copy, nullable) void (^onWarp)(double x, double y);
@property (readonly) BOOL running;
- (void)key:(NSString*)name down:(BOOL)down;
- (BOOL)macKey:(NSInteger)mac down:(BOOL)down repeat:(BOOL)rep ch:(NSInteger)ch;
- (void)vk:(NSInteger)vk dik:(NSInteger)dik ch:(NSInteger)ch down:(BOOL)down;
- (void)moveX:(double)x y:(double)y dx:(double)dx dy:(double)dy;
/// Puts the pointer at this spot.
- (void)pointX:(double)x y:(double)y dx:(double)dx dy:(double)dy;
/// 0 unknown, 1 menu, 2 gameplay.
- (void)mouseContext:(NSInteger)c lazy:(BOOL)lazy;
- (void)button:(NSInteger)b down:(BOOL)down;
- (void)wheel:(double)n;
- (void)releaseAll;
- (void)pad:(BOOL)on x:(double)x y:(double)y buttons:(uint32_t)b;
- (void)setPaused:(BOOL)p;
- (void)setBackground:(BOOL)bg;
- (void)resizeW:(NSInteger)w h:(NSInteger)h;
- (void)setUpscale:(NSString*)m;
- (void)screenshot;
- (void)command:(NSString*)c;
- (void)quit;
- (WState*)state;
@end

/// Physical footprint of this process in bytes.
FOUNDATION_EXPORT uint64_t WMemoryFootprint(void);

NS_ASSUME_NONNULL_END

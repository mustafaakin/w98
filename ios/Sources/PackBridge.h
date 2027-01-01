// Reads the metadata of a .w98 game package (src/pack/meta.h).
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface WPackage : NSObject
@property (readonly) NSString* ident;
@property (readonly) NSString* title;
@property (readonly) NSData* ini;       // game.ini with id, title and status filled in
@property (readonly) BOOL hasAlt, hasDisc;
@property (readonly) NSInteger files;
/// nil and *error set if the file is not a usable package.
+ (nullable WPackage*)read:(NSString*)path error:(NSString* _Nullable* _Nullable)error;
/// Writes game.ini and the art of a package into dir as <id>.ini, covers/<id>.jpg and shots/<id>.jpg.
+ (BOOL)extract:(NSString*)path to:(NSString*)dir;
@end

NS_ASSUME_NONNULL_END

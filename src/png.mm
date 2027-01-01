#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <Foundation/Foundation.h>
#include "cpu.h"
#include <string>

void save_png(const std::string& path, const u32* px, int w, int h) {
    @autoreleasepool {
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGDataProviderRef dp = CGDataProviderCreateWithData(nullptr, px, (size_t)w * h * 4, nullptr);
        CGImageRef img = CGImageCreate(w, h, 8, 32, w * 4, cs, (CGBitmapInfo)((uint32_t)kCGBitmapByteOrder32Little | (uint32_t)kCGImageAlphaNoneSkipFirst), dp, nullptr, false, kCGRenderingIntentDefault);
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
        if (d) { CGImageDestinationAddImage(d, img, nullptr); CGImageDestinationFinalize(d); CFRelease(d); }
        else logf("cannot write %s", path.c_str());
        CGImageRelease(img); CGDataProviderRelease(dp); CGColorSpaceRelease(cs);
    }
}

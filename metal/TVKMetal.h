// SPDX-License-Identifier: MIT
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
@protocol TVKDrawableLayer
@property(nonatomic,strong) id<MTLDevice> device;
@property(nonatomic) MTLPixelFormat pixelFormat;
@property(nonatomic) CGSize drawableSize;
- (id<CAMetalDrawable>)nextDrawable;
@end
#ifdef __cplusplus
extern "C" {
#endif
id<MTLDevice> TVKMetalCreateDevice(void);
CALayer<TVKDrawableLayer> *TVKMetalCreateLayer(id<MTLDevice> device);
#ifdef __cplusplus
}
#endif

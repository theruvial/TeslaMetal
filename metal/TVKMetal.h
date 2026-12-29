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
// Objects answer -device with this instead of the layer's own device.
void TVKMetalSetPublicDevice(id<MTLDevice> device);
CALayer<TVKDrawableLayer> *TVKMetalCreateLayer(id<MTLDevice> device);
#ifdef __cplusplus
}
#endif

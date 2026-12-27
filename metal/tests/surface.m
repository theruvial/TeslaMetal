/* SPDX-License-Identifier: MIT
 * The application needs only a window layer and a way to acquire its
 * drawable. Keep provider construction out of the Metal rendering code. */
#import "../TVKMetal.h"
CALayer *create_surface(id<MTLDevice> device)
{
    CALayer<TVKDrawableLayer> *layer=TVKMetalCreateLayer(device);
    layer.pixelFormat=MTLPixelFormatBGRA8Unorm;
    return layer;
}
id<CAMetalDrawable> acquire(CALayer *surface,unsigned width,unsigned height)
{
    CALayer<TVKDrawableLayer> *layer=(CALayer<TVKDrawableLayer> *)surface;
    layer.drawableSize=CGSizeMake(width,height);
    return [layer nextDrawable];
}

#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
typedef double CFTimeInterval;
double CACurrentMediaTime(void);
extern NSString *kCAFilterNearest,*kCAGravityResize;
@interface CALayer : NSObject
+ (instancetype)layer;
@property CGRect frame,bounds;
@property(copy) NSString *magnificationFilter,*contentsGravity;
@property(strong) id contents;
@property CGFloat contentsScale;
@property(getter=isOpaque) BOOL opaque;
@end
@interface CATransaction : NSObject
+ (void)flush;
+ (void)begin;
+ (void)commit;
+ (void)setDisableActions:(BOOL)b;
@end
@class CAMetalLayer;
@protocol CAMetalDrawable <MTLDrawable>
@property(readonly) id<MTLTexture> texture;
@property(readonly) CAMetalLayer *layer;
@end
@interface CAMetalLayer : CALayer
@property(strong) id<MTLDevice> device;
@property CGSize drawableSize;
@property MTLPixelFormat pixelFormat;
- (id<CAMetalDrawable>)nextDrawable;
@end

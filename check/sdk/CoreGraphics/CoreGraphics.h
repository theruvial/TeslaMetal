#import <Foundation/Foundation.h>
typedef double CGFloat;
typedef struct { CGFloat x,y; } CGPoint;
typedef struct { CGFloat width,height; } CGSize;
typedef struct { CGPoint origin; CGSize size; } CGRect;
#define CGSizeMake(w,h) ((CGSize){w,h})
#define CGRectMake(x,y,w,h) ((CGRect){{x,y},{w,h}})
typedef const struct _CGImage *CGImageRef;
typedef struct _CGDataProvider *CGDataProviderRef;
typedef struct _CGColorSpace *CGColorSpaceRef;
typedef struct _CGContext *CGContextRef;
typedef const struct _CFData *CFDataRef;
enum { kCGBitmapByteOrder32Little, kCGImageAlphaPremultipliedFirst, kCGImageAlphaNoneSkipFirst, kCGRenderingIntentDefault, kCGImageAlphaPremultipliedLast };
CGColorSpaceRef CGColorSpaceCreateDeviceRGB(void);
void CGColorSpaceRelease(CGColorSpaceRef);
CGDataProviderRef CGDataProviderCreateWithCFData(CFDataRef);
void CGDataProviderRelease(CGDataProviderRef);
CGImageRef CGImageCreate(size_t,size_t,size_t,size_t,size_t,CGColorSpaceRef,unsigned,CGDataProviderRef,const CGFloat *,BOOL,int);
void CGImageRelease(CGImageRef);
CGContextRef CGBitmapContextCreate(void *,size_t,size_t,size_t,size_t,CGColorSpaceRef,unsigned);
CGImageRef CGBitmapContextCreateImage(CGContextRef);
void CGContextRelease(CGContextRef);

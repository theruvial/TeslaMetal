/* Additional declaration-only stand-ins for object generation. */
#define TVK_WINDOW_OFFLINE
#include "../window/standins.h"
@interface NSObject (TVKOffline)
+ (instancetype)new;
+ (Class)class;
- (BOOL)isKindOfClass:(Class)c;
@end
@interface NSThread : NSObject
+ (BOOL)isMainThread;
@end
@interface NSView (TVKOffline)
@property(readonly) NSWindow *window;
@end
@interface CALayer (TVKOffline)
@property(readonly) NSRect bounds;
@property(readonly) id delegate;
@end
@interface CATransaction (TVKOffline)
+ (void)begin;
+ (void)setDisableActions:(BOOL)off;
+ (void)commit;
@end
int IOSurfaceIsInUse(IOSurfaceRef);
extern CFStringRef kIOSurfaceBytesPerRow, kIOSurfaceAllocSize;
typedef struct CVLink *CVDisplayLinkRef;
typedef struct CVStamp CVTimeStamp;
typedef unsigned long long CVOptionFlags;
typedef int CVReturn;
int CVDisplayLinkCreateWithActiveCGDisplays(CVDisplayLinkRef *);
int CVDisplayLinkSetOutputHandler(CVDisplayLinkRef, CVReturn (^)(CVDisplayLinkRef,
    const CVTimeStamp *,const CVTimeStamp *,CVOptionFlags,CVOptionFlags *));
int CVDisplayLinkStart(CVDisplayLinkRef);
int CVDisplayLinkStop(CVDisplayLinkRef);
void CVDisplayLinkRelease(CVDisplayLinkRef);

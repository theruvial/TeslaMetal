/* Declaration stand-ins for offline code generation only. Layouts, values
   and availability are unverified. Never link or execute these objects. */
#ifndef TVK_WINDOW_OFFLINE
#error "Requires offline object check"
#endif
/* fcntl.h, stdio.h, sys/stat.h and unistd.h */
int printf(const char *, ...) __attribute__((format(printf,1,2)));
enum { O_RDONLY = 0, O_NONBLOCK = 4, O_NOFOLLOW = 256 };
int open(const char *, int, ...);
int close(int);
unsigned geteuid(void);
long read(int, void *, size_t);
struct stat { int st_mode; long st_size; };
int fstat(int, struct stat *);
#define S_ISREG(m) (((m) & 0170000) == 0100000)

/* CoreFoundation and IOSurface */
typedef const struct CFDict *CFDictionaryRef;
typedef const struct CFStr *CFStringRef;
typedef struct Surface *IOSurfaceRef;
extern CFStringRef kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement;
extern CFStringRef kIOSurfacePixelFormat;
enum { kIOSurfaceLockReadOnly = 1 };
IOSurfaceRef IOSurfaceCreate(CFDictionaryRef);
int IOSurfaceLock(IOSurfaceRef, unsigned, unsigned *);
int IOSurfaceUnlock(IOSurfaceRef, unsigned, unsigned *);
void *IOSurfaceGetBaseAddress(IOSurfaceRef);
size_t IOSurfaceGetBytesPerRow(IOSurfaceRef);
size_t IOSurfaceGetAllocSize(IOSurfaceRef);
void CFRelease(const void *);

/* Foundation, AppKit and QuartzCore */
typedef signed char BOOL;
#define NO ((BOOL)0)
#define YES ((BOOL)1)
#define nil ((id)0)
typedef struct { double x,y,w,h; } NSRect;
#define NSMakeRect(x,y,w,h) ((NSRect){x,y,w,h})
enum { NSApplicationActivationPolicyRegular, NSWindowStyleMaskTitled = 1,
       NSWindowStyleMaskClosable = 2, NSBackingStoreBuffered = 2,
       NSWindowOcclusionStateVisible = 2 };
#define NSEventMaskAny (~0ul)
@class NSString, NSEvent;
extern NSString *kCAFilterNearest, *NSDefaultRunLoopMode;
double CACurrentMediaTime(void);
@interface NSObject
+ (instancetype)alloc;
@end
@interface NSDictionary : NSObject
+ (instancetype)dictionaryWithObjects:(const id [])objects
    forKeys:(const id [])keys count:(unsigned long)count;
@end
@interface NSNumber : NSObject
+ (instancetype)numberWithInt:(int)value;
+ (instancetype)numberWithUnsignedInt:(unsigned)value;
@end
@interface NSDate : NSObject
+ (instancetype)dateWithTimeIntervalSinceNow:(double)interval;
@end
@interface CALayer : NSObject
+ (instancetype)layer;
@property NSRect frame;
@property(copy) NSString *magnificationFilter;
@property(strong) id contents;
@end
@interface CATransaction : NSObject
+ (void)flush;
@end
@interface NSView : NSObject
- (instancetype)initWithFrame:(NSRect)rect;
@property(readonly) NSRect bounds;
@property(strong) CALayer *layer;
@property BOOL wantsLayer;
@end
@interface NSWindow : NSObject
- (instancetype)initWithContentRect:(NSRect)rect styleMask:(unsigned long)mask
    backing:(unsigned long)backing defer:(BOOL)defer;
@property BOOL releasedWhenClosed;
@property(copy) NSString *title;
@property(strong) NSView *contentView;
@property(readonly) BOOL isVisible;
@property(readonly) unsigned long occlusionState;
- (void)center;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)orderOut:(id)sender;
@end
@interface NSApplication : NSObject
+ (instancetype)sharedApplication;
- (BOOL)setActivationPolicy:(long)policy;
- (void)finishLaunching;
- (void)activateIgnoringOtherApps:(BOOL)flag;
- (NSEvent *)nextEventMatchingMask:(unsigned long)mask untilDate:(NSDate *)date
    inMode:(NSString *)mode dequeue:(BOOL)dequeue;
- (void)sendEvent:(NSEvent *)event;
- (void)updateWindows;
@end

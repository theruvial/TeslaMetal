#import <QuartzCore/QuartzCore.h>
typedef CGRect NSRect;
typedef CGSize NSSize;
#define NSMakeRect CGRectMake
#define NSMakeSize CGSizeMake
enum { NSApplicationActivationPolicyRegular, NSWindowStyleMaskTitled = 1,
       NSWindowStyleMaskClosable = 2, NSWindowStyleMaskResizable = 8, NSBackingStoreBuffered = 2,
       NSWindowOcclusionStateVisible = 2 };
#define NSEventMaskAny (~0ul)
@class NSString, NSEvent;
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
- (void)setContentSize:(NSSize)size;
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

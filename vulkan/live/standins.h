/* Declaration-only SDK stand-ins. Reuse AppKit/CA from the test 12 shim.
 * Do not link or execute Mach-O objects compiled without a real SDK. */
#define TVK_WINDOW_OFFLINE
#include <stddef.h>
#include "appkit.h"
typedef struct { double width,height; } NSSize;
#define NSMakeSize(w,h) ((NSSize){w,h})
@interface NSWindow (OfflineSizing)
- (void)setContentSize:(NSSize)size;
@end
enum { NSWindowStyleMaskResizable=8 };
extern NSString *NSEventTrackingRunLoopMode;
@interface NSTimer : NSObject
+ (instancetype)timerWithTimeInterval:(double)interval repeats:(BOOL)repeats
    block:(void (^)(NSTimer *timer))block;
- (void)invalidate;
@end
@interface NSRunLoop : NSObject
+ (instancetype)currentRunLoop;
- (void)addTimer:(NSTimer *)timer forMode:(NSString *)mode;
@end
typedef struct { unsigned long long resident_size; } mach_task_basic_info_data_t;
typedef unsigned mach_msg_type_number_t;
typedef int *task_info_t;
enum { MACH_TASK_BASIC_INFO, MACH_TASK_BASIC_INFO_COUNT };
int mach_task_self(void);
int task_info(int,int,task_info_t,mach_msg_type_number_t *);

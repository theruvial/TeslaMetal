// SPDX-License-Identifier: MIT
// The submission worker is serial. A shared event can also advance from
// a host thread, so never wait with the device or admission monitor held.
@interface TVFence:TVObject<MTLFence>
@end
@implementation TVFence
@end
@interface TVEvent:TVObject<MTLEvent>{
    NSCondition *lock;
    NSMutableArray *notifications;
    uint64_t current;
}
- (BOOL)reach:(uint64_t)value budget:(double *)remaining;
- (void)setSignaledValue:(uint64_t)value;
- (uint64_t)signaledValue;
- (void)listen:(MTLSharedEventListener *)listener value:(uint64_t)value block:(MTLSharedEventNotificationBlock)block;
@end
@interface TVShared:TVEvent<MTLSharedEvent>
@end
typedef BOOL (^TVNotify)(uint64_t);
@implementation TVEvent
- (instancetype)init{
    if((self=[super init])){lock=[NSCondition new];notifications=[NSMutableArray array];}
    return self;
}
- (uint64_t)signaledValue{
    [lock lock];uint64_t value=current;[lock unlock];return value;
}
- (void)setSignaledValue:(uint64_t)value{
    [lock lock];
    if(value>current){
        current=value;
        NSMutableArray *pending=[NSMutableArray array];
        for(TVNotify send in notifications)if(!send(value))[pending addObject:send];
        notifications=pending;
        [lock broadcast];
    }
    [lock unlock];
}
- (void)listen:(MTLSharedEventListener *)listener value:(uint64_t)value block:(MTLSharedEventNotificationBlock)block{
    if(!listener||!block)return;
    __weak TVShared *weak=(TVShared *)self;
    TVNotify send=^BOOL(uint64_t actual){
        if(actual<value)return NO;
        TVShared *event=weak;
        dispatch_async(listener.dispatchQueue,^{block(event,actual);});
        return YES;
    };
    [lock lock];
    if(!send(current))[notifications addObject:send];
    [lock unlock];
}
- (BOOL)reach:(uint64_t)value budget:(double *)remaining{
    // A later GPU submission cannot unblock this FIFO. Bound a missing
    // host signal to keep one malformed command from freezing the channel.
    [lock lock];
    if(current<value&&*remaining>0&&[self isKindOfClass:[TVShared class]]){
        double start=CACurrentMediaTime();
        NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:*remaining];
        while(current<value&&[lock waitUntilDate:deadline]){}
        *remaining-=CACurrentMediaTime()-start;
    }
    BOOL ok=current>=value;
    [lock unlock];return ok;
}
@end
@implementation TVShared
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)ms{
    double seconds=ms/1000.0;
    return [self reach:value budget:&seconds];
}
- (MTLSharedEventHandle *)newSharedEventHandle{return refuse(NULL,@"cannot export process-local event");}
- (void)notifyListener:(MTLSharedEventListener *)listener atValue:(uint64_t)value block:(MTLSharedEventNotificationBlock)block{
    [self listen:listener value:value block:block];
}
@end
@interface TVBoundary:NSObject{
@public TVEvent *event; uint64_t value; BOOL signal; VkCommandBuffer before;
    NSMutableArray *inputs,*outputs;
}
@end
@implementation TVBoundary
@end

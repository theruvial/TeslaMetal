// SPDX-License-Identifier: MIT
// Reserve order on enqueue, admit only the committed prefix. Do not hold
// the queue monitor across back-pressure or user callbacks.
- (void)enqueue{
    if(!owner)return;
    @synchronized(owner){
        if(committed||queued){problem(@"duplicate enqueue");return;}
        if(!owner->pending)owner->pending=[NSMutableArray array];
        [owner->pending addObject:self];
        queued=YES;
        @synchronized(self){state=MTLCommandBufferStatusEnqueued;}
    }
}
- (void)commit{
    if(!owner){[self commitRecording];return;}
    @synchronized(owner){
        if(committed){problem(@"duplicate commit");return;}
        if(!queued)[self enqueue];
        [self commitRecording];
        if(owner->draining)return;
        owner->draining=YES;
    }
    for(;;){
        TVCommand *next;
        @synchronized(owner){
            next=owner->pending.firstObject;
            if(!next||!next->committed){owner->draining=NO;return;}
            [owner->pending removeObjectAtIndex:0];
        }
        [next admitRecording];
    }
}
// CPU monotonic bounds, including queue latency. No hardware timestamps.
- (CFTimeInterval)GPUStartTime{@synchronized(self){return started;}}
- (CFTimeInterval)GPUEndTime{@synchronized(self){return stopped;}}
- (void)deliverScheduled{
    [gate lock];callbackThread=[NSThread currentThread];[gate unlock];
    @synchronized(self){state=MTLCommandBufferStatusScheduled;}
    for(MTLCommandBufferHandler block in scheduled)block(self);
    [gate lock];
    callbackThread=nil;scheduledDone=YES;
    [gate broadcast];[gate unlock];
}
- (void)didSubmit{
    if(started||!fence)return;
    @synchronized(self){started=submitting;}
    if(presents.count)[self deliverScheduled];
    else dispatch_async(completions,^{[self deliverScheduled];});
}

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
// Another process may read a shared picture as soon as commit returns: a
// screenshot, or our kext copying the frame to the screen. Apple's drivers make
// that reader wait for the chip. Ours cannot, so the picture is stored first.
- (void)waitForStore{
    [gate lock];
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:20];
    while(!stored&&callbackThread!=[NSThread currentThread]){
        if(![gate waitUntilDate:deadline]){
            [gate unlock];
            [self fail:@"shared surface store timeout"];
            return;
        }
    }
    [gate unlock];
}
- (void)commit{
    if(!owner){[self commitRecording];return;}
    BOOL shares=writes.count!=0;
    for(TVBoundary *part in parts)shares|=part->outputs.count!=0;
    if([self commitInOrder]&&shares)[self waitForStore];
}
// NO when an earlier command in the queue is not committed yet, so waiting for
// this one could last for ever.
- (BOOL)commitInOrder{
    @synchronized(owner){
        if(committed){problem(@"duplicate commit");return NO;}
        if(!queued)[self enqueue];
        [self commitRecording];
        if(owner->draining){
            for(TVCommand *c in owner->pending){if(!c->committed)return NO;if(c==self)break;}
            return YES;
        }
        owner->draining=YES;
    }
    for(;;){
        TVCommand *next;
        @synchronized(owner){
            next=owner->pending.firstObject;
            if(!next||!next->committed){owner->draining=NO;return ![owner->pending containsObject:self];}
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
#ifdef TVK_PRESSURE
    inFlightWorker++;
#endif
    for(MTLCommandBufferHandler block in scheduled)block(self);
#ifdef TVK_PRESSURE
    inFlightWorker--;
#endif
    [gate lock];
    callbackThread=nil;scheduledDone=YES;
    [gate broadcast];[gate unlock];
}
// Most commands have no scheduled handler. Waking the completion thread only to set a flag cost a switch per command and a
// fight over the gate, and a caller waiting for the flag also waited for the command before this one (2026-12-31).
- (void)announceScheduled{
    if(presents.count){[self deliverScheduled];return;}
    if(scheduled.count){dispatch_async(completions,^{[self deliverScheduled];});return;}
    @synchronized(self){state=MTLCommandBufferStatusScheduled;}
    [gate lock];
    scheduledDone=YES; // callbackThread is left alone: another command's handlers may be running
    [gate broadcast];[gate unlock];
}
- (void)didSubmit{
    if(started||!fence)return;
    @synchronized(self){started=submitting;}
    [self announceScheduled];
}

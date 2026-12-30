// SPDX-License-Identifier: MIT
// Split at encoder boundaries. Keep descriptor pools and resources alive
// for the entire command, but synchronize IOSurfaces separately for each part.
- (void)boundary:(id<MTLEvent>)event value:(uint64_t)value signal:(BOOL)signal{
    if(committed||encodingNow||![(id)event isKindOfClass:[TVEvent class]]){
        [self fail:@"invalid event or encoder still open"];return;
    }
    if(self.error||(!writes.count&&![self close]))return;
    TVBoundary *part=[TVBoundary new];
    part->event=(TVEvent *)event;part->value=value;part->signal=signal;part->before=cb;
    part->inputs=surfaces;part->outputs=writes;surfaces=nil;writes=nil;
    if(!parts)parts=[NSMutableArray array];
    [parts addObject:part];
    if(tvResult(vkAllocateCommandBuffers(gpu,&(VkCommandBufferAllocateInfo){
        .sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,.commandBufferCount=1},&cb))||
       tvResult(vkBeginCommandBuffer(cb,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT})))
        [self fail:@"event command allocation"];
}
- (void)encodeSignalEvent:(id<MTLEvent>)event value:(uint64_t)value{
    [self boundary:event value:value signal:YES];
}
- (void)encodeWaitForEvent:(id<MTLEvent>)event value:(uint64_t)value{
    [self boundary:event value:value signal:NO];
}
- (void)submitParts{
    // Host waits consume one budget per command. Never charge GPU time.
    double remaining=5;
    const char *limit=getenv("TVK_EVENT_WAIT_MS");
    if(limit&&*limit){
        unsigned ms=0;
        while(*limit>='0'&&*limit<='9'&&ms<=5000)ms=ms*10+(*limit++-'0');
        if(!*limit&&ms<=5000)remaining=ms/1000.0;
        else problem(@"invalid TVK_EVENT_WAIT_MS (expected 0..5000)");
    }
    for(TVBoundary *part in parts){
        if(self.error)return;
        // A signalled event may release a reader outside the Metal layer.
        if(!settleAllPictures()){[self fail:@"late surface before event"];return;}
        if(!uploadSurfaces(part->inputs)){[self fail:@"event upload"];return;}
        for(TVTexture *t in discarded)t->seeded=NO;
        if(part->outputs.count){
            appendStores(self,part->before,part->outputs);
            if(!self.error)[self closeRecording:part->before];
        }
#ifdef TVK_WATCH
        double sent=CACurrentMediaTime();
#endif
        if(!self.error)@synchronized(device){[self checkResult:tvSubmit(part->before,&fence)];}
        [self scheduleAfterSubmit:part->outputs];
        [self finishGPU:part->before];
        if(part->outputs.count){
#ifdef TVK_WATCH
            double elapsed=CACurrentMediaTime()-sent;
#endif
            [self completeStores:part->outputs];
#ifdef TVK_WATCH
            reportStores(elapsed);
#endif
        }
        if(self.error)return;
        if(part->signal)[part->event setSignaledValue:part->value];
        else if(![part->event reach:part->value budget:&remaining])[self fail:@"event wait unsatisfied on single channel"];
    }
}

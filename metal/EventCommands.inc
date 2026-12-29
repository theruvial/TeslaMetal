// SPDX-License-Identifier: MIT
// Split at encoder boundaries. Keep descriptor pools and resources alive
// for the entire command, but stage IOSurfaces separately for each part.
- (void)boundary:(id<MTLEvent>)event value:(uint64_t)value signal:(BOOL)signal{
    if(committed||encodingNow||![(id)event isKindOfClass:[TVEvent class]]){
        [self fail:@"invalid event or encoder still open"];return;
    }
    if(self.error||![self close])return;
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
    for(TVBoundary *part in parts){
        if(self.error)return;
        if(!syncSurfaces(part->inputs,NO)){[self fail:@"event upload"];return;}
        @synchronized(device){[self checkResult:tvSubmit(part->before,&fence)];}
        [self didSubmit];
        [self checkResult:tvFinish(&fence)];
        if(self.error)return;
        if(!syncSurfaces(part->outputs,YES)){[self fail:@"event readback"];return;}
        if(part->signal)[part->event setSignaledValue:part->value];
        else if(![part->event reach:part->value])[self fail:@"event wait unsatisfied on single channel"];
    }
}

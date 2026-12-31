// Calls that only advise the driver, or ask about a resource. Without an answer they go to forwardInvocation:, which
// fails the whole command for an encoder and returns zero for a question (2026-12-29, checked against the public
// protocols). Nothing here draws. A value that would change the picture is still refused.
// The classes adopt the protocols whole, so filling a gap from a category is intended.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"
#define KEEP_USED(r) VALIDATE([(id)(r) isKindOfClass:[TVResource class]]);[cmd->keep addObject:(r)]
@interface TVRender(Hints)@end
@implementation TVRender(Hints)
// All our memory is always resident, so a use only has to keep the object alive.
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u{KEEP_USED(r);}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u stages:(MTLRenderStages)s{KEEP_USED(r);}
- (void)useResources:(const id<MTLResource> *)r count:(NSUInteger)n usage:(MTLResourceUsage)u{for(NSUInteger i=0;i<n;i++){KEEP_USED(r[i]);}}
- (void)useResources:(const id<MTLResource> *)r count:(NSUInteger)n usage:(MTLResourceUsage)u stages:(MTLRenderStages)s{[self useResources:r count:n usage:u];}
- (void)useHeap:(id<MTLHeap>)h{VALIDATE(h);[cmd->keep addObject:h];}
- (void)useHeap:(id<MTLHeap>)h stages:(MTLRenderStages)s{[self useHeap:h];}
- (void)useHeaps:(const id<MTLHeap> *)h count:(NSUInteger)n{for(NSUInteger i=0;i<n;i++)[self useHeap:h[i]];}
- (void)useHeaps:(const id<MTLHeap> *)h count:(NSUInteger)n stages:(MTLRenderStages)s{[self useHeaps:h count:n];}
- (void)textureBarrier{VALIDATE(YES);barrier(cmd->cb);}
- (void)setDepthBias:(float)b slopeScale:(float)s clamp:(float)c{VALIDATE(b==0&&s==0);}
- (void)setDepthClipMode:(MTLDepthClipMode)m{VALIDATE(m==MTLDepthClipModeClip);}
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)m offset:(NSUInteger)o{VALIDATE(m==MTLVisibilityResultModeDisabled);}
- (void)setColorStoreActionOptions:(MTLStoreActionOptions)o atIndex:(NSUInteger)i{VALIDATE(!o);}
- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)o{VALIDATE(!o);}
- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)o{VALIDATE(!o);}
@end
@interface TVComputeEncoder(Hints)@end
@implementation TVComputeEncoder(Hints)
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u{KEEP_USED(r);}
- (void)useResources:(const id<MTLResource> *)r count:(NSUInteger)n usage:(MTLResourceUsage)u{for(NSUInteger i=0;i<n;i++){KEEP_USED(r[i]);}}
- (void)useHeap:(id<MTLHeap>)h{VALIDATE(h);[cmd->keep addObject:h];}
- (void)useHeaps:(const id<MTLHeap> *)h count:(NSUInteger)n{for(NSUInteger i=0;i<n;i++)[self useHeap:h[i]];}
@end
@interface TVBlit(Hints)@end
@implementation TVBlit(Hints)
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t{VALIDATE([(id)t isKindOfClass:[TVTexture class]]);}
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t{VALIDATE([(id)t isKindOfClass:[TVTexture class]]);}
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l{[self optimizeContentsForGPUAccess:t];}
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l{[self optimizeContentsForCPUAccess:t];}
@end
@interface TVBuffer(Hints)@end
@implementation TVBuffer(Hints)
// Every mapped buffer is coherent, so a changed range needs no flush.
- (void)didModifyRange:(NSRange)r{}
- (void)addDebugMarker:(NSString *)s range:(NSRange)r{}
- (void)removeAllDebugMarkers{}
- (MTLHazardTrackingMode)hazardTrackingMode{return MTLHazardTrackingModeTracked;}
- (MTLResourceOptions)resourceOptions{return self.storageMode<<4|self.cpuCacheMode;}
- (id<MTLBuffer>)remoteStorageBuffer{return nil;}
@end
@interface TVTexture(Hints)@end
@implementation TVTexture(Hints)
- (MTLHazardTrackingMode)hazardTrackingMode{return MTLHazardTrackingModeTracked;}
- (MTLCPUCacheMode)cpuCacheMode{return MTLCPUCacheModeDefaultCache;}
- (MTLResourceOptions)resourceOptions{return self.storageMode<<4;}
- (id<MTLResource>)rootResource{return nil;}
- (id<MTLBuffer>)buffer{return nil;}
- (NSUInteger)bufferOffset{return 0;}
- (NSUInteger)bufferBytesPerRow{return 0;}
- (BOOL)isFramebufferOnly{return NO;}
- (BOOL)isShareable{return NO;}
- (id<MTLTexture>)remoteStorageTexture{return nil;}
- (BOOL)allowGPUOptimizedContents{return YES;}
- (MTLTextureSwizzleChannels)swizzle{
    if(swizzled)return map;
    return (MTLTextureSwizzleChannels){MTLTextureSwizzleRed,MTLTextureSwizzleGreen,MTLTextureSwizzleBlue,MTLTextureSwizzleAlpha};
}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)t levels:(NSRange)l slices:(NSRange)s swizzle:(MTLTextureSwizzleChannels)want{
    TVTexture *v=(TVTexture *)[self newTextureViewWithPixelFormat:f textureType:t levels:l slices:s];
    if(!v||(want.red==MTLTextureSwizzleRed&&want.green==MTLTextureSwizzleGreen&&
            want.blue==MTLTextureSwizzleBlue&&want.alpha==MTLTextureSwizzleAlpha))return v;
    if(swizzled||want.red>MTLTextureSwizzleAlpha||want.green>MTLTextureSwizzleAlpha||
       want.blue>MTLTextureSwizzleAlpha||want.alpha>MTLTextureSwizzleAlpha){
        problem(@"unsupported swizzled texture view");return nil;
    }
    vkDestroyImageView(gpu,v->view,NULL);v->view=VK_NULL_HANDLE;
    v->map=want;v->swizzled=YES;
    return createView(v,NO)?v:nil;
}
@end
@interface TVQueue(Hints)@end
@implementation TVQueue(Hints)
- (void)insertDebugCaptureBoundary{}
- (id<MTLCommandBuffer>)commandBufferWithDescriptor:(MTLCommandBufferDescriptor *)d{
    return d.retainedReferences?[self commandBuffer]:[self commandBufferWithUnretainedReferences];
}
@end
@interface TVCommand(Hints)@end
@implementation TVCommand(Hints)
- (CFTimeInterval)kernelStartTime{return self.GPUStartTime;}
- (CFTimeInterval)kernelEndTime{return self.GPUEndTime;}
- (MTLCommandBufferErrorOption)errorOptions{return MTLCommandBufferErrorOptionNone;}
- (id<MTLLogContainer>)logs{return (id)@[];}
- (id<MTLBlitCommandEncoder>)blitCommandEncoderWithDescriptor:(MTLBlitPassDescriptor *)d{return [self blitCommandEncoder];}
@end
#undef KEEP_USED
#pragma clang diagnostic pop

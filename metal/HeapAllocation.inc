// SPDX-License-Identifier: MIT
// Query unbound objects so tiled row and height padding match this driver.
static MTLSizeAndAlign heapRequirements(NSUInteger length,MTLTextureDescriptor *d){
    VkMemoryRequirements r={0};
    if(d){
        VkImage image;
        VkImageCreateInfo ci;
        if(!imageInfo(d,&ci))return (MTLSizeAndAlign){0};
        if(vkCreateImage(gpu,&ci,NULL,&image))return (MTLSizeAndAlign){0};
        vkGetImageMemoryRequirements(gpu,image,&r);
        vkDestroyImage(gpu,image,NULL);
    }else{
        VkBuffer b;
        if(!length||length>32*1024*1024||vkCreateBuffer(gpu,&(VkBufferCreateInfo){
            .sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=length,.usage=TVBufferUsage},NULL,&b))
            return (MTLSizeAndAlign){0};
        vkGetBufferMemoryRequirements(gpu,b,&r);
        vkDestroyBuffer(gpu,b,NULL);
    }
    return (MTLSizeAndAlign){r.size,r.alignment};
}
static BOOL heapOptions(MTLResourceOptions o){
    NSUInteger storage=o&MTLResourceStorageModeMask;
    return (storage==MTLResourceStorageModeShared||storage==MTLResourceStorageModePrivate)&&
        !(o&~(MTLResourceStorageModeMask|MTLResourceHazardTrackingModeMask));
}
@implementation TVHeap
- (NSUInteger)size{return capacity;}
- (NSUInteger)usedSize{@synchronized(self){return used;}}
- (NSUInteger)currentAllocatedSize{return self.usedSize;}
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)a{
    return a&&!(a&(a-1))?capacity-self.usedSize:0;
}
- (MTLStorageMode)storageMode{return mode;}
- (MTLCPUCacheMode)cpuCacheMode{return MTLCPUCacheModeDefaultCache;}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)s{
    @synchronized(self){return changePurge(&purge,s);}
}
- (BOOL)reserve:(NSUInteger)n{
    @synchronized(self){
        if(!n||n>capacity-used)return NO;
        used+=n;
        return YES;
    }
}
- (id)account:(TVResource *)resource size:(NSUInteger)n{
    if(resource){resource->budget=self;resource->charge=n;}
    else @synchronized(self){used-=n;}
    return resource;
}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    if(!heapOptions(o)||(o&MTLResourceStorageModeMask)!=(mode<<MTLResourceStorageModeShift))return nil;
    NSUInteger bytes=heapRequirements(n,nil).size;
    if(![self reserve:bytes])return nil;
    return [self account:buffer(n,NULL) size:bytes];
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d{
    if(!d||d.storageMode!=mode||d.cpuCacheMode!=MTLCPUCacheModeDefaultCache)return nil;
    NSUInteger bytes=heapRequirements(0,d).size;
    if(![self reserve:bytes])return nil;
    return [self account:texture(d) size:bytes];
}
@end

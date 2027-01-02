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
            .sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=length,.usage=TVBufferUsage|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT},NULL,&b))
            return (MTLSizeAndAlign){0};
        vkGetBufferMemoryRequirements(gpu,b,&r);
        vkDestroyBuffer(gpu,b,NULL);
    }
    return (MTLSizeAndAlign){r.size,r.alignment};
}
static BOOL heapOptions(MTLResourceOptions o){
    NSUInteger storage=o&MTLResourceStorageModeMask;
    return (storage==MTLResourceStorageModeShared||storage==MTLResourceStorageModePrivate)&&
        !(o&~(MTLResourceStorageModeMask|MTLResourceHazardTrackingModeMask|MTLResourceCPUCacheModeMask));
}
@implementation TVHeap
- (NSUInteger)type{return placement?MTLHeapTypePlacement:MTLHeapTypeAutomatic;}
// Linear buffers can share one mapping. Tiled textures require different
// memory kinds on this chip, so no texture can be placed in this arena.
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o offset:(NSUInteger)at{
    if(!placement||!heapOptions(o)||(o&MTLResourceStorageModeMask)!=(mode<<MTLResourceStorageModeShift))return nil;
    MTLSizeAndAlign r=heapRequirements(n,nil);
    if(!r.size||!r.align||at%r.align||at>capacity||r.size>capacity-at)return nil;
    TVBuffer *b=[TVBuffer new];
    if(!b||vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=n,.usage=TVBufferUsage|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT},NULL,&b->buf))return nil;
    if(vkBindBufferMemory(gpu,b->buf,arena->mem,at))return nil;
    b->addr=vkGetBufferDeviceAddress(gpu,&(VkBufferDeviceAddressInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b->buf});
    if(!b->addr)return nil;
    b->budget=self;b->placedAt=at;b->map=(char *)arena->map+at;b->size=n;
    return b;
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)at{return nil;}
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
        if(placement||!n||n>capacity-used)return NO;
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
    if(!d)return nil;
    if(d.storageMode!=mode||d.cpuCacheMode!=MTLCPUCacheModeDefaultCache)return standInTexture(d,NULL);
    NSUInteger bytes=heapRequirements(0,d).size;
    if(![self reserve:bytes])return standInTexture(d,NULL);
    return [self account:texture(d) size:bytes];
}
@end

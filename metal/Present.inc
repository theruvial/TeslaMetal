// The window path (2026-12-27). Included by TVKMetal.m.
// Measured 2026-12-27: the cube took 27 ms a frame on screen and 1.4 ms off screen, with a new CGImage per
// frame. Default now: the finished drawable is copied into cached system memory and its rows into an IOSurface,
// by the presenter the Vulkan window path uses (vulkan/driver/tvk_layer.m).
//   TVK_METAL_PRESENT=cgimage  the old CGImage way, for comparison
//   TVK_PRESENT=quad           the 3D unit writes the system memory picture, only after the probe below passes
//   TVK_METAL_TIMING=1         print the average split when the program exits
static struct { unsigned frames; double drawable,submit,gpuCopy,copy,prepare,pace,commit; BOOL cgimage,quad; } timing;
static void reportTiming(void){
    double n=timing.frames;
    if(!n||!getenv("TVK_METAL_TIMING"))return;
    printf("{\"present\":\"%s\",\"path\":\"%s\",\"frames\":%u,\"drawable_ms\":%.3f,\"submit_ms\":%.3f,"
        "\"gpu_copy_ms\":%.3f,\"copy_ms\":%.3f,\"prepare_ms\":%.3f,\"pace_ms\":%.3f,\"commit_ms\":%.3f}\n",
        timing.cgimage?"cgimage":"iosurface",timing.quad?"quad":"copy",timing.frames,
        1000*timing.drawable/n,1000*timing.submit/n,1000*timing.gpuCopy/n,1000*timing.copy/n,
        1000*timing.prepare/n,1000*timing.pace/n,1000*timing.commit/n);
    // Averages over what each part happened to: images made and released, copies recorded,
    // frames for run_ms. drop_ms is only measured with TVK_METAL_COPY=fresh.
#define PER(total,count) ((count)?1000*(total)/(count):0)
    printf("{\"drawable_images\":%u,\"unpooled\":%u,\"create_ms\":%.3f,\"memory_ms\":%.3f,\"view_ms\":%.3f,"
        "\"layout_ms\":%.3f,\"released\":%u,\"release_ms\":%.3f,\"copy_records\":%u,\"record_ms\":%.3f,"
        "\"run_ms\":%.3f,\"drop_ms\":%.3f}\n",
        cost.images,cost.unpooled,PER(cost.create,cost.images),PER(cost.memory,cost.images),PER(cost.view,cost.images),
        PER(cost.layout,cost.images),cost.released,PER(cost.release,cost.released),cost.records,
        PER(cost.record,cost.records),PER(cost.run,timing.cgimage?0:timing.frames),PER(cost.drop,cost.drops));
#undef PER
    fflush(stdout);
}
static BOOL cgimagePath(void){const char *s=getenv("TVK_METAL_PRESENT");return s&&!strcmp(s,"cgimage");}

// A linear BGRA picture in cached system memory, the target of the quad path.
@interface TVLinear:NSObject{
@public VkImage image; VkDeviceMemory mem; void *map; size_t bytes,pitch; uint32_t w,h;
}
@end
@implementation TVLinear
- (void)dealloc{
    if(map)vkUnmapMemory(gpu,mem);
    if(image)vkDestroyImage(gpu,image,NULL);
    if(mem)vkFreeMemory(gpu,mem,NULL);
}
@end
static TVLinear *linearPicture(uint32_t w,uint32_t h){
    VkFormatProperties f;
    vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_B8G8R8A8_UNORM,&f);
    if(!(f.linearTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT))return nil;
    TVLinear *p=[TVLinear new];
    p->w=w;p->h=h;
    if(vkCreateImage(gpu,&(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=VK_FORMAT_B8G8R8A8_UNORM,.extent={w,h,1},.mipLevels=1,.arrayLayers=1,.samples=1,
        .tiling=VK_IMAGE_TILING_LINEAR,.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT},NULL,&p->image))return nil;
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(gpu,p->image,&r);
    const VkMemoryPropertyFlags ram=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|
        VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    uint32_t type=0;
    while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
          (memory.memoryTypes[type].propertyFlags&ram)!=ram))type++;
    if(type==memory.memoryTypeCount||vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){
        .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.memoryTypeIndex=type,.allocationSize=r.size},NULL,&p->mem)||
       vkBindImageMemory(gpu,p->image,p->mem,0)||vkMapMemory(gpu,p->mem,0,VK_WHOLE_SIZE,0,&p->map))return nil;
    VkSubresourceLayout l;
    vkGetImageSubresourceLayout(gpu,p->image,&(VkImageSubresource){VK_IMAGE_ASPECT_COLOR_BIT,0,0},&l);
    if(l.offset||l.rowPitch<(VkDeviceSize)w*4||l.rowPitch*h>r.size)return nil;
    p->pitch=l.rowPitch;p->bytes=r.size;
    return p;
}
static void blitPicture(TVCommand *c,TVTexture *from,TVLinear *to){
    [c->keep addObject:from];[c->keep addObject:to];
    vkCmdPipelineBarrier(c->cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,
        &(VkImageMemoryBarrier){.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
          .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=to->image,
          .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},.dstAccessMask=VK_ACCESS_MEMORY_WRITE_BIT});
    barrier(c->cb);
    VkImageSubresourceLayers sub={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    vkCmdBlitImage(c->cb,from->image,VK_IMAGE_LAYOUT_GENERAL,to->image,VK_IMAGE_LAYOUT_GENERAL,1,
        &(VkImageBlit){.srcSubresource=sub,.srcOffsets={{0,0,0},{(int32_t)to->w,(int32_t)to->h,1}},
          .dstSubresource=sub,.dstOffsets={{0,0,0},{(int32_t)to->w,(int32_t)to->h,1}}},VK_FILTER_NEAREST);
}

// Known pictures through the same blit, every byte read back (probe_check.h). NULL means usable.
static NSString *probeQuad(uint32_t w,uint32_t h,unsigned rounds){
    MTLTextureDescriptor *d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:w height:h mipmapped:NO];
    d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageRenderTarget;
    TVTexture *source=texture(d);
    TVLinear *to=linearPicture(w,h);
    TVBuffer *upload=buffer((NSUInteger)w*h*4,NULL);
    if(!source||!to||!upload)return @"no linear BGRA picture in system memory";
    for(unsigned round=0;round<rounds;round++){
        uint8_t *in=upload->map;
        for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++,in+=4){
            uint8_t rgba[4];
            probe_source(rgba,x,y,round);
            in[0]=rgba[2];in[1]=rgba[1];in[2]=rgba[0];in[3]=rgba[3];
        }
        memset(to->map,PROBE_UNTOUCHED,to->bytes);
        TVCommand *c=[TVCommand new];
        if(!c||!transfer(c,source,MTLOriginMake(0,0,0),MTLSizeMake(w,h,1),upload,0,(NSUInteger)w*4,YES))
            return @"probe upload";
        blitPicture(c,source,to);
        [c commit];
        if(c->failure)return @"the GPU did not finish the probe";
        char why[200];
        if(!probe_matches(to->map,to->bytes,to->pitch,w,h,round,why,sizeof why))
            return [NSString stringWithUTF8String:why];
    }
    return nil;
}
// Decided once, at the first present, at an awkward size and then the real one.
static BOOL quadAllowed(uint32_t w,uint32_t h){
    static int state;
    const char *s=getenv("TVK_PRESENT");
    if(!s||strcmp(s,"quad"))return NO;
    if(!state){
        NSString *bad=probeQuad(331,197,4);
        if(!bad)bad=probeQuad(w,h,2);
        state=bad?-1:1;
        printf("{\"present\":\"%s\",\"probe\":\"%s\"}\n",bad?"copy":"quad",bad?bad.UTF8String:"passed");
        fflush(stdout);
    }
    return state>0;
}

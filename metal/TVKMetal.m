// SPDX-License-Identifier: MIT
// One trusted process, one synchronous GPU queue. A command owns every resource
// referenced by recorded Vulkan commands until the fence has passed.
#import "TVKMetal.h"
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "tvk_m2v.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "tvk_layer.h"
#include "probe_check.h"
#pragma clang diagnostic ignored "-Wprotocol"
#pragma clang diagnostic ignored "-Wobjc-protocol-property-synthesis"

#define INSTANCE(X) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(CreateDevice) X(GetDeviceProcAddr) \
 X(GetPhysicalDeviceFormatProperties)
#define DEVICE(X) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(QueueWaitIdle) X(CmdPipelineBarrier) \
 X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory) \
 X(GetBufferDeviceAddress) X(UnmapMemory) X(FreeMemory) X(DestroyBuffer) X(CreateImage) X(DestroyImage) \
 X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
 X(CreateSampler) X(DestroySampler) X(CmdCopyBuffer) X(CmdFillBuffer) X(CmdCopyImageToBuffer) X(CmdCopyBufferToImage) X(CmdCopyImage) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreateGraphicsPipelines) X(CreatePipelineLayout) \
 X(DestroyPipeline) X(DestroyPipelineLayout) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CmdBlitImage) X(GetImageSubresourceLayout) \
 X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) \
 X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdDraw) X(CmdDrawIndexed) X(CmdSetViewport) \
 X(CmdSetScissor) X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable) \
 X(CmdSetDepthCompareOp) X(CmdSetPrimitiveTopology) X(CmdSetPrimitiveRestartEnable) X(CmdSetBlendConstants)
#define DECL(x) static PFN_vk##x vk##x;
DECL(CreateInstance) INSTANCE(DECL) DEVICE(DECL)
static VkPhysicalDeviceMemoryProperties memory;
static VkDevice gpu;
static VkPhysicalDevice physical;
static VkQueue queue;
static id<MTLDevice> device;
static NSError *problem(NSString *s) {
    NSLog(@"TVKMetal %@",s);
    return [NSError errorWithDomain:@"org.thea.TVKMetal" code:1 userInfo:@{NSLocalizedDescriptionKey:s}];
}
static id refuse(NSError **out, NSString *s) {
    NSError *e=problem(s);
    if(out)*out=e;
    return nil;
}
#define INIT(x) if(!(x)){problem(@#x);return NO;}
static BOOL start(void) {
    Dl_info info;
    INIT(dladdr((void *)TVKMetalCreateDevice,&info))
    NSString *dir=[[NSString stringWithUTF8String:info.dli_fname] stringByDeletingLastPathComponent];
    void *lib=dlopen([[dir stringByAppendingPathComponent:@"libvulkan_tesla.dylib"] fileSystemRepresentation],RTLD_LOCAL|RTLD_NOW);
    INIT(lib)
    PFN_vkGetInstanceProcAddr lookup=(PFN_vkGetInstanceProcAddr)dlsym(lib,"vk_icdGetInstanceProcAddr");
    INIT(lookup)
    VkInstance instance=NULL;
#define LOAD(x) INIT((vk##x=(PFN_vk##x)lookup(instance,"vk" #x)))
    LOAD(CreateInstance)
    INIT(!vkCreateInstance(&(VkInstanceCreateInfo){.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pApplicationInfo=&(VkApplicationInfo){.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_3}},NULL,&instance))
    INSTANCE(LOAD)
    uint32_t n=1;
    VkPhysicalDevice pd;
    INIT(!vkEnumeratePhysicalDevices(instance,&n,&pd)&&n==1)
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(pd,&props);
    vkGetPhysicalDeviceMemoryProperties(pd,&memory);
    physical=pd;
    INIT(props.vendorID==0x10de && props.deviceID==0x08a0 && props.apiVersion>=VK_API_VERSION_1_3)
    VkPhysicalDeviceVulkan13Features f13={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,.dynamicRendering=1};
    VkPhysicalDeviceVulkan12Features f12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&f13,.bufferDeviceAddress=1};
    VkPhysicalDeviceVulkan11Features f11={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,.pNext=&f12,.shaderDrawParameters=1};
    INIT(!vkCreateDevice(pd,&(VkDeviceCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&f11,
      .pEnabledFeatures=&(VkPhysicalDeviceFeatures){.shaderInt64=1,.shaderSampledImageArrayDynamicIndexing=1},
      .queueCreateInfoCount=1,.pQueueCreateInfos=&(VkDeviceQueueCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueCount=1,.pQueuePriorities=&(float){1}}},NULL,&gpu))
#define LOAD_DEVICE(x) INIT((vk##x=(PFN_vk##x)vkGetDeviceProcAddr(gpu,"vk" #x)))
    DEVICE(LOAD_DEVICE)
    vkGetDeviceQueue(gpu,0,0,&queue);
    return queue!=NULL;
}

// Only forward with a public method encoding, including inherited protocols.
static const char *encoding(Protocol *proto, SEL s) {
    const char *t=protocol_getMethodDescription(proto,s,YES,YES).types;
    if(!t)t=protocol_getMethodDescription(proto,s,NO,YES).types;
    if(t)return t;
    unsigned n=0;
    Protocol *__unsafe_unretained *parents=protocol_copyProtocolList(proto,&n);
    for(unsigned i=0;i<n&&!t;i++)t=encoding(parents[i],s);
    free(parents);
    return t;
}
@interface TVObject:NSObject
@property(copy) NSString *label;
- (void)unsupported:(NSString *)name;
@end
@implementation TVObject
- (id<MTLDevice>)device{return device;}
- (void)unsupported:(NSString *)name{problem(name);}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s {
    NSMethodSignature *sig=[super methodSignatureForSelector:s];
    if(sig)return sig;
    unsigned n=0;
    Protocol *__unsafe_unretained *list=class_copyProtocolList([self class],&n);
    const char *types=NULL;
    for(unsigned i=0;i<n&&!types;i++)types=encoding(list[i],s);
    free(list);
    if(!types)[self unsupported:NSStringFromSelector(s)];
    return types?[NSMethodSignature signatureWithObjCTypes:types]:nil;
}
- (void)forwardInvocation:(NSInvocation *)call {
    [self unsupported:NSStringFromSelector(call.selector)];
    NSUInteger len=call.methodSignature.methodReturnLength;
    if(len){void *zero=calloc(1,len);[call setReturnValue:zero];free(zero);}
}
@end
static BOOL allocate(VkMemoryRequirements r,VkDeviceMemory *m,BOOL mapped,BOOL address,VkMemoryPropertyFlags prefer) {
    // Tiled images each require their own kind. Buffers need a coherent mapping.
    uint32_t type=0;
    VkMemoryPropertyFlags need=mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT:VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    for(uint32_t i=0;prefer&&i<memory.memoryTypeCount;i++)
        if((r.memoryTypeBits&(1u<<i))&&(memory.memoryTypes[i].propertyFlags&(need|prefer))==(need|prefer)){need|=prefer;break;}
    while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
          (memory.memoryTypes[type].propertyFlags&need)!=need))type++;
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    return type<memory.memoryTypeCount&&!vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext=address?&flags:NULL,.memoryTypeIndex=type,.allocationSize=r.size},NULL,m);
}
@interface TVBuffer:TVObject<MTLBuffer>{
@public VkBuffer buf; VkDeviceMemory mem; void *map; NSUInteger size; VkDeviceAddress addr;
}
@end
@implementation TVBuffer
- (NSUInteger)length{return size;}
- (void *)contents{return map;}
- (MTLStorageMode)storageMode{return MTLStorageModeShared;}
- (MTLCPUCacheMode)cpuCacheMode{return MTLCPUCacheModeDefaultCache;}
- (void)dealloc{
    if(map)vkUnmapMemory(gpu,mem);
    if(buf)vkDestroyBuffer(gpu,buf,NULL);
    if(mem)vkFreeMemory(gpu,mem,NULL);
}
@end
// A readback buffer only receives copies. That is the one use for which the
// driver offers cached system memory: the CPU reads the arena uncached.
static TVBuffer *allocateBuffer(NSUInteger n,const void *data,BOOL readback) {
    if(!n||n>32*1024*1024)return refuse(NULL,@"buffer length");
    TVBuffer *b=[TVBuffer new];
    b->size=n;
    if(vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=n,
       .usage=readback?VK_BUFFER_USAGE_TRANSFER_DST_BIT:
       VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|
       VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT},NULL,&b->buf))return refuse(NULL,@"vkCreateBuffer");
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(gpu,b->buf,&r);
    if(!allocate(r,&b->mem,YES,!readback,readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:0)||vkBindBufferMemory(gpu,b->buf,b->mem,0)||
       vkMapMemory(gpu,b->mem,0,VK_WHOLE_SIZE,0,&b->map))return refuse(NULL,@"shared arena allocation");
    if(!readback)b->addr=vkGetBufferDeviceAddress(gpu,&(VkBufferDeviceAddressInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b->buf});
    if(data)memcpy(b->map,data,n);
    return b;
}
static TVBuffer *buffer(NSUInteger n,const void *data){return allocateBuffer(n,data,NO);}

@interface TVCommand:TVObject<MTLCommandBuffer>{
@public VkCommandPool pool; VkCommandBuffer cb; VkDescriptorPool descriptors;
    VkDescriptorPool full[255]; unsigned nfull;
    NSMutableArray *keep,*handlers,*scheduled,*presents;
    BOOL encodingNow,committed;
    NSError *failure;
    MTLCommandBufferStatus state;
    id<MTLCommandQueue> owner;
}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage;
- (BOOL)close;
- (BOOL)run;
- (void)fail:(NSString *)why;
@end
// Where a frame's time goes outside the draw itself (2026-12-27), printed with TVK_METAL_TIMING.
static struct {
    unsigned images,unpooled,released,records,drops;
    double create,memory,view,layout,release,record,run,drop;
} cost;
static void barrier(VkCommandBuffer c) {
    VkAccessFlags access=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(c,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,
        1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=access,.dstAccessMask=access},0,NULL,0,NULL);
}
static VkFormat format(MTLPixelFormat f) {
    switch(f){
    case MTLPixelFormatRGBA8Unorm:return VK_FORMAT_R8G8B8A8_UNORM;
    case MTLPixelFormatBGRA8Unorm:return VK_FORMAT_B8G8R8A8_UNORM;
    case MTLPixelFormatDepth32Float:return VK_FORMAT_D32_SFLOAT;
    default:return VK_FORMAT_UNDEFINED;
    }
}
@interface TVTexture:TVObject<MTLTexture>{
@public VkImage image; VkImageView view; VkDeviceMemory mem; uint32_t w,h;
    MTLPixelFormat pixel; VkImageAspectFlags aspect; MTLStorageMode storage; MTLTextureUsage usage;
    // A drawable's texture borrows the image of `base`, which owns it and outlives it.
    TVTexture *base;
    // For an image that owns itself: the recorded copy to the window picture, and that picture.
    TVCommand *copy; id into;
    BOOL timed;
}
@end
static BOOL region(TVTexture *t,MTLOrigin o,MTLSize s){
    return [t isKindOfClass:[TVTexture class]]&&!o.z&&s.depth==1&&s.width&&s.height&&
        o.x<t->w&&o.y<t->h&&s.width<=t->w-o.x&&s.height<=t->h-o.y;
}
static BOOL transfer(TVCommand *c,TVTexture *t,MTLOrigin o,MTLSize s,TVBuffer *b,NSUInteger offset,NSUInteger row,BOOL upload) {
    if(!region(t,o,s)||![b isKindOfClass:[TVBuffer class]]||offset%4||row%4||row<s.width*4||
       row>UINT32_MAX||offset>b->size||row*(s.height-1)+4*s.width>b->size-offset)return NO;
    VkBufferImageCopy copy={.bufferOffset=offset,.bufferRowLength=row/4,.imageSubresource={t->aspect,0,0,1},
        .imageOffset={o.x,o.y,0},.imageExtent={s.width,s.height,1}};
    [c->keep addObject:t];[c->keep addObject:b];
    barrier(c->cb);
    if(upload)vkCmdCopyBufferToImage(c->cb,b->buf,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
    else vkCmdCopyImageToBuffer(c->cb,t->image,VK_IMAGE_LAYOUT_GENERAL,b->buf,1,&copy);
    return YES;
}
static BOOL pixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,BOOL upload) {
    if(!ptr||level||!region(t,r.origin,r.size)||row<4*r.size.width||row>UINT32_MAX){problem(@"invalid 2D texture region");return NO;}
    NSUInteger pitch=r.size.width*4;
    TVBuffer *b=allocateBuffer(pitch*r.size.height,NULL,!upload);
    TVCommand *c=[TVCommand new];
    if(!b||!c)return NO;
    if(upload)for(NSUInteger i=0;i<r.size.height;i++)memcpy((char *)b->map+i*pitch,(char *)ptr+i*row,pitch);
    if(!transfer(c,t,r.origin,r.size,b,0,pitch,upload))return NO;
    [c commit];
    if(c->failure)return NO;
    if(!upload)for(NSUInteger i=0;i<r.size.height;i++)memcpy((char *)ptr+i*row,(char *)b->map+i*pitch,pitch);
    return YES;
}
@implementation TVTexture
- (NSUInteger)width{return w;}
- (NSUInteger)height{return h;}
- (NSUInteger)depth{return 1;}
- (NSUInteger)mipmapLevelCount{return 1;}
- (NSUInteger)sampleCount{return 1;}
- (NSUInteger)arrayLength{return 1;}
- (MTLTextureType)textureType{return MTLTextureType2D;}
- (MTLPixelFormat)pixelFormat{return pixel;}
- (MTLTextureUsage)usage{return usage;}
- (MTLStorageMode)storageMode{return storage;}
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m{pixels(self,p,n,r,m,NO);}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m withBytes:(const void *)p bytesPerRow:(NSUInteger)n{pixels(self,(void *)p,n,r,m,YES);}
- (void)dealloc{
    if(base)return;
    double start=CACurrentMediaTime();
    copy=nil;
    if(view)vkDestroyImageView(gpu,view,NULL);
    if(image)vkDestroyImage(gpu,image,NULL);
    if(mem)vkFreeMemory(gpu,mem,NULL);
    if(timed){cost.release+=CACurrentMediaTime()-start;cost.released++;}
}
@end
static TVTexture *lend(TVTexture *b){
    TVTexture *t=[TVTexture new];
    t->base=b;t->image=b->image;t->view=b->view;t->mem=b->mem;t->w=b->w;t->h=b->h;
    t->pixel=b->pixel;t->aspect=b->aspect;t->storage=b->storage;t->usage=b->usage;
    return t;
}
// `timed` marks a drawable's image and counts the parts of making it.
static TVTexture *makeTexture(MTLTextureDescriptor *d,BOOL timed){
    VkFormat f=format(d.pixelFormat);
    if(!f||d.textureType!=MTLTextureType2D||d.mipmapLevelCount!=1||d.arrayLength!=1||d.sampleCount!=1||d.depth!=1||
       !d.width||!d.height||d.width>8192||d.height>8192||(d.usage&~(MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget))||
       d.storageMode==MTLStorageModeMemoryless)return refuse(NULL,@"only single-level 2D RGBA8, BGRA8 or Depth32Float");
    TVTexture *t=[TVTexture new];
    t->w=d.width;t->h=d.height;t->pixel=d.pixelFormat;t->storage=d.storageMode;t->usage=d.usage;
    BOOL depth=f==VK_FORMAT_D32_SFLOAT;
    double start=CACurrentMediaTime();
    t->aspect=depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
    if(vkCreateImage(gpu,&(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=f,.extent={t->w,t->h,1},.mipLevels=1,.arrayLayers=1,.samples=1,
        .usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
        (depth?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)},NULL,&t->image))
        return refuse(NULL,@"vkCreateImage");
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(gpu,t->image,&r);
    VkImageSubresourceRange range={t->aspect,0,1,0,1};
    double created=CACurrentMediaTime();
    BOOL allocated=allocate(r,&t->mem,NO,NO,0);
    double held=CACurrentMediaTime();
    if(!allocated||vkBindImageMemory(gpu,t->image,t->mem,0)||
       vkCreateImageView(gpu,&(VkImageViewCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=t->image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=f,.subresourceRange=range},NULL,&t->view))return refuse(NULL,@"image allocation");
    double viewed=CACurrentMediaTime();
    TVCommand *c=[TVCommand new];
    if(!c)return nil;
    vkCmdPipelineBarrier(c->cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,
        &(VkImageMemoryBarrier){.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
          .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=t->image,
          .subresourceRange=range,.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT});
    [c commit];
    if(c->failure)return nil;
    if(timed){
        t->timed=YES;cost.images++;
        cost.create+=created-start;cost.memory+=held-created;cost.view+=viewed-held;
        cost.layout+=CACurrentMediaTime()-viewed;
    }
    return t;
}
static TVTexture *texture(MTLTextureDescriptor *d){return makeTexture(d,NO);}

@interface TVLibrary:TVObject<MTLLibrary>{
@public TVKLib *lib;
}
@end
@interface TVFunction:TVObject<MTLFunction>{
@public TVLibrary *library; NSUInteger index;
}
@end
@implementation TVFunction
- (NSString *)name{return [NSString stringWithUTF8String:tvk_m2v_function(library->lib,index)->name];}
- (MTLFunctionType)functionType{return (MTLFunctionType)tvk_m2v_function(library->lib,index)->stage;}
@end
@implementation TVLibrary
- (void)dealloc{tvk_m2v_close(lib);}
- (NSArray<NSString *> *)functionNames{
    NSMutableArray *a=[NSMutableArray array];
    for(size_t i=0;i<tvk_m2v_count(lib);i++)[a addObject:[NSString stringWithUTF8String:tvk_m2v_function(lib,i)->name]];
    return a;
}
- (id<MTLFunction>)newFunctionWithName:(NSString *)name{
    NSUInteger i=[self.functionNames indexOfObject:name];
    if(i==NSNotFound||!tvk_m2v_function(lib,i)->stage)return refuse(NULL,@"unknown or unsupported AIR function");
    TVFunction *f=[TVFunction new];f->library=self;f->index=i;return f;
}
@end
static TVLibrary *openLibrary(const void *data,size_t n,NSError **error){
    char why[1024]={0};
    TVKLib *lib=tvk_m2v_open(data,n,why);
    if(!lib)return refuse(error,[NSString stringWithUTF8String:why]);
    TVLibrary *l=[TVLibrary new];l->lib=lib;return l;
}
@interface TVDepth:TVObject<MTLDepthStencilState>{
@public VkCompareOp compare; BOOL write;
}
@end
@implementation TVDepth
@end
@interface TVSampler:TVObject<MTLSamplerState>{
@public VkSampler sampler; uint32_t flags;
}
@end
@implementation TVSampler
- (void)dealloc{if(sampler)vkDestroySampler(gpu,sampler,NULL);}
@end
static VkSamplerAddressMode mode(MTLSamplerAddressMode m){
    switch(m){
    case MTLSamplerAddressModeClampToEdge:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case MTLSamplerAddressModeRepeat:return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case MTLSamplerAddressModeMirrorRepeat:return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case MTLSamplerAddressModeClampToZero:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:return VK_SAMPLER_ADDRESS_MODE_MAX_ENUM;
    }
}
static TVSampler *samplerState(MTLSamplerDescriptor *d){
    VkSamplerCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=(VkFilter)d.magFilter,.minFilter=(VkFilter)d.minFilter,
        .addressModeU=mode(d.sAddressMode),.addressModeV=mode(d.tAddressMode),.addressModeW=mode(d.rAddressMode),.maxLod=0.25f};
    if(!d.normalizedCoordinates||d.mipFilter||d.maxAnisotropy!=1||d.compareFunction!=MTLCompareFunctionNever||
       ci.addressModeU==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM||ci.addressModeV==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM||
       ci.addressModeW==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM)return refuse(NULL,@"unsupported sampler");
    TVSampler *s=[TVSampler new];
    s->flags=(d.minFilter<<1)|(d.magFilter<<2)|(d.sAddressMode<<5)|(d.tAddressMode<<8)|(d.rAddressMode<<11);
    if(vkCreateSampler(gpu,&ci,NULL,&s->sampler))return refuse(NULL,@"vkCreateSampler");
    return s;
}

@interface TVPipeline:TVObject{
@public TVKPipe *pipe; const TVKOutput *out;
    VkPipelineLayout layout; VkPipeline pipeline; VkDescriptorSetLayout sets[2]; uint32_t count;
    VkShaderModule vs,fs; VkFormat color,depth;
}
@end
@implementation TVPipeline
- (void)dealloc{
    if(pipeline)vkDestroyPipeline(gpu,pipeline,NULL);
    if(layout)vkDestroyPipelineLayout(gpu,layout,NULL);
    for(int i=0;i<2;i++)if(sets[i])vkDestroyDescriptorSetLayout(gpu,sets[i],NULL);
    if(vs)vkDestroyShaderModule(gpu,vs,NULL);
    if(fs)vkDestroyShaderModule(gpu,fs,NULL);
    if(pipe)tvk_m2v_free(pipe);
}
@end
@interface TVRenderState:TVPipeline<MTLRenderPipelineState>
@end
@implementation TVRenderState
@end
static BOOL shader(TVKStage stage,VkShaderModule *module){
    return stage.bytes&&stage.entry&&!vkCreateShaderModule(gpu,&(VkShaderModuleCreateInfo){.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=stage.bytes,.pCode=stage.words},NULL,module);
}
static BOOL layoutFor(TVPipeline *p){
    const TVKOutput *o=p->out=tvk_m2v_output(p->pipe);
    if(!o||o->nbinding>64||o->nrange>3||o->nvb>16||o->nva>16||o->nspec>16)return NO;
    VkDescriptorSetLayoutBinding bindings[2][64];
    uint32_t n[2]={0};
    for(size_t i=0;i<o->nbinding;i++){
        TVKBinding b=o->bindings[i];
        if(b.set>1||!b.count||b.count>16)return NO;
        bindings[b.set][n[b.set]++]=(VkDescriptorSetLayoutBinding){b.binding,b.type,b.count,b.stages,NULL};
        if(p->count<=b.set)p->count=b.set+1;
    }
    for(uint32_t i=0;i<p->count;i++)
        if(vkCreateDescriptorSetLayout(gpu,&(VkDescriptorSetLayoutCreateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
           .bindingCount=n[i],.pBindings=bindings[i]},NULL,&p->sets[i]))return NO;
    VkPushConstantRange ranges[3];
    for(size_t i=0;i<o->nrange;i++){
        TVKRange r=o->ranges[i];
        if(r.offset>=128||r.size>128-r.offset)return NO;
        ranges[i]=(VkPushConstantRange){r.stages,r.offset,r.size};
    }
    return !vkCreatePipelineLayout(gpu,&(VkPipelineLayoutCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
       .setLayoutCount=p->count,.pSetLayouts=p->sets,.pushConstantRangeCount=o->nrange,.pPushConstantRanges=ranges},NULL,&p->layout);
}
static VkBlendFactor factor(MTLBlendFactor f){
    static const VkBlendFactor lut[]={VK_BLEND_FACTOR_ZERO,VK_BLEND_FACTOR_ONE,VK_BLEND_FACTOR_SRC_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,VK_BLEND_FACTOR_SRC_ALPHA,VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_COLOR,VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,VK_BLEND_FACTOR_DST_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,VK_BLEND_FACTOR_CONSTANT_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR,VK_BLEND_FACTOR_CONSTANT_ALPHA,VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA};
    return f<sizeof(lut)/sizeof(*lut)?lut[f]:VK_BLEND_FACTOR_MAX_ENUM;
}
static TVRenderState *renderState(MTLRenderPipelineDescriptor *d,NSError **error){
    TVFunction *v=(TVFunction *)d.vertexFunction,*f=(TVFunction *)d.fragmentFunction;
    MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[0];
    if(![v isKindOfClass:[TVFunction class]]||![f isKindOfClass:[TVFunction class]]||v.functionType!=MTLFunctionTypeVertex||
       f.functionType!=MTLFunctionTypeFragment||!format(a.pixelFormat)||a.pixelFormat==MTLPixelFormatDepth32Float||
       (d.depthAttachmentPixelFormat&&d.depthAttachmentPixelFormat!=MTLPixelFormatDepth32Float)||d.stencilAttachmentPixelFormat||
       d.rasterSampleCount!=1||!d.rasterizationEnabled||d.alphaToCoverageEnabled||d.alphaToOneEnabled)
        return refuse(error,@"need vertex and fragment functions, one color, optional D32, one sample");
    for(int i=1;i<8;i++)if(d.colorAttachments[i].pixelFormat)return refuse(error,@"multiple targets");
    TVKRender r={.color=a.pixelFormat,.depth=d.depthAttachmentPixelFormat};
    if(d.vertexDescriptor)for(int i=0;i<31;i++){
        MTLVertexAttributeDescriptor *attr=d.vertexDescriptor.attributes[i];
        MTLVertexBufferLayoutDescriptor *l=d.vertexDescriptor.layouts[i];
        if(attr.bufferIndex>=31||attr.offset>2047||l.stride>2048||l.stepRate>UINT32_MAX)return refuse(error,@"vertex layout limit");
        r.attributes[i]=(TVKAttr){attr.format,attr.offset,attr.bufferIndex};
        r.layouts[i]=(TVKLayout){l.stride,l.stepFunction,l.stepRate};
    }
    char why[1024]={0};
    TVRenderState *p=[TVRenderState new];
    p.label=d.label;
    p->pipe=tvk_m2v_render(v->library->lib,v->index,f->library->lib,f->index,&r,why);
    if(!p->pipe)return refuse(error,[NSString stringWithUTF8String:why]);
    if(!layoutFor(p)||!shader(p->out->vertex,&p->vs)||!shader(p->out->fragment,&p->fs))
        return refuse(error,@"Vulkan pipeline layout or shader creation");
    const TVKOutput *o=p->out;
    VkVertexInputBindingDescription bindings[16];
    VkVertexInputAttributeDescription attrs[16];
    for(size_t i=0;i<o->nvb;i++){
        TVKVertexBinding b=o->vb[i];
        if(b.binding>=16||b.buffer>=31||b.rate>1)return refuse(error,@"vertex binding");
        bindings[i]=(VkVertexInputBindingDescription){b.binding,b.stride,b.rate};
    }
    for(size_t i=0;i<o->nva;i++){
        TVKVertexAttr x=o->va[i];
        if(x.binding>=16||x.location>=16)return refuse(error,@"vertex location");
        attrs[i]=(VkVertexInputAttributeDescription){x.location,x.binding,x.format,x.offset};
    }
    VkPipelineColorBlendAttachmentState blend={.blendEnable=a.blendingEnabled,
        .srcColorBlendFactor=factor(a.sourceRGBBlendFactor),.dstColorBlendFactor=factor(a.destinationRGBBlendFactor),
        .srcAlphaBlendFactor=factor(a.sourceAlphaBlendFactor),.dstAlphaBlendFactor=factor(a.destinationAlphaBlendFactor),
        .colorBlendOp=(VkBlendOp)a.rgbBlendOperation,.alphaBlendOp=(VkBlendOp)a.alphaBlendOperation,
        .colorWriteMask=((a.writeMask&8)>>3)|((a.writeMask&4)>>1)|((a.writeMask&2)<<1)|((a.writeMask&1)<<3)};
    if(blend.srcColorBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||blend.dstColorBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||
       blend.srcAlphaBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||blend.dstAlphaBlendFactor==VK_BLEND_FACTOR_MAX_ENUM)
        return refuse(error,@"dual-source blending");
    p->color=format(a.pixelFormat);p->depth=format(d.depthAttachmentPixelFormat);
    VkDynamicState dyn[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_CULL_MODE,VK_DYNAMIC_STATE_FRONT_FACE,
       VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
       VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkGraphicsPipelineCreateInfo ci={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.layout=p->layout,
      .pNext=&(VkPipelineRenderingCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,.colorAttachmentCount=1,
        .pColorAttachmentFormats=&p->color,.depthAttachmentFormat=p->depth},
      .stageCount=2,.pStages=(VkPipelineShaderStageCreateInfo[]){
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.module=p->vs,.pName=o->vertex.entry},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=p->fs,.pName=o->fragment.entry}},
      .pVertexInputState=&(VkPipelineVertexInputStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount=o->nvb,.pVertexBindingDescriptions=bindings,.vertexAttributeDescriptionCount=o->nva,.pVertexAttributeDescriptions=attrs},
      .pInputAssemblyState=&(VkPipelineInputAssemblyStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
      .pViewportState=&(VkPipelineViewportStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,.scissorCount=1},
      .pRasterizationState=&(VkPipelineRasterizationStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1},
      .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=1},
      .pDepthStencilState=&(VkPipelineDepthStencilStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO},
      .pColorBlendState=&(VkPipelineColorBlendStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&blend},
      .pDynamicState=&(VkPipelineDynamicStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=sizeof(dyn)/sizeof(*dyn),.pDynamicStates=dyn}};
    if(vkCreateGraphicsPipelines(gpu,NULL,1,&ci,NULL,&p->pipeline))return refuse(error,@"vkCreateGraphicsPipelines");
    return p;
}

// A draw captures its own resource table. Never update a descriptor set
// referenced by an earlier draw in the same command buffer.
typedef struct {
    __unsafe_unretained TVBuffer *buf[31];
    NSUInteger offset[31];
    __unsafe_unretained TVTexture *tex[31];
    __unsafe_unretained TVSampler *samp[31];
} Slots;
@interface TVEncoder:TVObject{
@public TVCommand *cmd; BOOL ended; Slots vertex,fragment; TVPipeline *ps;
}
- (void)endEncoding;
@end
#define VALIDATE(ok) do{if(ended||cmd->committed||cmd->failure||!(ok)){[cmd fail:@#ok];return;}}while(0)
@implementation TVEncoder
- (void)unsupported:(NSString *)why{[cmd fail:why];}
- (void)pushDebugGroup:(NSString *)s{}
- (void)popDebugGroup{}
- (void)insertDebugSignpost:(NSString *)s{}
- (void)endEncoding{
    if(ended||cmd->committed){[cmd fail:@"encoder ended twice"];return;}
    cmd->encodingNow=NO;ended=YES;
}
@end
// Written to not wrap around: every index below 31.
#define RANGE(r) ((r).location<31&&(r).length<=31-(r).location)
#define SLOTS(prefix,slot) \
- (void)set##prefix##Buffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!b||([(id)b isKindOfClass:[TVBuffer class]]&&o<b.length))); \
    if(b)[cmd->keep addObject:b]; slot.buf[i]=(TVBuffer *)b;slot.offset[i]=o; } \
- (void)set##prefix##BufferOffset:(NSUInteger)o atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&slot.buf[i]&&o<slot.buf[i]->size);slot.offset[i]=o;} \
- (void)set##prefix##Bytes:(const void *)data length:(NSUInteger)n atIndex:(NSUInteger)i{ \
    VALIDATE(data&&n&&n<=4096);TVBuffer *b=buffer(n,data);VALIDATE(b);[self set##prefix##Buffer:b offset:0 atIndex:i];} \
- (void)set##prefix##Texture:(id<MTLTexture>)t atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!t||[(id)t isKindOfClass:[TVTexture class]]));if(t)[cmd->keep addObject:t];slot.tex[i]=(TVTexture *)t;} \
- (void)set##prefix##SamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!s||[(id)s isKindOfClass:[TVSampler class]]));if(s)[cmd->keep addObject:s];slot.samp[i]=(TVSampler *)s;} \
- (void)set##prefix##Buffers:(const id<MTLBuffer> [])b offsets:(const NSUInteger [])o withRange:(NSRange)r{ \
    VALIDATE(RANGE(r));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##Buffer:b[k] offset:o[k] atIndex:r.location+k];} \
- (void)set##prefix##Textures:(const id<MTLTexture> [])t withRange:(NSRange)r{ \
    VALIDATE(RANGE(r));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##Texture:t[k] atIndex:r.location+k];} \
- (void)set##prefix##SamplerStates:(const id<MTLSamplerState> [])s withRange:(NSRange)r{ \
    VALIDATE(RANGE(r));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##SamplerState:s[k] atIndex:r.location+k];}

static BOOL newPool(TVCommand *c){
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,128},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,128},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,480},{VK_DESCRIPTOR_TYPE_SAMPLER,512}};
    if(c->descriptors){
        if(c->nfull==sizeof(c->full)/sizeof(*c->full))return NO;
        c->full[c->nfull++]=c->descriptors;c->descriptors=VK_NULL_HANDLE;
    }
    return !vkCreateDescriptorPool(gpu,&(VkDescriptorPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=128,.poolSizeCount=4,.pPoolSizes=sizes},NULL,&c->descriptors);
}
static BOOL bindResources(TVEncoder *e){
    const VkPipelineBindPoint point=VK_PIPELINE_BIND_POINT_GRAPHICS;
    TVCommand *c=e->cmd;
    TVPipeline *p=e->ps;
    const TVKOutput *o=p->out;
    VkDescriptorSet sets[2];
    if(p->count){
        if(!c->descriptors&&!newPool(c))return NO;
        VkDescriptorSetAllocateInfo want={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool=c->descriptors,.descriptorSetCount=p->count,.pSetLayouts=p->sets};
        if(vkAllocateDescriptorSets(gpu,&want,sets)){
            if(!newPool(c))return NO;
            want.descriptorPool=c->descriptors;
            if(vkAllocateDescriptorSets(gpu,&want,sets))return NO;
        }
    }
    uint8_t bytes[128]={0};
    VkDescriptorImageInfo images[15]={0},samplers[16]={0};
    unsigned ni=0,ns=0;
    for(size_t k=0;k<o->npush;k++){
        TVKPush a=o->push[k];
        Slots *s=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT?&e->fragment:&e->vertex;
        uint32_t i=a.index;
        if(i>=31||a.offset>=128||a.size>128-a.offset)return NO;
        TVBuffer *b=s->buf[i];TVTexture *t=s->tex[i];TVSampler *sm=s->samp[i];
        uint64_t value=0;
        switch(a.kind){
        case TVK_ZERO:case TVK_LEVEL_BASE:continue;
        case TVK_ADDRESS:
            if(!b||!b->addr||(a.alignment&&(b->addr+s->offset[i])%a.alignment)||a.minimum>b->size-s->offset[i])return NO;
            // metal2vulkan adds its guest-address bias during physical loads.
            value=b->addr+s->offset[i]-UINT64_C(0x80000000);break;
        case TVK_BOUNDS:if(!b)return NO;value=s->offset[i]|((uint64_t)b->size<<32);break;
        case TVK_OFFSET:if(!b)return NO;value=s->offset[i]%256;break;
        case TVK_LEVELS:if(!t)return NO;value=1;break;
        case TVK_SIZE:if(!t)return NO;value=t->w|(t->h<<16);break;
        case TVK_TEXTURE:
            if(!t||ni>=15)return NO;
            images[ni]=(VkDescriptorImageInfo){NULL,t->view,VK_IMAGE_LAYOUT_GENERAL};
            // Identity swizzle codes R/G/B=4, A=6 in the translated resource ID.
            value=((uint64_t)((t->pixel<<16)|0xd24)<<32)|ni++;
            break;
        case TVK_SAMPLER:
            if(!sm||ns>=16)return NO;
            // Prefer nonzero IDs even for an all-zero nearest sampler.
            samplers[(ns+1)%16].sampler=sm->sampler;
            value=((uint64_t)sm->flags<<32)|((++ns)%16);break;
        default:return NO;
        }
        if(a.size>8)return NO;
        memcpy(bytes+a.offset,&value,a.size);
    }
    // No partially-bound descriptor arrays on Tesla.
    for(unsigned i=ni;i<15;i++)images[i]=images[0];
    for(unsigned i=0;i<16;i++)if(!samplers[i].sampler)samplers[i]=samplers[1];
    for(size_t k=0;k<o->nbinding;k++){
        TVKBinding a=o->bindings[k];
        VkWriteDescriptorSet w={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[a.set],
            .dstBinding=a.binding,.descriptorCount=a.count,.descriptorType=a.type};
        VkDescriptorBufferInfo info;
        if(a.type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE&&ni&&a.count==15)w.pImageInfo=images;
        else if(a.type==VK_DESCRIPTOR_TYPE_SAMPLER&&ns&&a.count==16)w.pImageInfo=samplers;
        else if((a.type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||a.type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)&&a.count==1&&a.buffer<31){
            Slots *s=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT?&e->fragment:&e->vertex;
            TVBuffer *b=s->buf[a.buffer];
            if(!b)return NO;
            NSUInteger off=s->offset[a.buffer]&~(NSUInteger)255;
            NSUInteger len=b->size-off;
            if(a.type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&len>65536)len=65536;
            info=(VkDescriptorBufferInfo){b->buf,off,len};w.pBufferInfo=&info;
        }else return NO;
        vkUpdateDescriptorSets(gpu,1,&w,0,NULL);
    }
    if(p->count)vkCmdBindDescriptorSets(c->cb,point,p->layout,0,p->count,sets,0,NULL);
    for(size_t k=0;k<o->nrange;k++){
        TVKRange a=o->ranges[k];
        vkCmdPushConstants(c->cb,p->layout,a.stages,a.offset,a.size,bytes+a.offset);
    }
    return YES;
}
@interface TVRender:TVEncoder<MTLRenderCommandEncoder>{
@public TVTexture *target,*z;
}
@end
@implementation TVRender
SLOTS(Vertex,vertex)
SLOTS(Fragment,fragment)
- (void)endEncoding{
    if(!ended&&!cmd->committed)vkCmdEndRendering(cmd->cb);
    [super endEncoding];
}
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p{
    VALIDATE([(id)p isKindOfClass:[TVRenderState class]]);
    ps=(TVPipeline *)p;
    VALIDATE(ps->color==format(target->pixel)&&ps->depth==(z?format(z->pixel):VK_FORMAT_UNDEFINED));
    [cmd->keep addObject:p];vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,ps->pipeline);
}
- (void)setDepthStencilState:(id<MTLDepthStencilState>)state{
    TVDepth *d=(TVDepth *)state;
    VALIDATE(!d||(z&&[d isKindOfClass:[TVDepth class]]));
    vkCmdSetDepthTestEnable(cmd->cb,d!=nil);
    vkCmdSetDepthWriteEnable(cmd->cb,d&&d->write);
    vkCmdSetDepthCompareOp(cmd->cb,d?d->compare:VK_COMPARE_OP_ALWAYS);
}
- (void)setViewport:(MTLViewport)v{
    VALIDATE(v.width>0&&v.height>0&&v.width<=8192&&v.height<=8192&&v.znear>=0&&v.znear<=1&&v.zfar>=0&&v.zfar<=1);
    vkCmdSetViewport(cmd->cb,0,1,&(VkViewport){v.originX,v.originY+v.height,v.width,-v.height,v.znear,v.zfar});
}
- (void)setScissorRect:(MTLScissorRect)s{
    VALIDATE(s.x<=target->w&&s.y<=target->h&&s.width<=target->w-s.x&&s.height<=target->h-s.y);
    vkCmdSetScissor(cmd->cb,0,1,&(VkRect2D){{s.x,s.y},{s.width,s.height}});
}
- (void)setCullMode:(MTLCullMode)m{VALIDATE(m<=MTLCullModeBack);vkCmdSetCullMode(cmd->cb,(VkCullModeFlags)m);}
- (void)setFrontFacingWinding:(MTLWinding)w{
    VALIDATE(w<=MTLWindingCounterClockwise);
    vkCmdSetFrontFace(cmd->cb,w==MTLWindingClockwise?VK_FRONT_FACE_CLOCKWISE:VK_FRONT_FACE_COUNTER_CLOCKWISE);
}
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a{
    VALIDATE(YES);vkCmdSetBlendConstants(cmd->cb,(float[]){r,g,b,a});
}
- (void)draw:(MTLPrimitiveType)type start:(NSUInteger)first count:(NSUInteger)n instances:(NSUInteger)instances
     indices:(TVBuffer *)ib offset:(NSUInteger)off indexType:(MTLIndexType)it base:(NSInteger)base initial:(NSUInteger)initial{
    VALIDATE(ps&&type>=MTLPrimitiveTypeTriangle&&type<=MTLPrimitiveTypeTriangleStrip&&first<=UINT32_MAX&&
        n<=UINT32_MAX&&instances<=UINT32_MAX&&initial<=UINT32_MAX&&base>=INT32_MIN&&base<=INT32_MAX);
    if(!n||!instances)return;
    vkCmdSetPrimitiveTopology(cmd->cb,type==MTLPrimitiveTypeTriangle?VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    vkCmdSetPrimitiveRestartEnable(cmd->cb,ib&&type==MTLPrimitiveTypeTriangleStrip);
    for(size_t k=0;k<ps->out->nvb;k++){
        TVKVertexBinding a=ps->out->vb[k];
        TVBuffer *b=vertex.buf[a.buffer];
        VkDeviceSize at=vertex.offset[a.buffer];
        VALIDATE(b&&at<b->size);
        vkCmdBindVertexBuffers(cmd->cb,a.binding,1,&b->buf,&at);
    }
    VALIDATE(bindResources(self));
    if(ib){
        NSUInteger stride=it==MTLIndexTypeUInt16?2:4;
        VALIDATE([ib isKindOfClass:[TVBuffer class]]&&it<=MTLIndexTypeUInt32&&off%stride==0&&off<ib->size&&n<=(ib->size-off)/stride);
        [cmd->keep addObject:ib];
        vkCmdBindIndexBuffer(cmd->cb,ib->buf,off,stride==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd->cb,n,instances,0,base,initial);
    }else vkCmdDraw(cmd->cb,n,instances,first,initial);
}
#define DRAW drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n
- (void)DRAW{[self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:1];}
- (void)DRAW instanceCount:(NSUInteger)i{[self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:i baseInstance:0];}
- (void)DRAW instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b{
    [self draw:t start:s count:n instances:i indices:nil offset:0 indexType:0 base:0 initial:b];
}
#define INDEXED drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)it indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
- (void)INDEXED{[self drawIndexedPrimitives:t indexCount:n indexType:it indexBuffer:b indexBufferOffset:o instanceCount:1];}
- (void)INDEXED instanceCount:(NSUInteger)i{
    [self drawIndexedPrimitives:t indexCount:n indexType:it indexBuffer:b indexBufferOffset:o instanceCount:i baseVertex:0 baseInstance:0];
}
- (void)INDEXED instanceCount:(NSUInteger)i baseVertex:(NSInteger)v baseInstance:(NSUInteger)initial{
    VALIDATE(b);[self draw:t start:0 count:n instances:i indices:(TVBuffer *)b offset:o indexType:it base:v initial:initial];
}
@end

@interface TVBlit:TVEncoder<MTLBlitCommandEncoder>
@end
@implementation TVBlit
- (void)synchronizeResource:(id<MTLResource>)r{}
- (void)synchronizeTexture:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l{}
- (void)copyFromBuffer:(id<MTLBuffer>)src sourceOffset:(NSUInteger)o toBuffer:(id<MTLBuffer>)dst destinationOffset:(NSUInteger)d size:(NSUInteger)n{
    TVBuffer *a=(TVBuffer *)src,*b=(TVBuffer *)dst;
    VALIDATE([a isKindOfClass:[TVBuffer class]]&&[b isKindOfClass:[TVBuffer class]]&&n&&o<a->size&&d<b->size&&
             n<=a->size-o&&n<=b->size-d&&(a!=b||o+n<=d||d+n<=o));
    [cmd->keep addObject:a];[cmd->keep addObject:b];barrier(cmd->cb);
    vkCmdCopyBuffer(cmd->cb,a->buf,b->buf,1,&(VkBufferCopy){o,d,n});
}
// macOS Metal wants a multiple of four for both, as the chip's fill does.
- (void)fillBuffer:(id<MTLBuffer>)buffer range:(NSRange)range value:(uint8_t)value{
    TVBuffer *b=(TVBuffer *)buffer;
    VALIDATE([b isKindOfClass:[TVBuffer class]]&&range.length&&range.location<b->size&&
             range.length<=b->size-range.location&&!(range.location&3)&&!(range.length&3));
    [cmd->keep addObject:b];barrier(cmd->cb);
    vkCmdFillBuffer(cmd->cb,b->buf,range.location,range.length,value*0x01010101u);
}
- (void)copyFromTexture:(id<MTLTexture>)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)o
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl destinationOrigin:(MTLOrigin)d{
    TVTexture *a=(TVTexture *)src,*b=(TVTexture *)dst;
    VALIDATE(!ss&&!sl&&!ds&&!dl&&a!=b&&region(a,o,n)&&region(b,d,n)&&a->pixel==b->pixel);
    [cmd->keep addObject:a];[cmd->keep addObject:b];barrier(cmd->cb);
    vkCmdCopyImage(cmd->cb,a->image,VK_IMAGE_LAYOUT_GENERAL,b->image,VK_IMAGE_LAYOUT_GENERAL,1,&(VkImageCopy){
        .srcSubresource={a->aspect,0,0,1},.dstSubresource={b->aspect,0,0,1},
        .srcOffset={o.x,o.y,0},.dstOffset={d.x,d.y,0},.extent={n.width,n.height,1}});
}
- (void)copyFromTexture:(id<MTLTexture>)a toTexture:(id<MTLTexture>)b{
    [self copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:(MTLOrigin){0} sourceSize:(MTLSize){a.width,a.height,1}
        toTexture:b destinationSlice:0 destinationLevel:0 destinationOrigin:(MTLOrigin){0}];
}
- (void)copyFromBuffer:(id<MTLBuffer>)b sourceOffset:(NSUInteger)off sourceBytesPerRow:(NSUInteger)row sourceBytesPerImage:(NSUInteger)pitch
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)t destinationSlice:(NSUInteger)s destinationLevel:(NSUInteger)l destinationOrigin:(MTLOrigin)o{
    VALIDATE(!l&&!s&&transfer(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,YES));
}
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o sourceSize:(MTLSize)n
     toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)pitch{
    VALIDATE(!l&&!s&&transfer(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,NO));
}
@end

#include <unistd.h>
#include "Present.inc"

@interface TVLayer:CALayer<TVKDrawableLayer>{
@public void *presenter; TVBuffer *staging; TVLinear *picture;
    TVTexture *ring[3]; __weak TVTexture *lent[3];
    double presented; // when this layer last showed a frame
}
- (TVTexture *)drawableImage:(MTLTextureDescriptor *)d;
@property(nonatomic,strong) id<MTLDevice> device;
@property(nonatomic) MTLPixelFormat pixelFormat;
@property(nonatomic) CGSize drawableSize;
@end
@interface TVDrawable:TVObject<CAMetalDrawable>{
@public TVLayer *surface; TVTexture *image; BOOL shown; CFTimeInterval hold;
}
- (BOOL)publish;
- (BOOL)publishSurface;
@end
@implementation TVLayer
- (void)dealloc{if(presenter)tvk_layer_close(presenter);}
- (id<CAMetalDrawable>)nextDrawable{
    CGSize s=self.drawableSize;
    if(self.device!=device||self.pixelFormat!=MTLPixelFormatBGRA8Unorm||!(s.width>=1&&s.height>=1&&s.width<=8192&&s.height<=8192))
        return refuse(NULL,@"expected a nonempty BGRA8 drawable");
    MTLTextureDescriptor *d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:self.pixelFormat width:s.width height:s.height mipmapped:NO];
    d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageRenderTarget;
    double start=CACurrentMediaTime();
    TVDrawable *a=[TVDrawable new];a->surface=self;a->image=[self drawableImage:d];
    timing.drawable+=CACurrentMediaTime()-start;
    return a->image?a:nil;
}
// Up to three images are kept and lent again. One is free only when its last borrower is gone:
// the drawable, the program's reference to the texture, and every command buffer that used it each
// hold the borrowed object. When all three are out, the frame gets an image of its own, as before.
- (TVTexture *)drawableImage:(MTLTextureDescriptor *)d{
    const char *mode=getenv("TVK_METAL_DRAWABLES");
    BOOL pool=!mode||strcmp(mode,"fresh");
    for(int i=0;i<3;i++)if(ring[i]&&(!pool||ring[i]->w!=d.width||ring[i]->h!=d.height)){ring[i]=nil;lent[i]=nil;}
    int slot=-1;
    // An image that exists goes first, so no more are made than are in use at once: VRAM is small.
    for(int i=0;pool&&i<3&&slot<0;i++)if(ring[i]&&!lent[i])slot=i;
    for(int i=0;pool&&i<3&&slot<0;i++)if(!ring[i]&&(ring[i]=makeTexture(d,YES)))slot=i;
    if(slot<0){
        if(pool)cost.unpooled++;
        return makeTexture(d,YES);
    }
    TVTexture *t=lend(ring[slot]);
    lent[slot]=t;
    return t;
}
@end
CALayer<TVKDrawableLayer> *TVKMetalCreateLayer(id<MTLDevice> d){
    if(!d||d!=device)return refuse(NULL,@"foreign device");
    TVLayer *l=[TVLayer layer];l.device=d;l.pixelFormat=MTLPixelFormatBGRA8Unorm;return l;
}
@implementation TVDrawable
- (id<MTLTexture>)texture{return image;}
// Ours, not a CAMetalLayer: the public drawable protocol promises that class.
- (CAMetalLayer *)layer{return (CAMetalLayer *)surface;}
- (void)present{[self publish];}
- (void)presentAfterMinimumDuration:(CFTimeInterval)duration{
    hold=duration;[self publish];
}
- (BOOL)publish{
    if(shown||![NSThread isMainThread]){problem(@"present once on the main thread");return NO;}
    shown=YES;
    static BOOL registered;
    if(!registered){registered=YES;atexit(reportTiming);}
    // The frame before this one stays for at least `hold`. Never wait more than
    // a second, whatever was asked.
    double wait=hold>0&&surface->presented?surface->presented+hold-CACurrentMediaTime():0;
    if(wait>0)usleep((useconds_t)((wait<1?wait:1)*1e6));
    surface->presented=CACurrentMediaTime();
    timing.cgimage=cgimagePath();
    if(!timing.cgimage)return [self publishSurface];
    size_t w=image->w,h=image->h;
    double start=CACurrentMediaTime();
    NSMutableData *data=[NSMutableData dataWithLength:w*h*4];
    if(!pixels(image,data.mutableBytes,w*4,MTLRegionMake2D(0,0,w,h),0,NO))return NO;
    double copied=CACurrentMediaTime();
    CGDataProviderRef provider=CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
    CGColorSpaceRef rgb=CGColorSpaceCreateDeviceRGB();
    CGImageRef frame=provider&&rgb?CGImageCreate(w,h,8,32,w*4,rgb,kCGBitmapByteOrder32Little|kCGImageAlphaNoneSkipFirst,
        provider,NULL,0,kCGRenderingIntentDefault):NULL;
    if(provider)CGDataProviderRelease(provider);
    if(rgb)CGColorSpaceRelease(rgb);
    if(!frame){problem(@"CGImageCreate");return NO;}
    double built=CACurrentMediaTime();
    [CATransaction begin];[CATransaction setDisableActions:YES];
    surface.contents=(__bridge id)frame;
    [CATransaction commit];
    CGImageRelease(frame);
    timing.gpuCopy+=copied-start;timing.copy+=built-copied;timing.commit+=CACurrentMediaTime()-built;timing.frames++;
    return YES;
}
- (BOOL)publishSurface{
    uint32_t w=image->w,h=image->h;
    if(!surface->presenter){
        surface->presenter=tvk_layer_open((__bridge const void *)surface,0);
        // As CAMetalLayer by default: the alpha the program drew does not show through.
        surface.opaque=YES;
    }
    if(!surface->presenter){problem(@"cannot open the layer presenter");return NO;}
    const unsigned char *map=NULL;size_t pitch=0;
    BOOL quad=quadAllowed(w,h);
    double start=CACurrentMediaTime();
    id into;
    if(quad){
        TVLinear *p=surface->picture;
        if(!p||p->w!=w||p->h!=h)p=surface->picture=linearPicture(w,h);
        if(!p){problem(@"no memory for the window picture");return NO;}
        into=p;map=p->map;pitch=p->pitch;
    }else{
        NSUInteger bytes=(NSUInteger)w*h*4;
        TVBuffer *b=surface->staging;
        if(!b||b->size!=bytes)b=surface->staging=allocateBuffer(bytes,NULL,YES);
        if(!b){problem(@"no memory for the window picture");return NO;}
        into=b;map=b->map;pitch=(size_t)w*4;
    }
    // The copy is recorded once for each image and submitted again every frame.
    // TVK_METAL_COPY=fresh records it each frame, as before.
    const char *mode=getenv("TVK_METAL_COPY");
    BOOL once=!mode||strcmp(mode,"fresh");
    TVTexture *owner=image->base?image->base:image;
    TVCommand *c=once&&owner->into==into?owner->copy:nil;
    if(!c){
        double recording=CACurrentMediaTime();
        c=[[TVCommand alloc] initWithUsage:once?0:VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT];
        if(!c)return NO;
        if(quad)blitPicture(c,image,into);
        else if(!transfer(c,image,MTLOriginMake(0,0,0),MTLSizeMake(w,h,1),into,0,(NSUInteger)w*4,NO))return NO;
        if(![c close])return NO;
        // Holding the borrowed texture here would keep its image out of the ring for good.
        [c->keep removeAllObjects];
        if(once){owner->copy=c;owner->into=into;}
        cost.record+=CACurrentMediaTime()-recording;cost.records++;
    }
    double running=CACurrentMediaTime();
    if(![c run])return NO;
    cost.run+=CACurrentMediaTime()-running;
    if(!once){
        double dropping=CACurrentMediaTime();
        c=nil;
        cost.drop+=CACurrentMediaTime()-dropping;cost.drops++;
    }
    double copied=CACurrentMediaTime();
    uint64_t ns[5];
    // The program paces its own frames, so never wait for a display tick here.
    VkResult r=tvk_layer_publish(surface->presenter,(VkExtent2D){w,h},map,pitch,1,1,ns);
    if(r){problem([NSString stringWithFormat:@"layer publish %d",r]);return NO;}
    timing.quad=quad;
    timing.gpuCopy+=copied-start;timing.copy+=ns[0]*1e-9;timing.prepare+=ns[2]*1e-9;
    timing.pace+=ns[3]*1e-9;timing.commit+=ns[4]*1e-9;timing.frames++;
    return YES;
}
@end

static BOOL attachment(MTLRenderPassAttachmentDescriptor *a,VkRenderingAttachmentInfo *r){
    TVTexture *t=(TVTexture *)a.texture;
    if(![t isKindOfClass:[TVTexture class]]||a.level||a.slice||a.depthPlane||a.resolveTexture||
        a.loadAction>MTLLoadActionClear||a.storeAction>MTLStoreActionStore)return NO;
    *r=(VkRenderingAttachmentInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,.imageView=t->view,
        .imageLayout=VK_IMAGE_LAYOUT_GENERAL,.loadOp=a.loadAction==MTLLoadActionClear?VK_ATTACHMENT_LOAD_OP_CLEAR:
        (a.loadAction==MTLLoadActionLoad?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_DONT_CARE),
        .storeOp=a.storeAction==MTLStoreActionStore?VK_ATTACHMENT_STORE_OP_STORE:VK_ATTACHMENT_STORE_OP_DONT_CARE};
    return YES;
}
@implementation TVCommand
- (instancetype)init{return [self initWithUsage:VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT];}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage{
    self=[super init];if(!self)return nil;
    keep=[NSMutableArray array];handlers=[NSMutableArray array];scheduled=[NSMutableArray array];presents=[NSMutableArray array];
    if(vkCreateCommandPool(gpu,&(VkCommandPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool)||
       vkAllocateCommandBuffers(gpu,&(VkCommandBufferAllocateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
          .commandPool=pool,.commandBufferCount=1},&cb)||
       vkBeginCommandBuffer(cb,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
          .flags=usage}))return refuse(NULL,@"Vulkan command allocation");
    return self;
}
- (void)dealloc{
    if(pool)vkDestroyCommandPool(gpu,pool,NULL);
    if(descriptors)vkDestroyDescriptorPool(gpu,descriptors,NULL);
    for(unsigned i=0;i<nfull;i++)vkDestroyDescriptorPool(gpu,full[i],NULL);
}
- (void)fail:(NSString *)why{if(!failure)failure=problem(why);}
- (void)unsupported:(NSString *)why{[self fail:why];}
- (NSError *)error{return failure;}
- (MTLCommandBufferStatus)status{return state;}
- (id<MTLCommandQueue>)commandQueue{return owner;}
- (BOOL)retainedReferences{return YES;}
- (void)pushDebugGroup:(NSString *)s{}
- (void)popDebugGroup{}
- (BOOL)beginEncoder{
    if(encodingNow||committed||failure){[self fail:@"invalid encoder state"];return NO;}
    encodingNow=YES;return YES;
}
- (id<MTLBlitCommandEncoder>)blitCommandEncoder{
    if(![self beginEncoder])return nil;
    TVBlit *e=[TVBlit new];e->cmd=self;return e;
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoder{[self fail:@"compute is not supported"];return nil;}
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d{
    if(![self beginEncoder])return nil;
    TVRender *e=[TVRender new];e->cmd=self;
    MTLRenderPassColorAttachmentDescriptor *a=d.colorAttachments[0];
    e->target=(TVTexture *)a.texture;e->z=(TVTexture *)d.depthAttachment.texture;
    VkRenderingAttachmentInfo color,depth;
    for(int i=1;i<8;i++)if(d.colorAttachments[i].texture){[self fail:@"multiple targets"];return nil;}
    if(!attachment(a,&color)||e->target->aspect!=VK_IMAGE_ASPECT_COLOR_BIT||d.stencilAttachment.texture||
        (e->z&&(!attachment(d.depthAttachment,&depth)||e->z->aspect!=VK_IMAGE_ASPECT_DEPTH_BIT||
         e->z->w!=e->target->w||e->z->h!=e->target->h))){[self fail:@"invalid render attachments"];return nil;}
    [keep addObject:e->target];
    if(e->z){[keep addObject:e->z];depth.clearValue.depthStencil.depth=d.depthAttachment.clearDepth;}
    MTLClearColor v=a.clearColor;
    color.clearValue.color=(VkClearColorValue){.float32={v.red,v.green,v.blue,v.alpha}};
    uint32_t w=e->target->w,h=e->target->h;
    barrier(cb);
    vkCmdBeginRendering(cb,&(VkRenderingInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,.renderArea={{0,0},{w,h}},
        .layerCount=1,.colorAttachmentCount=1,.pColorAttachments=&color,.pDepthAttachment=e->z?&depth:NULL});
    [e setViewport:(MTLViewport){0,0,w,h,0,1}];[e setScissorRect:(MTLScissorRect){0,0,w,h}];
    [e setDepthStencilState:nil];[e setCullMode:MTLCullModeNone];[e setFrontFacingWinding:MTLWindingClockwise];
    [e setBlendColorRed:0 green:0 blue:0 alpha:0];
    return e;
}
- (void)presentDrawable:(id<MTLDrawable>)d{
    if(committed||![(id)d isKindOfClass:[TVDrawable class]])[self fail:@"invalid drawable"];
    else [presents addObject:d];
}
- (void)presentDrawable:(id<MTLDrawable>)d afterMinimumDuration:(CFTimeInterval)duration{
    if([(id)d isKindOfClass:[TVDrawable class]])((TVDrawable *)d)->hold=duration;
    [self presentDrawable:d];
}
- (void)addCompletedHandler:(MTLCommandBufferHandler)block{
    if(block&&!committed)[handlers addObject:[block copy]];else [self fail:@"late completion handler"];
}
- (void)addScheduledHandler:(MTLCommandBufferHandler)block{
    if(block&&!committed)[scheduled addObject:[block copy]];else [self fail:@"late scheduled handler"];
}
- (void)commit{
    @synchronized(self){
        if(committed){problem(@"duplicate commit");return;}
        committed=YES;
        if(encodingNow)[self fail:@"missing endEncoding"];
        if(!failure)[self close];
        state=MTLCommandBufferStatusCommitted;
        if(!failure){
            double submitted=CACurrentMediaTime();
            [self run];
            if(presents.count)timing.submit+=CACurrentMediaTime()-submitted;
        }
        if(!failure){
            state=MTLCommandBufferStatusScheduled;
            for(MTLCommandBufferHandler block in scheduled)block(self);
            for(TVDrawable *d in presents)if(![d publish])[self fail:@"present failed"];
        }
        state=failure?MTLCommandBufferStatusError:MTLCommandBufferStatusCompleted;
        for(MTLCommandBufferHandler block in handlers)block(self);
        scheduled=nil;handlers=nil;presents=nil;keep=nil;
    }
}
- (BOOL)close{
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,
        1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_HOST_READ_BIT},0,NULL,0,NULL);
    if(vkEndCommandBuffer(cb))[self fail:@"vkEndCommandBuffer"];
    return !failure;
}
// Synchronous: the GPU has finished when this returns.
- (BOOL)run{
    @synchronized(device){
        if(vkQueueSubmit(queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,
           .pCommandBuffers=&cb},NULL)) [self fail:@"vkQueueSubmit"];
        else if(vkQueueWaitIdle(queue))[self fail:@"vkQueueWaitIdle"];
    }
    return !failure;
}
- (void)waitUntilCompleted{@synchronized(self){if(!committed)[self fail:@"wait before commit"];}}
- (void)waitUntilScheduled{[self waitUntilCompleted];}
@end
@interface TVQueue:TVObject<MTLCommandQueue>
@end
@implementation TVQueue
- (id<MTLCommandBuffer>)commandBuffer{TVCommand *c=[TVCommand new];if(c)c->owner=self;return c;}
@end

@interface TVDevice:TVObject<MTLDevice>
@end
/* Both face properties are null_resettable: reading an untouched one returns a default
 * descriptor, never nil. Always plus Keep changes nothing, whatever the masks say. */
static BOOL stencilUsed(MTLStencilDescriptor *s){
    return s&&(s.stencilCompareFunction!=MTLCompareFunctionAlways||s.stencilFailureOperation!=MTLStencilOperationKeep||
        s.depthFailureOperation!=MTLStencilOperationKeep||s.depthStencilPassOperation!=MTLStencilOperationKeep);
}
@implementation TVDevice
- (NSString *)name{return @"TVK GeForce 320M";}
- (BOOL)isLowPower{return YES;}
- (BOOL)isHeadless{return NO;}
- (BOOL)isRemovable{return NO;}
- (BOOL)hasUnifiedMemory{return YES;}
- (NSUInteger)maxBufferLength{return 32*1024*1024;}
- (MTLSize)maxThreadsPerThreadgroup{return (MTLSize){0,0,0};}
- (BOOL)supportsTextureSampleCount:(NSUInteger)n{return n==1;}
- (BOOL)supportsFamily:(MTLGPUFamily)family{return NO;}
- (BOOL)supportsFeatureSet:(MTLFeatureSet)set{return NO;}
- (id<MTLCommandQueue>)newCommandQueue{return [TVQueue new];}
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)n{return n?[self newCommandQueue]:refuse(NULL,@"empty queue");}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    if(o!=MTLResourceStorageModeShared)return refuse(NULL,@"only default shared buffers");
    return buffer(n,NULL);
}
- (id<MTLBuffer>)newBufferWithBytes:(const void *)p length:(NSUInteger)n options:(MTLResourceOptions)o{
    if(!p||o!=MTLResourceStorageModeShared)return refuse(NULL,@"need bytes and default shared storage");
    return buffer(n,p);
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d{return texture(d);}
- (id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)d{return samplerState(d);}
- (id<MTLDepthStencilState>)newDepthStencilStateWithDescriptor:(MTLDepthStencilDescriptor *)d{
    if(!d||stencilUsed(d.frontFaceStencil)||stencilUsed(d.backFaceStencil))return refuse(NULL,@"only depth without stencil");
    TVDepth *z=[TVDepth new];z->compare=(VkCompareOp)d.depthCompareFunction;z->write=d.depthWriteEnabled;return z;
}
- (id<MTLLibrary>)newLibraryWithData:(dispatch_data_t)data error:(NSError **)error{
    if(!data||dispatch_data_get_size(data)>16*1024*1024)return refuse(error,@"missing or oversized AIR/metallib");
    const void *ptr=NULL;size_t n=0;
    __attribute__((objc_precise_lifetime)) dispatch_data_t map=dispatch_data_create_map(data,&ptr,&n);
    return map?openLibrary(ptr,n,error):refuse(error,@"dispatch_data_create_map");
}
- (id<MTLLibrary>)newLibraryWithURL:(NSURL *)url error:(NSError **)error{
    if(!url.isFileURL)return refuse(error,@"local file URL required");
    NSData *data=[NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:error];
    if(!data){NSLog(@"TVKMetal cannot read library");return nil;}
    return openLibrary(data.bytes,data.length,error);
}
- (id<MTLLibrary>)newLibraryWithFile:(NSString *)path error:(NSError **)error{
    return [self newLibraryWithURL:[NSURL fileURLWithPath:path] error:error];
}
- (id<MTLLibrary>)newLibraryWithSource:(NSString *)src options:(MTLCompileOptions *)opts error:(NSError **)error{
    return refuse(error,@"No Metal source compiler is installed. Supply AIR or metallib bytes.");
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)error{
    return renderState(d,error);
}
// Compute has never been verified on this GPU. Refuse rather than risk a hang.
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)function error:(NSError **)error{
    return refuse(error,@"compute is not supported");
}
- (void)newLibraryWithSource:(NSString *)src options:(MTLCompileOptions *)opts completionHandler:(MTLNewLibraryCompletionHandler)done{
    NSError *err=nil;[self newLibraryWithSource:src options:opts error:&err];if(done)done(nil,err);
}
- (void)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d completionHandler:(MTLNewLibraryCompletionHandler)done{
    if(done)done(nil,problem(NSStringFromSelector(_cmd)));
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d completionHandler:(MTLNewRenderPipelineStateCompletionHandler)done{
    NSError *err=nil;id p=renderState(d,&err);if(done)done(p,err);
}
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)f completionHandler:(MTLNewComputePipelineStateCompletionHandler)done{
    NSError *err=nil;id p=[self newComputePipelineStateWithFunction:f error:&err];if(done)done(p,err);
}
#define UNSUPPORTED_ASYNC(method,type,handler) \
- (void)method:(type)arg options:(MTLPipelineOption)opts completionHandler:(handler)done{ \
    if(done)done(nil,nil,problem(NSStringFromSelector(_cmd))); }
UNSUPPORTED_ASYNC(newRenderPipelineStateWithDescriptor,MTLRenderPipelineDescriptor *,MTLNewRenderPipelineStateWithReflectionCompletionHandler)
UNSUPPORTED_ASYNC(newRenderPipelineStateWithTileDescriptor,MTLTileRenderPipelineDescriptor *,MTLNewRenderPipelineStateWithReflectionCompletionHandler)
UNSUPPORTED_ASYNC(newComputePipelineStateWithFunction,id<MTLFunction>,MTLNewComputePipelineStateWithReflectionCompletionHandler)
UNSUPPORTED_ASYNC(newComputePipelineStateWithDescriptor,MTLComputePipelineDescriptor *,MTLNewComputePipelineStateWithReflectionCompletionHandler)
@end

id<MTLDevice> TVKMetalCreateDevice(void){
    static dispatch_once_t once;
    dispatch_once(&once,^{if(tvk_m2v_abi()==1&&start())device=[TVDevice new];});
    return device;
}

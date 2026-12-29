// SPDX-License-Identifier: MIT
// One trusted process, one bounded GPU queue. A command owns every resource
// referenced by recorded Vulkan commands until the fence has passed.
#import "TVKMetal.h"
#import <IOSurface/IOSurface.h>
#include "Desktop.h"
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
#include "tvk_constants.h"
static void (*directBindings)(VkCommandBuffer,const struct tvk_direct_list *);
#include "probe_check.h"
#pragma clang diagnostic ignored "-Wprotocol"
#pragma clang diagnostic ignored "-Wobjc-protocol-property-synthesis"

#define INSTANCE(X) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(CreateDevice) X(GetDeviceProcAddr) \
 X(GetPhysicalDeviceFormatProperties)
#ifdef TVK_WATCH
#define WATCHED(X) X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)
#else
#define WATCHED(X)
#endif
#define DEVICE(X) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(CreateFence) X(DestroyFence) X(WaitForFences) X(GetFenceStatus) X(CmdPipelineBarrier) \
 X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory) \
 X(GetBufferDeviceAddress) X(UnmapMemory) X(FreeMemory) X(DestroyBuffer) X(CreateImage) X(DestroyImage) \
 X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
 X(CreateSampler) X(DestroySampler) X(CmdCopyBuffer) X(CmdFillBuffer) X(CmdCopyImageToBuffer) X(CmdCopyBufferToImage) X(CmdCopyImage) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreateGraphicsPipelines) X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData) X(MergePipelineCaches) X(CreatePipelineLayout) \
 X(DestroyPipeline) X(DestroyPipelineLayout) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CmdBlitImage) X(GetImageSubresourceLayout) \
 X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) \
 X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdDraw) X(CmdDrawIndexed) X(CmdSetViewport) \
 X(CmdSetScissor) X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable) \
 X(CmdSetStencilOp) X(CmdSetStencilTestEnable) X(CmdSetStencilReference) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) \
 X(CmdSetDepthCompareOp) X(CmdSetPrimitiveTopology) X(CmdSetPrimitiveRestartEnable) X(CmdSetBlendConstants) WATCHED(X)
#define DECL(x) static PFN_vk##x vk##x;
DECL(CreateInstance) INSTANCE(DECL) DEVICE(DECL)
static VkPhysicalDeviceMemoryProperties memory;
static VkDevice gpu;
static VkPhysicalDevice physical;
static VkPhysicalDeviceLimits limits;
static VkQueue queue;
static VkPipelineCacheHeaderVersionOne cacheDevice;
static VkPipelineCache shaderCache; // one compile for shaders that several pipelines share
static id<MTLDevice> device;
#include "Flight.h"
static NSCondition *gate;
static TVFlights flights;
static uint64_t nextCaller,admitting;
static dispatch_queue_t submissions,completions;
static NSThread *callbackThread;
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
    // Optional private ABI. Older drivers keep the normal address fetches.
    if(!getenv("TVK_NO_FAST_CONSTANTS"))
        directBindings=(__typeof__(directBindings))dlsym(lib,"tvk_MetalDirectBindings1");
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
    physical=pd;limits=props.limits;
    cacheDevice.vendorID=props.vendorID;cacheDevice.deviceID=props.deviceID;
    memcpy(cacheDevice.pipelineCacheUUID,props.pipelineCacheUUID,VK_UUID_SIZE);
    INIT(props.vendorID==0x10de && props.deviceID==0x08a0 && props.apiVersion>=VK_API_VERSION_1_3)
    VkPhysicalDeviceVulkan13Features f13={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,.dynamicRendering=1,.pipelineCreationCacheControl=1};
    VkPhysicalDeviceVulkan12Features f12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&f13,.bufferDeviceAddress=1,.samplerMirrorClampToEdge=1};
    VkPhysicalDeviceVulkan11Features f11={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,.pNext=&f12,.shaderDrawParameters=1};
    INIT(!vkCreateDevice(pd,&(VkDeviceCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&f11,
      .pEnabledFeatures=&(VkPhysicalDeviceFeatures){.independentBlend=1,.samplerAnisotropy=1,.fillModeNonSolid=1,.shaderInt64=1,.shaderSampledImageArrayDynamicIndexing=1},
      .queueCreateInfoCount=1,.pQueueCreateInfos=&(VkDeviceQueueCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueCount=1,.pQueuePriorities=&(float){1}}},NULL,&gpu))
#define LOAD_DEVICE(x) INIT((vk##x=(PFN_vk##x)vkGetDeviceProcAddr(gpu,"vk" #x)))
    DEVICE(LOAD_DEVICE)
    vkGetDeviceQueue(gpu,0,0,&queue);
    if(vkCreatePipelineCache(gpu,&(VkPipelineCacheCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO},NULL,&shaderCache))
        shaderCache=VK_NULL_HANDLE; // slower, still correct
    gate=[NSCondition new];
    submissions=dispatch_queue_create("org.thea.TVKMetal.submit",DISPATCH_QUEUE_SERIAL);
    completions=dispatch_queue_create("org.thea.TVKMetal.complete",DISPATCH_QUEUE_SERIAL);
    return queue&&gate&&submissions&&completions;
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
// The device programs hold when another object stands in front of ours, such as a
// system plug-in. Not retained: it lives as long as the process.
static __unsafe_unretained id<MTLDevice> face;
void TVKMetalSetPublicDevice(id<MTLDevice> d){face=d;}
@interface TVObject:NSObject{NSMutableArray *_debugGroups;}
@property(copy) NSString *label;
- (void)unsupported:(NSString *)name;
@end
@implementation TVObject
- (id<MTLDevice>)device{return face?:device;}
- (void)unsupported:(NSString *)name{problem(name);}
- (void)pushDebugGroup:(NSString *)s{
    if(!s)return;
    if(!_debugGroups)_debugGroups=[NSMutableArray array];
    [_debugGroups addObject:[s copy]];
}
- (void)popDebugGroup{
    if(_debugGroups.count)[_debugGroups removeObjectAtIndex:_debugGroups.count-1];
    else problem(@"debug group underflow");
}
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
#include "Watch.inc"
static BOOL allocate(VkMemoryRequirements r,VkDeviceMemory *m,BOOL mapped,BOOL address,VkMemoryPropertyFlags prefer) {
    // Tiled images each require their own kind. Buffers need a coherent mapping.
    uint32_t type=0;
    VkMemoryPropertyFlags need=mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT:VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    for(uint32_t i=0;prefer&&i<memory.memoryTypeCount;i++)
        if((r.memoryTypeBits&(1u<<i))&&(memory.memoryTypes[i].propertyFlags&(need|prefer))==(need|prefer)){need|=prefer;break;}
    while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
          (memory.memoryTypes[type].propertyFlags&need)!=need))type++;
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    BOOL ok=type<memory.memoryTypeCount&&!vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext=address?&flags:NULL,.memoryTypeIndex=type,.allocationSize=r.size},NULL,m);
    if(ok)watchMemory(*m,r.size,!mapped?0:prefer?2:1);
    return ok;
}
#include "Heap.inc"
@interface TVBuffer:TVResource<MTLBuffer>{
@public VkBuffer buf; VkDeviceMemory mem; void *map; NSUInteger size; VkDeviceAddress addr;
}
@end
@implementation TVBuffer
- (NSUInteger)length{return size;}
- (void *)contents{return self.storageMode==MTLStorageModePrivate?NULL:map;}
- (MTLStorageMode)storageMode{return budget?budget->mode:MTLStorageModeShared;}
- (MTLCPUCacheMode)cpuCacheMode{return MTLCPUCacheModeDefaultCache;}
- (void)dealloc{
    if(map)vkUnmapMemory(gpu,mem);
    if(buf)vkDestroyBuffer(gpu,buf,NULL);
    if(mem){watchMemory(mem,0,0);vkFreeMemory(gpu,mem,NULL);}
}
@end
// A readback buffer only receives copies. That is the one use for which the
// driver offers cached system memory: the CPU reads the arena uncached.
static const VkBufferUsageFlags TVBufferUsage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|
       VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
static TVBuffer *allocateBuffer(NSUInteger n,const void *data,BOOL readback) {
    if(!n||n>32*1024*1024)return refuse(NULL,@"buffer length");
    TVBuffer *b=[TVBuffer new];
    b->size=n;
    if(vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=n,
       .usage=readback?VK_BUFFER_USAGE_TRANSFER_DST_BIT:
       TVBufferUsage},NULL,&b->buf))return refuse(NULL,@"vkCreateBuffer");
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(gpu,b->buf,&r);
    if(!allocate(r,&b->mem,YES,!readback,readback?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:0)||vkBindBufferMemory(gpu,b->buf,b->mem,0)||
       vkMapMemory(gpu,b->mem,0,VK_WHOLE_SIZE,0,&b->map))return refuse(NULL,@"shared arena allocation");
    if(!readback)b->addr=vkGetBufferDeviceAddress(gpu,&(VkBufferDeviceAddressInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b->buf});
    if(data)memcpy(b->map,data,n);
    return b;
}
static TVBuffer *buffer(NSUInteger n,const void *data){return allocateBuffer(n,data,NO);}

#include "Events.inc"
@interface TVQueue:TVObject<MTLCommandQueue>{
@public TVQuota quota; NSMutableArray *pending; BOOL draining;
}
@end
@interface TVCommand:TVObject<MTLCommandBuffer>{
@public VkCommandPool pool; VkCommandBuffer cb; VkDescriptorPool descriptors;
    VkDescriptorPool full[255]; unsigned nfull;
    NSMutableArray *keep,*handlers,*scheduled,*presents,*surfaces,*writes;
    BOOL encodingNow,committed,queued,borrowed;
    NSMutableArray *inlineData;
    TVBuffer *table; NSUInteger tableUsed; // room for shader fields that do not fit the push block
    CFTimeInterval submitting,started,stopped;
#ifdef TVK_WATCH
    double watchBorn,watchUp,watchRan,watchRead;
    MTLScissorRect watchCut; NSMutableArray *watchDraws; VkQueryPool watchPool; double watchSent,watchDone,watchCpu;
#endif
    NSError *failure;
    MTLCommandBufferStatus state;
    TVQueue *owner;
    VkFence fence;
    uint64_t ticket;
    BOOL delayedSchedule;
    BOOL finished,scheduledDone,stored; NSMutableArray *parts;
}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage;
- (void)commitRecording;
- (void)admitRecording;
- (BOOL)close;
- (BOOL)closeRecording:(VkCommandBuffer)recording;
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
// A single image is sampled, rendered and copied. Require all roles before
// exposing an sRGB format, including hardware linear filtering and blending.
static VkFormat sampledFormat(VkFormat f){
    VkFormatProperties props={0};
    vkGetPhysicalDeviceFormatProperties(physical,f,&props);
    VkFormatFeatureFlags need=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT|
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    // The chip draws to these but cannot blend them (see tvk_format.c).
    if(f==VK_FORMAT_R16_UNORM||f==VK_FORMAT_R16G16_UNORM||f==VK_FORMAT_R16G16B16A16_UNORM)
        need&=~VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    return (props.optimalTilingFeatures&need)==need?f:VK_FORMAT_UNDEFINED;
}
static VkFormat format(MTLPixelFormat f) {
    switch(f){
    case MTLPixelFormatRGBA8Unorm:return VK_FORMAT_R8G8B8A8_UNORM;
    case MTLPixelFormatBGRA8Unorm:return VK_FORMAT_B8G8R8A8_UNORM;
    case MTLPixelFormatBGRA8Unorm_sRGB:return sampledFormat(VK_FORMAT_B8G8R8A8_SRGB);
    case MTLPixelFormatRGBA8Unorm_sRGB:return sampledFormat(VK_FORMAT_R8G8B8A8_SRGB);
    case MTLPixelFormatA8Unorm: // read through a view that moves red to alpha
    case MTLPixelFormatR8Unorm:return sampledFormat(VK_FORMAT_R8_UNORM);
    case MTLPixelFormatRG8Unorm:return sampledFormat(VK_FORMAT_R8G8_UNORM);
    case MTLPixelFormatR16Unorm:return sampledFormat(VK_FORMAT_R16_UNORM);
    case MTLPixelFormatR16Float:return sampledFormat(VK_FORMAT_R16_SFLOAT);
    case MTLPixelFormatRG16Unorm:return sampledFormat(VK_FORMAT_R16G16_UNORM);
    case MTLPixelFormatRG16Float:return sampledFormat(VK_FORMAT_R16G16_SFLOAT);
    case MTLPixelFormatR32Float:return sampledFormat(VK_FORMAT_R32_SFLOAT);
    case MTLPixelFormatRGB10A2Unorm:return sampledFormat(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    case MTLPixelFormatBGR10A2Unorm:return sampledFormat(VK_FORMAT_A2R10G10B10_UNORM_PACK32);
    case MTLPixelFormatRG11B10Float:return sampledFormat(VK_FORMAT_B10G11R11_UFLOAT_PACK32);
    case MTLPixelFormatRGBA16Unorm:return sampledFormat(VK_FORMAT_R16G16B16A16_UNORM);
    case MTLPixelFormatRGBA16Float:return sampledFormat(VK_FORMAT_R16G16B16A16_SFLOAT);
    case MTLPixelFormatRGBA32Float:return sampledFormat(VK_FORMAT_R32G32B32A32_SFLOAT);
    case MTLPixelFormatStencil8:{
        VkFormatProperties p={0};
        vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_D24_UNORM_S8_UINT,&p);
        return (p.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)?
            VK_FORMAT_D24_UNORM_S8_UINT:VK_FORMAT_UNDEFINED;
    }
    case MTLPixelFormatDepth32Float:return VK_FORMAT_D32_SFLOAT;
    default:return VK_FORMAT_UNDEFINED;
    }
}
// Bytes per texel of what format() accepts.
static uint32_t texelBytes(MTLPixelFormat f){
    switch(f){
    case MTLPixelFormatStencil8:case MTLPixelFormatA8Unorm:case MTLPixelFormatR8Unorm:return 1;
    case MTLPixelFormatRG8Unorm:case MTLPixelFormatR16Unorm:case MTLPixelFormatR16Float:return 2;
    case MTLPixelFormatRGBA16Unorm:case MTLPixelFormatRGBA16Float:return 8;
    case MTLPixelFormatRGBA32Float:return 16;
    default:return 4;
    }
}
@interface TVTexture:TVResource<MTLTexture>{
@public VkImage image; VkImageView view; VkDeviceMemory mem; uint32_t w,h,texel;
    MTLPixelFormat pixel; VkImageAspectFlags aspect; MTLStorageMode storage; MTLTextureUsage usage;
    // A drawable's texture borrows the image of `base`, which owns it and outlives it.
    TVTexture *base;
    BOOL isView; MTLTextureType kind; uint32_t level,levels,slice,slices;
    id backing; // Strong bridge keeps the IOSurface alive through completion.
    uint32_t originalW,originalH,scale; // nonzero only for reduced planes
    uint32_t lockedSeed;
    BOOL direct;
    uint32_t plane; // of that surface
    uint32_t seed; BOOL seeded; // the surface's change count that `image` matches
    // For an image that owns itself: the recorded copy to the window picture, and that picture.
    TVCommand *copy; id into;
    BOOL timed;
}
@end
#include "Texture.inc"
// Only public commands register surfaces. Internal staging commands have no queue owner.
static BOOL trackSurface(TVCommand *c,TVTexture *t,BOOL write){
    if(!c->owner||!t->backing)return YES;
    while(t->base)t=t->base;
    if(!c->surfaces)c->surfaces=[NSMutableArray array];
    for(TVTexture *other in c->surfaces){
        if(other==t)continue;
        if(other->plane==t->plane&&IOSurfaceGetID((__bridge IOSurfaceRef)other->backing)==IOSurfaceGetID((__bridge IOSurfaceRef)t->backing)){
            [c fail:@"use views of one texture for an IOSurface within a command buffer"];
            return NO;
        }
    }
    if(![c->surfaces containsObject:t])[c->surfaces addObject:t];
    if(write){
        if(!c->writes)c->writes=[NSMutableArray array];
        if(![c->writes containsObject:t])[c->writes addObject:t];
    }
    return YES;
}
static BOOL transferAt(TVCommand *c,TVTexture *t,MTLOrigin o,MTLSize s,TVBuffer *b,NSUInteger offset,NSUInteger row,BOOL upload,NSUInteger l,NSUInteger a) {
    if(c->owner&&[t isKindOfClass:[TVTexture class]]&&t->scale){
        [c fail:@"buffer blit on reduced IOSurface"];return NO;
    }
    if(!region(t,o,s,l,a)||![b isKindOfClass:[TVBuffer class]]||offset%t->texel||row%t->texel||row<s.width*t->texel||
       row>UINT32_MAX||offset>b->size||row*(s.height-1)+t->texel*s.width>b->size-offset)return NO;
    if(!trackSurface(c,t,upload))return NO;
    VkBufferImageCopy copy={.bufferOffset=offset,.bufferRowLength=row/t->texel,.imageSubresource=plane(t,l,a),
        .imageOffset={o.x,o.y,0},.imageExtent={s.width,s.height,1}};
    [c->keep addObject:t];[c->keep addObject:b];
    barrier(c->cb);
    if(upload)vkCmdCopyBufferToImage(c->cb,b->buf,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
    else vkCmdCopyImageToBuffer(c->cb,t->image,VK_IMAGE_LAYOUT_GENERAL,b->buf,1,&copy);
    return YES;
}
static BOOL transfer(TVCommand *c,TVTexture *t,MTLOrigin o,MTLSize s,TVBuffer *b,NSUInteger offset,NSUInteger row,BOOL upload){
    return transferAt(c,t,o,s,b,offset,row,upload,0,0);
}
// The command retains every destination through tvFinish, even in borrowed
// mode. Slots refer to the texture by identity only. Dealloc drops its slot
// before ARC releases backing. No idle slot owns a surface.
typedef struct {
    const void *owner;
    void *address;
    size_t bytes;
    VkBuffer buffer;
    VkDeviceMemory memory;
    uint64_t used;
    BOOL busy;
} TVImport;
static TVImport imports[8];
static uint64_t importClock;
static void dropImport(TVImport *i){
    if(i->buffer)vkDestroyBuffer(gpu,i->buffer,NULL);
    if(i->memory)vkFreeMemory(gpu,i->memory,NULL);
    *i=(TVImport){0};
}
static void releaseImport(const void *owner,BOOL destroy){
    @synchronized([TVBuffer class]){
        for(unsigned n=0;n<8;n++)if(imports[n].owner==owner){
            if(destroy)dropImport(&imports[n]);
            else imports[n].busy=NO;
        }
    }
}
#ifdef TVK_WATCH
typedef struct {
    double allocation,fence,rows,locks;
    unsigned created,reused,fallback;
} TVReadCost;
static _Thread_local TVReadCost readCost;
// Output submissions and their waits run on the same thread. Aggregate
// once per segment so a slow log sink does not become a per-frame cost.
static void reportStores(double elapsed){
    static double since;
    static TVReadCost sum;
    static unsigned count;
    @synchronized([TVBuffer class]){
        double now=CACurrentMediaTime();
        sum.created+=readCost.created;sum.reused+=readCost.reused;sum.fallback+=readCost.fallback;
        sum.allocation+=readCost.allocation;sum.fence+=elapsed+readCost.fence;
        sum.rows+=readCost.rows;sum.locks+=readCost.locks;
        count++;
        if(!since||now-since>=5){
            double ms=1000.0/count;
            NSLog(@"TVKMetal stores %u segments new %u reused %u fallback %u ms each allocation %.3f submit-fence %.3f rows %.3f locks %.3f",
                count,sum.created,sum.reused,sum.fallback,ms*sum.allocation,ms*sum.fence,ms*sum.rows,ms*sum.locks);
            sum=(TVReadCost){0};count=0;since=now;
        }
    }
    readCost=(TVReadCost){0};
}
#define READ_TIME(field,action) do{double before=CACurrentMediaTime();action;readCost.field+=CACurrentMediaTime()-before;}while(0)
#define READ_COUNT(field) (++readCost.field)
#else
#define READ_TIME(field,action) do{action;}while(0)
#define READ_COUNT(field) ((void)0)
#endif
static VkBuffer importDestination(const void *owner,void *address,size_t bytes){
    @synchronized([TVBuffer class]){
        size_t total=0;
        TVImport *slot=NULL;
        for(unsigned n=0;n<8;n++){
            TVImport *i=&imports[n];
            if(i->owner==owner){
                if(i->busy)return NULL;
                if(i->address==address&&i->bytes==bytes){
                    i->used=++importClock;i->busy=YES;
                    READ_COUNT(reused);
                    return i->buffer;
                }
                dropImport(i);
            }
            if(!i->owner)slot=i;
            total+=i->bytes;
        }
        while(!slot||total+bytes>(32u<<20)){
            TVImport *old=NULL;
            for(unsigned n=0;n<8;n++){
                TVImport *i=&imports[n];
                if(i->owner&&!i->busy&&(!old||i->used<old->used))old=i;
            }
            if(!old)return NULL;
            total-=old->bytes;dropImport(old);slot=old;
        }
        VkExternalMemoryBufferCreateInfo external={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
            .handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
        if(vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext=&external,.size=bytes,.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT},NULL,&slot->buffer))return NULL;
        VkMemoryRequirements r;
        vkGetBufferMemoryRequirements(gpu,slot->buffer,&r);
        uint32_t type=0;
        VkMemoryPropertyFlags need=VK_MEMORY_PROPERTY_HOST_CACHED_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
              (memory.memoryTypes[type].propertyFlags&need)!=need))type++;
        VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=slot->buffer};
        VkImportMemoryHostPointerInfoEXT host={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
            .pNext=&dedicated,.handleType=external.handleTypes,.pHostPointer=address};
        if(type==memory.memoryTypeCount||r.size!=bytes||vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){
            .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&host,.memoryTypeIndex=type,.allocationSize=bytes},
            NULL,&slot->memory)||vkBindBufferMemory(gpu,slot->buffer,slot->memory,0)){
            dropImport(slot);return NULL;
        }
        slot->owner=owner;slot->address=address;slot->bytes=bytes;slot->busy=YES;slot->used=++importClock;
        READ_COUNT(created);
        return slot->buffer;
    }
}
// Acquire locks in surface ID order. Only one plane per surface can take
// this route. Other planes are staged after all write locks are released.
static void appendStores(TVCommand *c,VkCommandBuffer recording,NSArray *outputs){
    const char *off=getenv("TVK_NO_SURFACE_IMPORT");
    if(off&&!strcmp(off,"1"))return;
    uint64_t next=0;
    for(unsigned count=0;count<8;count++){
        TVTexture *t=nil;
        uint64_t best=UINT64_MAX;
        for(TVTexture *candidate in outputs){
            uint32_t key=IOSurfaceGetID((__bridge IOSurfaceRef)candidate->backing);
            if(key>=next&&key<best){t=candidate;best=key;}
        }
        if(!t)return;
        next=best+1;
        IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
        int err;
        READ_TIME(locks,err=IOSurfaceLock(s,0,NULL));
        if(err)continue;
        BOOL planar=IOSurfaceGetPlaneCount(s)>0;
        void *base=planar?IOSurfaceGetBaseAddressOfPlane(s,t->plane):IOSurfaceGetBaseAddress(s);
        size_t stride=planar?IOSurfaceGetBytesPerRowOfPlane(s,t->plane):IOSurfaceGetBytesPerRow(s);
        size_t offset=(uintptr_t)base-(uintptr_t)IOSurfaceGetBaseAddress(s),size=IOSurfaceGetAllocSize(s);
        size_t bytes=offset<size&&stride>=t->w*t->texel?tvImportSize((uintptr_t)base,stride,t->h,t->texel,size-offset):0;
        VkBuffer dst=NULL;
        if(bytes)READ_TIME(allocation,dst=importDestination((__bridge const void *)t,base,bytes));
        if(!dst){
            READ_TIME(locks,err=IOSurfaceUnlock(s,0,NULL));
            if(err){[c fail:@"IOSurface unlock before staging"];return;}
            continue;
        }
        t->direct=YES;t->seeded=NO;t->lockedSeed=IOSurfaceGetSeed(s);
        VkBufferImageCopy copy={.bufferRowLength=stride/t->texel,.imageSubresource=plane(t,0,0),.imageExtent={t->w,t->h,1}};
        barrier(recording);
        vkCmdCopyImageToBuffer(recording,t->image,VK_IMAGE_LAYOUT_GENERAL,dst,1,&copy);
    }
}
static BOOL surfacePixels(TVTexture *,void *,NSUInteger,MTLRegion,BOOL);
static void finishStores(TVCommand *c,NSArray *outputs){
    for(TVTexture *t in outputs)if(t->direct){
        IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
        int err;
        READ_TIME(locks,err=IOSurfaceUnlock(s,0,NULL));
        if(err)[c fail:@"IOSurface unlock after frame fence"];
        t->seed=IOSurfaceGetSeed(s);
        t->seeded=!c.error&&t->seed-t->lockedSeed<=1;
        releaseImport((__bridge const void *)t,NO);
    }
    for(TVTexture *t in outputs)@autoreleasepool{
        if(!c.error&&!t->direct&&!surfacePixels(t,NULL,0,MTLRegionMake2D(0,0,t->w,t->h),YES))
            [c fail:@"IOSurface readback failed"];
        t->direct=NO;
    }
}
static TVBuffer *spareReadback;
static int stageStrip(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload) {
    if(!ptr||!region(t,r.origin,r.size,level,slice)||row<t->texel*r.size.width||row>UINT32_MAX){problem(@"invalid 2D texture region");return 0;}
    NSUInteger pitch=r.size.width*t->texel;
    TVBuffer *b=nil;
    if(upload)b=allocateBuffer(pitch*r.size.height,NULL,NO);
    else READ_TIME(allocation,{
        @synchronized([TVBuffer class]){b=spareReadback;spareReadback=nil;}
        if(!b||b->size<pitch*r.size.height){
            b=nil;b=allocateBuffer(pitch*r.size.height,NULL,YES);
        }
    });
    if(!b)return -1;
    TVCommand *c=[TVCommand new];
    if(!c)return 0;
    if(upload&&t->scale)
        tvAverage(b->map,ptr,row,t->originalW,t->originalH,t->texel,t->scale,r.origin.y,r.size.height);
    else if(upload)tvRows(b->map,pitch,ptr,row,pitch,r.size.height);
    if(!transferAt(c,t,r.origin,r.size,b,0,pitch,upload,level,slice))return 0;
    if(upload)[c commit];else READ_TIME(fence,[c commit]);
    if(c->failure)return 0;
    if(!upload){
        READ_TIME(rows,tvRows(ptr,row,b->map,pitch,pitch,r.size.height));
        if(b->size<=(8u<<20))@synchronized([TVBuffer class]){spareReadback=b;}
    }
    return 1;
}
// Uploads go in strips of at most 1 MiB, smaller when even that does not fit. One
// 4 MiB block for a whole screen was not free after a few screenshots, although
// half of the chip's 31 MiB was (2026-12-29).
static BOOL stagePixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload) {
    NSUInteger pitch=r.size.width*t->texel,rows=r.size.height;
    if(upload&&pitch)rows=MAX(1,MIN(rows,(1u<<20)/pitch));
    if(!rows||r.size.depth>1)return stageStrip(t,ptr,row,r,level,slice,upload)==1;
    for(NSUInteger y=0;y<r.size.height;){
        MTLRegion part=r;
        part.origin.y+=y;part.size.height=MIN(rows,r.size.height-y);
        int done=0;
        @autoreleasepool{done=stageStrip(t,(char *)ptr+(ptr&&!t->scale?y*row:0),row,part,level,slice,upload);}
        if(done<0&&rows>16){rows/=2;continue;}
        if(done!=1)return NO;
        y+=part.size.height;
    }
    return YES;
}
// The surface is authoritative between submissions. Never hold a surface lock
// while invoking client callbacks. Only stored GPU destinations get written back.
static BOOL surfacePixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,BOOL write){
    IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
    IOSurfaceLockOptions options=write?0:kIOSurfaceLockReadOnly;
    int err;
    if(write&&!ptr){
        READ_COUNT(fallback);
        READ_TIME(locks,err=IOSurfaceLock(s,options,NULL));
    }else err=IOSurfaceLock(s,options,NULL);
    if(err)return NO;
    uint32_t inside=IOSurfaceGetSeed(s);
    // Nobody wrote since our copy matched: a desktop picture is not uploaded per frame.
    if(!ptr&&!write&&t->seeded&&t->seed==inside)return IOSurfaceUnlock(s,options,NULL)==0;
    BOOL planar=IOSurfaceGetPlaneCount(s)>0;
    size_t stride=planar?IOSurfaceGetBytesPerRowOfPlane(s,t->plane):IOSurfaceGetBytesPerRow(s);
    char *p=planar?IOSurfaceGetBaseAddressOfPlane(s,t->plane):IOSurfaceGetBaseAddress(s);
    size_t start=(uintptr_t)p-(uintptr_t)IOSurfaceGetBaseAddress(s),bytes=IOSurfaceGetAllocSize(s);
    BOOL ok=p&&start<bytes&&tvPackedLayout(t.width,t.height,t->texel,stride,bytes-start);
    if(ptr&&write){
        TVTexture *root=t;
        while(root->base)root=root->base;
        root->seeded=NO;
    }
    if(!ptr)t->seeded=NO;
    if(ok){
        if(!ptr)ok=stagePixels(t,p,stride,r,0,0,!write);
        else{
            p+=stride*r.origin.y+t->texel*r.origin.x;
            if(write)tvRows(p,stride,ptr,row,t->texel*r.size.width,r.size.height);
            else tvRows(ptr,row,p,stride,t->texel*r.size.width,r.size.height);
        }
    }
    if(write&&!ptr)READ_TIME(locks,err=IOSurfaceUnlock(s,options,NULL));
    else err=IOSurfaceUnlock(s,options,NULL);
    if(err||!ok)return NO;
    if(!ptr){
        // Our own write moves the count by one at most. More means somebody else wrote too.
        uint32_t after=IOSurfaceGetSeed(s);
        t->seeded=write?after-inside<=1:YES;
        t->seed=write?after:inside;
    }
    return YES;
}
static BOOL uploadSurfaces(NSArray *list){
    // Reclaim temporary transfers one surface at a time on the small arena.
    for(TVTexture *t in list)@autoreleasepool{
        if(!surfacePixels(t,NULL,0,MTLRegionMake2D(0,0,t->w,t->h),NO))return NO;
    }
    return YES;
}
static BOOL pixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload){
    if(!t->backing)return stagePixels(t,ptr,row,r,level,slice,upload);
    // CPU callers see the original plane, including regions beyond the GPU copy.
    BOOL valid=t->scale?!level&&!slice&&!r.origin.z&&r.size.depth==1&&
        span(r.origin.x,r.size.width,t->originalW)&&span(r.origin.y,r.size.height,t->originalH):
        region(t,r.origin,r.size,level,slice);
    if(!ptr||!valid||row<t->texel*r.size.width||row>UINT32_MAX||
       !surfacePixels(t,ptr,row,r,upload)){
        problem(@"invalid IOSurface region or access failure");return NO;
    }
    return YES;
}
static TVTexture *lend(TVTexture *b);
@implementation TVTexture
- (id<MTLTexture>)parentTexture{return isView?base:nil;}
- (NSUInteger)parentRelativeLevel{return isView?level-base->level:0;}
- (NSUInteger)parentRelativeSlice{return isView?slice-base->slice:0;}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f{
    return subview(self,f,kind,NSMakeRange(0,levels),NSMakeRange(0,slices),NO);
}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)type
        levels:(NSRange)m slices:(NSRange)a{
    return subview(self,f,type,m,a,NO);
}
// Layer probes distinguish real imports from identical staged pixels.
- (BOOL)hasSurfaceImport{
    @synchronized([TVBuffer class]){
        for(unsigned i=0;i<8;i++)if(imports[i].owner==(__bridge const void *)self)return YES;
        return NO;
    }
}
- (IOSurfaceRef)iosurface{return (__bridge IOSurfaceRef)backing;}
- (NSUInteger)iosurfacePlane{return plane;}
- (NSUInteger)width{return scale?originalW:w;}
- (NSUInteger)height{return scale?originalH:h;}
- (NSUInteger)depth{return 1;}
- (NSUInteger)mipmapLevelCount{return levels;}
- (NSUInteger)sampleCount{return 1;}
- (NSUInteger)arrayLength{return kind==MTLTextureType2DArray?slices:1;}
- (MTLTextureType)textureType{return kind;}
- (MTLPixelFormat)pixelFormat{return pixel;}
- (MTLTextureUsage)usage{return usage;}
- (MTLStorageMode)storageMode{return storage;}
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m{pixels(self,p,n,r,m,0,NO);}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m withBytes:(const void *)p bytesPerRow:(NSUInteger)n{pixels(self,(void *)p,n,r,m,0,YES);}
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)pitch
        fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s{
    pixels(self,p,n,r,m,s,NO);
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s withBytes:(const void *)p
        bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)pitch{
    pixels(self,(void *)p,n,r,m,s,YES);
}
- (void)dealloc{
    if(base){if(isView&&view)vkDestroyImageView(gpu,view,NULL);return;}
    double start=CACurrentMediaTime();
    if(backing)releaseImport((__bridge const void *)self,YES);
    copy=nil;
    if(view)vkDestroyImageView(gpu,view,NULL);
    if(image)vkDestroyImage(gpu,image,NULL);
    if(mem){watchMemory(mem,0,0);vkFreeMemory(gpu,mem,NULL);}
    if(timed){cost.release+=CACurrentMediaTime()-start;cost.released++;}
}
@end
static TVTexture *lend(TVTexture *b){
    TVTexture *t=[TVTexture new];
    t->base=b;t->backing=b->backing;t->image=b->image;t->view=b->view;t->mem=b->mem;t->w=b->w;t->h=b->h;t->texel=b->texel;
    t->scale=b->scale;t->originalW=b->originalW;t->originalH=b->originalH;t->plane=b->plane;
    t->kind=b->kind;t->level=b->level;t->levels=b->levels;t->slice=b->slice;t->slices=b->slices;
    t->pixel=b->pixel;t->aspect=b->aspect;t->storage=b->storage;t->usage=b->usage;
    return t;
}
// `timed` marks a drawable's image and counts the parts of making it.
static TVTexture *makeTexture(MTLTextureDescriptor *d,BOOL timed){
    VkImageCreateInfo ci;
    if(!imageInfo(d,&ci))
        return refuse(NULL,[NSString stringWithFormat:@"texture format %lu type %lu levels %lu layers %lu samples %lu depth %lu size %lux%lu usage %lu storage %lu",
            (unsigned long)d.pixelFormat,(unsigned long)d.textureType,(unsigned long)d.mipmapLevelCount,(unsigned long)d.arrayLength,
            (unsigned long)d.sampleCount,(unsigned long)d.depth,(unsigned long)d.width,(unsigned long)d.height,
            (unsigned long)d.usage,(unsigned long)d.storageMode]);
    TVTexture *t=[TVTexture new];
    t->w=d.width;t->h=d.height;t->texel=texelBytes(d.pixelFormat);t->pixel=d.pixelFormat;t->storage=d.storageMode;t->usage=d.usage;
    t->kind=d.textureType;t->levels=ci.mipLevels;t->slices=ci.arrayLayers;
    BOOL depth=ci.format==VK_FORMAT_D32_SFLOAT;
    double start=CACurrentMediaTime();
    t->aspect=ci.format==VK_FORMAT_D24_UNORM_S8_UINT?VK_IMAGE_ASPECT_STENCIL_BIT:depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
    if(vkCreateImage(gpu,&ci,NULL,&t->image))
        return refuse(NULL,@"vkCreateImage");
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(gpu,t->image,&r);
    VkImageSubresourceRange range={t->aspect,0,t->levels,0,t->slices};
    if(t->aspect==VK_IMAGE_ASPECT_STENCIL_BIT)range.aspectMask|=VK_IMAGE_ASPECT_DEPTH_BIT;
    double created=CACurrentMediaTime();
    BOOL allocated=allocate(r,&t->mem,NO,NO,0);
    double held=CACurrentMediaTime();
    if(!allocated||vkBindImageMemory(gpu,t->image,t->mem,0)||
       !createView(t,NO))return refuse(NULL,@"image allocation");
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

#include "HeapAllocation.inc"
#include "Cache.h"
@interface TVLibrary:TVObject<MTLLibrary>{
@public TVKLib *lib; Digest hash;
}
@end
@interface TVFunction:TVObject<MTLFunction>{
@public TVLibrary *library; NSUInteger index;
    NSMutableData *constants; NSArray *held; // TVKConstant rows, and what they point into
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
// The public API can set MTLFunctionConstantValues but not read it back, so whoever
// can read one hands the values over as rows: type, data, and name or index.
@implementation TVLibrary(Constants)
- (id<MTLFunction>)tvkFunctionWithName:(NSString *)name constants:(NSArray<NSDictionary *> *)rows{
    TVFunction *f=(TVFunction *)[self newFunctionWithName:name];
    if(!f||!rows.count)return f;
    // A dictionary copy still borrows mutable NSData. Freeze the exact bytes
    // before keeping C pointers for translation and the disk key.
    NSMutableArray *held=[NSMutableArray array];
    f->held=held;
    f->constants=[NSMutableData data];
    for(NSDictionary *row in rows){
        NSData *data=row[@"data"];NSString *key=row[@"name"];
        if(!data.length||data.length>64||!row[@"type"]||(!key&&!row[@"index"]))return refuse(NULL,@"invalid function constant");
        NSData *cname=key?[NSData dataWithBytes:key.UTF8String length:strlen(key.UTF8String)+1]:nil;
        data=[NSData dataWithBytes:data.bytes length:data.length];
        [held addObject:data];
        if(cname)[held addObject:cname];
        TVKConstant c={.name=cname.bytes,.bytes=data.bytes,.index=[row[@"index"] unsignedIntValue],
            .type=[row[@"type"] unsignedIntValue],.size=(uint32_t)data.length};
        [f->constants appendBytes:&c length:sizeof c];
    }
    return f;
}
@end
static TVLibrary *openLibrary(const void *data,size_t n,NSError **error){
    char why[1024]={0};
    TVKLib *lib=tvk_m2v_open(data,n,why);
    if(!lib)return refuse(error,[NSString stringWithUTF8String:why]);
    TVLibrary *l=[TVLibrary new];l->lib=lib;l->hash=digest(data,n);return l;
}
@interface TVDepth:TVObject<MTLDepthStencilState>{
@public VkCompareOp compare; BOOL write,stencil; VkStencilOpState faces[2];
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
    case MTLSamplerAddressModeMirrorClampToEdge:return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    case MTLSamplerAddressModeClampToZero:
    case MTLSamplerAddressModeClampToBorderColor:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:return VK_SAMPLER_ADDRESS_MODE_MAX_ENUM;
    }
}
#include "Sampler.h"
static TVSampler *samplerState(MTLSamplerDescriptor *d){
    VkSamplerCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=(VkFilter)d.magFilter,.minFilter=(VkFilter)d.minFilter,
        .addressModeU=mode(d.sAddressMode),.addressModeV=mode(d.tAddressMode),.addressModeW=mode(d.rAddressMode),.maxLod=0.25f};
    BOOL compare=d.compareFunction!=MTLCompareFunctionNever,pixel=!d.normalizedCoordinates;
    if(d.mipFilter>MTLSamplerMipFilterLinear||!(d.lodMinClamp>=0&&d.lodMaxClamp>=d.lodMinClamp)||
       !d.maxAnisotropy||d.maxAnisotropy>16||(pixel&&(d.mipFilter||d.maxAnisotropy>1)))
        return refuse(NULL,@"invalid sampler mip filter, LOD or anisotropy");
    ci.anisotropyEnable=d.maxAnisotropy>1;ci.maxAnisotropy=d.maxAnisotropy;
    if(d.mipFilter){
        ci.mipmapMode=d.mipFilter==MTLSamplerMipFilterLinear?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ci.minLod=d.lodMinClamp;ci.maxLod=d.lodMaxClamp;
    }else if(d.lodMaxClamp<ci.maxLod)ci.maxLod=d.lodMaxClamp;
    if(compare){ci.compareEnable=1;ci.compareOp=(VkCompareOp)d.compareFunction;}
    if(d.sAddressMode==MTLSamplerAddressModeClampToBorderColor||d.tAddressMode==MTLSamplerAddressModeClampToBorderColor||
       d.rAddressMode==MTLSamplerAddressModeClampToBorderColor)
        ci.borderColor=d.borderColor==MTLSamplerBorderColorOpaqueWhite?VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE:
            d.borderColor==MTLSamplerBorderColorOpaqueBlack?VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK:VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    // The translator normalizes pixel coordinates before sampling.
    #define EDGE(m) ((m)==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE||(m)==VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER)
    if(d.minFilter>MTLSamplerMinMagFilterLinear||d.magFilter>MTLSamplerMinMagFilterLinear||
       (pixel&&(compare||d.minFilter!=(MTLSamplerMinMagFilter)d.magFilter||!EDGE(ci.addressModeU)||!EDGE(ci.addressModeV)))||
       d.compareFunction>MTLCompareFunctionAlways||
       ci.addressModeU==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM||ci.addressModeV==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM||
       ci.addressModeW==VK_SAMPLER_ADDRESS_MODE_MAX_ENUM)return refuse(NULL,[NSString stringWithFormat:@"sampler min %lu mag %lu address %lu %lu %lu compare %lu normalized %d",
            (unsigned long)d.minFilter,(unsigned long)d.magFilter,(unsigned long)d.sAddressMode,(unsigned long)d.tAddressMode,
            (unsigned long)d.rAddressMode,(unsigned long)d.compareFunction,d.normalizedCoordinates]);
    #undef EDGE
    TVSampler *s=[TVSampler new];
    s->flags=samplerLevels(d.mipFilter,d.lodMinClamp,d.lodMaxClamp,d.maxAnisotropy)|
        (pixel?1:0)|(compare?(uint32_t)d.compareFunction<<16:0)|(d.minFilter<<1)|(d.magFilter<<2)|(d.sAddressMode<<5)|(d.tAddressMode<<8)|(d.rAddressMode<<11)|
        ((uint32_t)d.borderColor<<14);
    if(vkCreateSampler(gpu,&ci,NULL,&s->sampler))return refuse(NULL,@"vkCreateSampler");
    return s;
}

@interface TVPipeline:TVObject{
@public TVKPipe *pipe; const TVKOutput *out;
    VkPipelineLayout layout; VkPipeline pipeline; VkDescriptorSetLayout sets[2]; uint32_t count;
    BOOL fullImage[2];
    TVBuffer *constants[2]; // vertex, fragment
    VkSampler inner[16]; size_t ninner; // samplers written inside the shaders
    VkShaderModule vs,fs; VkFormat colors[8],depth; uint32_t colorCount,alphaMask; VkPipeline wire;
}
@end
#ifdef TVK_WATCH
static void watchScissor(TVCommand *c,MTLScissorRect s){c->watchCut=s;}
static void watchDraw(TVCommand *c,TVTexture *t,TVPipeline *p,NSUInteger n){
    if(!c->watchDraws)c->watchDraws=[NSMutableArray array];
    // Mark 0 before the first draw, then one after each: when all of it was finished on the chip.
    if(c->watchPool&&!c->watchDraws.count)vkCmdWriteTimestamp(c->cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,c->watchPool,0);
    [c->watchDraws addObject:[NSString stringWithFormat:@"%lux%lu cut %lu,%lu %lux%lu n%lu pipe %04x",(unsigned long)t->w,(unsigned long)t->h,
        (unsigned long)c->watchCut.x,(unsigned long)c->watchCut.y,(unsigned long)c->watchCut.width,(unsigned long)c->watchCut.height,
        (unsigned long)n,(unsigned)((uintptr_t)(__bridge void *)p>>4)&0xffff]];
}
static void watchMark(TVCommand *c){
    if(c->watchPool&&c->watchDraws.count<255)vkCmdWriteTimestamp(c->cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,c->watchPool,(uint32_t)c->watchDraws.count);
}
static void watchList(TVCommand *c){
    static unsigned seen;
    if(seen++%8>1)return;
    NSUInteger count=c->watchDraws.count;
    uint64_t t[255]={0};
    uint32_t q=count?(uint32_t)MIN(count+1,255):0;
    VkResult got=c->watchPool&&q?vkGetQueryPoolResults(gpu,c->watchPool,0,q,sizeof t,t,8,VK_QUERY_RESULT_64_BIT):VK_NOT_READY;
    NSLog(@"TVKMetal frame %u: %lu draws, submit call %.1f ms, wait %.1f ms, processor time in both %.1f ms, chip times %d, first to last draw %.2f ms",
        seen,(unsigned long)count,1e3*(c->watchSent-c->watchUp),1e3*(c->watchDone-c->watchSent),1e3*c->watchCpu,got,q?(t[q-1]-t[0])/1e6:0);
    // The slowest steps, as a share of the whole: the chip's clock unit is not trusted.
    if(got||q<2)return;
    double all=t[q-1]-t[0];
    NSMutableArray *order=[NSMutableArray array];
    for(uint32_t k=0;k+1<q;k++)[order addObject:@[@(t[k+1]-t[k]),@(k)]];
    [order sortUsingComparator:^(NSArray *a,NSArray *b){return [b[0] compare:a[0]];}];
    for(NSUInteger k=0;k<order.count&&k<14;k++){
        NSUInteger at=[order[k][1] unsignedIntegerValue];
        NSLog(@"TVKMetal frame %u: %.1f%% step %lu: %@",seen,100*[order[k][0] doubleValue]/all,(unsigned long)at,c->watchDraws[at]);
    }
    NSLog(@"TVKMetal frame %u: last step %@",seen,c->watchDraws.lastObject);
}
#else
#define watchScissor(c,s) ((void)0)
#define watchDraw(c,t,p,n) ((void)0)
#define watchMark(c) ((void)0)
#endif
@implementation TVPipeline
- (void)dealloc{
    for(size_t k=0;k<ninner;k++)if(inner[k])vkDestroySampler(gpu,inner[k],NULL);
    if(wire)vkDestroyPipeline(gpu,wire,NULL);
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
    for(int f=0;f<2;f++){
        TVKStage stage=f?o->fragment:o->vertex;
        p->fullImage[f]=tvNeedsFullImage(stage.words,stage.bytes);
        size_t n=0;const void *data=tvk_m2v_constant_data(p->pipe,f?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT,&n);
        if(!data)continue;
        p->constants[f]=buffer(n,data);
        if(!p->constants[f]||!p->constants[f]->addr)return NO;
    }
    size_t ns=0;const TVKSamplerDesc *list=tvk_m2v_samplers(p->pipe,&ns);
    if(ns>15)return NO;
    for(size_t k=0;k<ns;k++){
        TVKSamplerDesc d=list[k];
        VkSamplerCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=(VkFilter)d.mag,.minFilter=(VkFilter)d.min,
            .mipmapMode=(VkSamplerMipmapMode)d.mip,.addressModeU=(VkSamplerAddressMode)d.u,.addressModeV=(VkSamplerAddressMode)d.v,
            .addressModeW=(VkSamplerAddressMode)d.w,.borderColor=(VkBorderColor)d.border,.minLod=d.low,.maxLod=d.high,
            .compareEnable=d.compare!=UINT32_MAX,.compareOp=d.compare!=UINT32_MAX?(VkCompareOp)d.compare:VK_COMPARE_OP_NEVER};
        if(vkCreateSampler(gpu,&ci,NULL,&p->inner[k]))return NO;
        p->ninner=k+1;
    }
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
#include "Blend.inc"
#include "PipelineCache.inc"
static TVRenderState *renderState(MTLRenderPipelineDescriptor *d,NSError **error){
    TVFunction *v=(TVFunction *)d.vertexFunction,*f=(TVFunction *)d.fragmentFunction;
    MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[0];
    if(![v isKindOfClass:[TVFunction class]]||![f isKindOfClass:[TVFunction class]]||v.functionType!=MTLFunctionTypeVertex||
       f.functionType!=MTLFunctionTypeFragment||
       (d.depthAttachmentPixelFormat&&d.depthAttachmentPixelFormat!=MTLPixelFormatDepth32Float)||
       (d.stencilAttachmentPixelFormat&&(d.depthAttachmentPixelFormat||d.stencilAttachmentPixelFormat!=MTLPixelFormatStencil8||!format(d.stencilAttachmentPixelFormat)))||
       d.rasterSampleCount!=1||!d.rasterizationEnabled||d.alphaToCoverageEnabled||d.alphaToOneEnabled)
        return refuse(error,[NSString stringWithFormat:@"need vertex and fragment functions, supported colors, optional D32 or S8, one sample; got color %lu depth %lu stencil %lu samples %lu raster %d v %@ f %@",(unsigned long)a.pixelFormat,(unsigned long)d.depthAttachmentPixelFormat,(unsigned long)d.stencilAttachmentPixelFormat,(unsigned long)d.rasterSampleCount,d.rasterizationEnabled,v,f]);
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
    uint32_t formats[8];
    for(unsigned i=0;i<8;i++)formats[i]=d.colorAttachments[i].pixelFormat;
    double begun=CACurrentMediaTime();
    p->pipe=tvk_m2v_render_targets(v->library->lib,v->index,v->constants.bytes,v->constants.length/sizeof(TVKConstant),
        f->library->lib,f->index,f->constants.bytes,f->constants.length/sizeof(TVKConstant),&r,formats,why);
    if(!p->pipe)return refuse(error,[NSString stringWithUTF8String:why]);
    double translated=CACurrentMediaTime();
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
    VkPipelineColorBlendAttachmentState blends[8]={0};
    if(!colorStates(p,d,blends))return refuse(error,@"unsupported color attachment or blend state");
    p->depth=format(d.depthAttachmentPixelFormat?:d.stencilAttachmentPixelFormat);
    VkDynamicState dyn[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_CULL_MODE,VK_DYNAMIC_STATE_FRONT_FACE,
       VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,VK_DYNAMIC_STATE_STENCIL_OP,VK_DYNAMIC_STATE_STENCIL_REFERENCE,
       VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
       VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
       VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkGraphicsPipelineCreateInfo ci={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.layout=p->layout,
      .pNext=&(VkPipelineRenderingCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,.colorAttachmentCount=p->colorCount,
        .pColorAttachmentFormats=p->colors,.depthAttachmentFormat=format(d.depthAttachmentPixelFormat),
        .stencilAttachmentFormat=format(d.stencilAttachmentPixelFormat)},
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
        .attachmentCount=p->colorCount,.pAttachments=blends},
      .pDynamicState=&(VkPipelineDynamicStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=sizeof(dyn)/sizeof(*dyn),.pDynamicStates=dyn}};
    Digest key={0};
    int dir=pipelineKey(&key,v,f,&r,p->depth,formats,blends);
#ifdef TVK_WATCH
    NSLog(@"TVKMetal made pipe %04x: %@ / %@, label %@",(unsigned)((uintptr_t)(__bridge void *)p>>4)&0xffff,d.vertexFunction.name,d.fragmentFunction.name,d.label);
#endif
    VkResult pipeResult=VK_SUCCESS;const char *pipeStep=NULL;
    if(!compilePair(dir,key,ci,p,&pipeResult,&pipeStep))return refuse(error,[NSString stringWithFormat:
        @"graphics or wireframe pipeline: %s failed with VkResult %d",pipeStep?pipeStep:"pipeline",(int)pipeResult]);
    double done=CACurrentMediaTime();
    if(done-begun>0.2)NSLog(@"TVKMetal slow pipeline: translate %.0f ms, compile %.0f ms",(translated-begun)*1e3,(done-translated)*1e3);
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
    VALIDATE(data&&n&&n<=4096);TVBuffer *b=buffer(n,data);VALIDATE(b);[cmd->inlineData addObject:b];[self set##prefix##Buffer:b offset:0 atIndex:i];} \
- (void)set##prefix##Texture:(id<MTLTexture>)t atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!t||[(id)t isKindOfClass:[TVTexture class]]));if(t)[cmd->keep addObject:t];slot.tex[i]=(TVTexture *)t;} \
- (void)set##prefix##SamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!s||[(id)s isKindOfClass:[TVSampler class]]));if(s)[cmd->keep addObject:s];slot.samp[i]=(TVSampler *)s;} \
- (void)set##prefix##Buffers:(const id<MTLBuffer> [])b offsets:(const NSUInteger [])o withRange:(NSRange)r{ \
    VALIDATE(RANGE(r)&&(!r.length||(b&&o)));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##Buffer:b[k] offset:o[k] atIndex:r.location+k];} \
- (void)set##prefix##Textures:(const id<MTLTexture> [])t withRange:(NSRange)r{ \
    VALIDATE(RANGE(r)&&(!r.length||(t)));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##Texture:t[k] atIndex:r.location+k];} \
- (void)set##prefix##SamplerStates:(const id<MTLSamplerState> [])s withRange:(NSRange)r{ \
    VALIDATE(RANGE(r)&&(!r.length||(s)));for(NSUInteger k=0;k<r.length;k++)[self set##prefix##SamplerState:s[k] atIndex:r.location+k];}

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
// 64 zero bytes and a fence word after them, for reads a shader finds out of range.
// `none` stands for a buffer slot nobody filled: a separate block, so a stray
// store there cannot spoil the zeros.
static TVBuffer *zeros,*none;
static BOOL blanks(void){
    static dispatch_once_t once;
    dispatch_once(&once,^{
        zeros=buffer(4096,NULL);none=buffer(4096,NULL);
        if(zeros)memset(zeros->map,0,4096);
        if(none)memset(none->map,0,4096);
    });
    return zeros&&none&&zeros->addr&&none->addr;
}
#define LACKS(...) do{[c fail:[NSString stringWithFormat:__VA_ARGS__]];return NO;}while(0)
static BOOL bindResources(TVEncoder *e,VkImage *targets,TVTexture *depthTarget){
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
    // Each stage may have a table for what does not fit the push block. It is written
    // once per draw and never reused inside a command buffer, as the chip reads it later.
    struct tvk_direct_list direct[2]={0};
    uint32_t tablePush[2]={0};
    char *tables[2]={0};uint64_t tableAddress[2]={0};uint32_t tableSize[2]={0};
    for(size_t k=0;k<o->npush;k++){
        TVKPush a=o->push[k];
        if(a.kind!=TVK_TABLE)continue;
        unsigned f=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT;
        tablePush[f]=a.offset;
        NSUInteger need=(a.minimum+15)&~15u;
        if(!c->table||c->tableUsed+need>c->table->size){
            c->table=buffer(need>65536?need:65536,NULL);c->tableUsed=0;
            if(!c->table||!c->table->addr)LACKS(@"no room for a shader table of %u bytes",a.minimum);
            [(c->inlineData?:c->keep) addObject:c->table];
        }
        tables[f]=(char *)c->table->map+c->tableUsed;tableAddress[f]=c->table->addr+c->tableUsed;
        tableSize[f]=need;c->tableUsed+=need;
        memset(tables[f],0,need);
    }
    VkDescriptorImageInfo images[15]={0},samplers[16]={0};
    unsigned images_n[2]={0},samplers_n[2]={0};
    for(size_t k=0;k<o->npush;k++){
        TVKPush a=o->push[k];
        Slots *s=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT?&e->fragment:&e->vertex;
        uint32_t i=a.index;
        unsigned f=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT;
        BOOL far=(a.offset&TVK_IN_TABLE)!=0;
        uint32_t at=a.offset&~TVK_IN_TABLE,room=far?tableSize[f]:128;
        if(i>=31||at>=room||a.size>room-at)LACKS(@"shader field %u at %u",a.kind,at);
        TVBuffer *b=s->buf[i];TVTexture *t=s->tex[i];TVSampler *sm=s->samp[i];
        uint64_t value=0;
        switch(a.kind){
        case TVK_ZERO:case TVK_LEVEL_BASE:continue;
        case TVK_ADDRESS:
            if(!b){
                if(!blanks()||a.minimum>4096)LACKS(@"no buffer in slot %u, shader reads %u bytes",i,a.minimum);
                value=none->addr-UINT64_C(0x80000000);break;
            }
            if(!b->addr||(a.alignment&&(b->addr+s->offset[i])%a.alignment)||a.minimum>b->size-s->offset[i])
                LACKS(@"buffer slot %u: size %lu offset %lu, shader needs %u bytes aligned to %u",i,(unsigned long)b->size,
                    (unsigned long)s->offset[i],a.minimum,a.alignment);
            // metal2vulkan adds its guest-address bias during physical loads.
            value=b->addr+s->offset[i]-UINT64_C(0x80000000);break;
        case TVK_BUILTIN_SAMPLER:
            value=samplerSlot(samplers_n[f]++,f);
            if(i>=p->ninner||value>=16||samplers[value].sampler)LACKS(@"built-in sampler %u",i);
            samplers[value].sampler=p->inner[i];break;
        case TVK_TABLE:value=tableAddress[f];break;
        case TVK_CONSTANTS:
            if(!p->constants[f])LACKS(@"no constant data");
            value=p->constants[f]->addr;break;
        case TVK_ZEROS:if(!blanks())LACKS(@"no zero block");value=zeros->addr;break;
        case TVK_BOUNDS:if(!b)break;value=s->offset[i]|((uint64_t)b->size<<32);break;
        case TVK_OFFSET:if(!b)LACKS(@"no buffer in slot %u",i);value=s->offset[i]%256;break;
        case TVK_LEVELS:value=t?t->levels:0;break;
        case TVK_SIZE:value=t?t.width|(t.height<<16):0;break;
        case TVK_TEXTURE:{
            unsigned slot=imageSlot(images_n[f]++,f);
            if(!t)LACKS(@"no texture in slot %u of stage %u",i,a.stages);
            if(t->scale&&p->fullImage[f])LACKS(@"reduced IOSurface slot %u in stage with texel read or image size query",i);
            if(slot>=15||images[slot].imageView||!trackSurface(c,t,NO))LACKS(@"texture slot %u",i);
            // Color targets may be read back mid-pass: the caller orders that with memoryBarrier.
            if(depthTarget&&t->image==depthTarget->image){
                [c fail:@"cannot sample the active depth attachment or its view"];return NO;
            }
            images[slot]=(VkDescriptorImageInfo){NULL,t->view,VK_IMAGE_LAYOUT_GENERAL};
            // Identity swizzle codes R/G/B=4, A=6 in the translated resource ID.
            value=((uint64_t)((t->pixel<<16)|0xd24)<<32)|slot;
            break;}
        case TVK_SAMPLER:{
            if(!sm)LACKS(@"no sampler in slot %u of stage %u",i,a.stages);
            unsigned slot=samplerSlot(samplers_n[f]++,f);
            if(slot>=16||samplers[slot].sampler)LACKS(@"sampler heap full");
            samplers[slot].sampler=sm->sampler;
            value=((uint64_t)sm->flags<<32)|slot;break;
        }
        default:return NO;
        }
        if(a.size>8)return NO;
        if(directBindings&&a.size==8&&direct[f].count<TVK_DIRECT_MAX&&
           (a.kind==TVK_ADDRESS||a.kind==TVK_CONSTANTS||a.kind==TVK_ZEROS||a.kind==TVK_TABLE)){
            uint32_t bias=a.kind==TVK_ADDRESS?0x80000000u:0;
            NSUInteger length=a.kind==TVK_TABLE?tableSize[f]:
                a.kind==TVK_CONSTANTS?p->constants[f]->size:a.kind==TVK_ZEROS?zeros->size:
                b?b->size-s->offset[i]:4096;
            direct[f].items[direct[f].count++]=(struct tvk_direct){
                far?tablePush[f]:at,far?at:TVK_DIRECT_PUSH,bias,
                length>65536?65536:(uint32_t)length,value+bias};
        }
        memcpy((far?tables[f]:(char *)bytes)+at,&value,a.size);
    }
    // No partially-bound descriptor arrays on Tesla.
    VkDescriptorImageInfo someImage={0},someSampler={0};
    for(unsigned i=0;i<15;i++)if(images[i].imageView)someImage=images[i];
    for(unsigned i=0;i<16;i++)if(samplers[i].sampler)someSampler=samplers[i];
    for(unsigned i=0;i<15;i++)if(!images[i].imageView)images[i]=someImage;
    for(unsigned i=0;i<16;i++)if(!samplers[i].sampler)samplers[i]=someSampler;
    for(size_t k=0;k<o->nbinding;k++){
        TVKBinding a=o->bindings[k];
        VkWriteDescriptorSet w={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[a.set],
            .dstBinding=a.binding,.descriptorCount=a.count,.descriptorType=a.type};
        VkDescriptorBufferInfo info;
        if(a.type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE&&someImage.imageView&&a.count==15)w.pImageInfo=images;
        else if(a.type==VK_DESCRIPTOR_TYPE_SAMPLER&&someSampler.sampler&&a.count==16)w.pImageInfo=samplers;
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
    if(directBindings)directBindings(c->cb,direct);
    return YES;
}
@interface TVRender:TVEncoder<MTLRenderCommandEncoder>{
@public TVTexture *target,*z; VkImage targets[8]; VkFormat formats[8]; uint32_t alphaMask;
    unsigned unresolved; BOOL lines;
}
@end
@implementation TVRender
// Render passes begin behind the same full barrier as transfers.
- (void)updateFence:(id<MTLFence>)f afterStages:(MTLRenderStages)s{
    VALIDATE([(id)f isKindOfClass:[TVFence class]]&&s&&!(s&~(MTLRenderStageVertex|MTLRenderStageFragment)));
}
- (void)waitForFence:(id<MTLFence>)f beforeStages:(MTLRenderStages)s{
    [self updateFence:f afterStages:s];
}
// Our driver waits for all earlier drawing at any barrier, also inside a pass.
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b{
    VALIDATE(scope&&!(scope&~(MTLBarrierScopeBuffers|MTLBarrierScopeTextures|MTLBarrierScopeRenderTargets))&&a&&b);
    barrier(cmd->cb);
}
- (void)memoryBarrierWithResources:(const id<MTLResource> *)r count:(NSUInteger)n afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b{
    VALIDATE(r&&n&&a&&b);
    barrier(cmd->cb);
}
SLOTS(Vertex,vertex)
SLOTS(Fragment,fragment)
- (void)endEncoding{
    if(unresolved)[cmd fail:@"missing deferred store action"];
    if(!ended&&!cmd->committed)vkCmdEndRendering(cmd->cb);
    [super endEncoding];
}
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p{
    VALIDATE([(id)p isKindOfClass:[TVRenderState class]]);
    ps=(TVPipeline *)p;
    VALIDATE(ps->alphaMask==alphaMask&&!memcmp(ps->colors,formats,sizeof(formats))&&ps->depth==(z?format(z->pixel):VK_FORMAT_UNDEFINED));
    [cmd->keep addObject:p];vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,lines?ps->wire:ps->pipeline);
}
- (void)setTriangleFillMode:(MTLTriangleFillMode)m{
    VALIDATE(m<=MTLTriangleFillModeLines);
    lines=m==MTLTriangleFillModeLines;
    if(ps)vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,lines?ps->wire:ps->pipeline);
}
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i{
    VALIDATE(i<8&&(unresolved&(1u<<i))&&a<=MTLStoreActionStore);
    unresolved&=~(1u<<i);
}
- (void)setDepthStoreAction:(MTLStoreAction)a{
    VALIDATE((unresolved&256)&&a<=MTLStoreActionStore);
    unresolved&=~256u;
}
#include "Stencil.inc"
- (void)setViewport:(MTLViewport)v{
    VALIDATE(tvViewport(v.originX,v.originY,v.width,v.height,v.znear,v.zfar,
        limits.viewportBoundsRange[0],limits.viewportBoundsRange[1],
        limits.maxViewportDimensions[0],limits.maxViewportDimensions[1]));
    vkCmdSetViewport(cmd->cb,0,1,&(VkViewport){v.originX,v.originY+v.height,v.width,-v.height,v.znear,v.zfar});
}
- (void)setScissorRect:(MTLScissorRect)s{
    VALIDATE(s.x<=target->w&&s.y<=target->h&&s.width<=target->w-s.x&&s.height<=target->h-s.y);
    vkCmdSetScissor(cmd->cb,0,1,&(VkRect2D){{s.x,s.y},{s.width,s.height}});
    watchScissor(cmd,s);
}
- (void)setViewports:(const MTLViewport *)v count:(NSUInteger)n{
    VALIDATE(n==1&&v);[self setViewport:v[0]];
}
- (void)setScissorRects:(const MTLScissorRect *)s count:(NSUInteger)n{
    VALIDATE(n==1&&s);[self setScissorRect:s[0]];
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
    watchDraw(cmd,target,ps,n);
    vkCmdSetPrimitiveTopology(cmd->cb,type==MTLPrimitiveTypeTriangle?VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    vkCmdSetPrimitiveRestartEnable(cmd->cb,ib&&type==MTLPrimitiveTypeTriangleStrip);
    for(size_t k=0;k<ps->out->nvb;k++){
        TVKVertexBinding a=ps->out->vb[k];
        TVBuffer *b=vertex.buf[a.buffer];
        VkDeviceSize at=vertex.offset[a.buffer];
        VALIDATE(b&&at<b->size);
        vkCmdBindVertexBuffers(cmd->cb,a.binding,1,&b->buf,&at);
    }
    VALIDATE(bindResources(self,targets,z));
    if(ib){
        NSUInteger stride=it==MTLIndexTypeUInt16?2:4;
        VALIDATE([ib isKindOfClass:[TVBuffer class]]&&it<=MTLIndexTypeUInt32&&off%stride==0&&off<ib->size&&n<=(ib->size-off)/stride);
        [cmd->keep addObject:ib];
        vkCmdBindIndexBuffer(cmd->cb,ib->buf,off,stride==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd->cb,n,instances,0,base,initial);
    }else vkCmdDraw(cmd->cb,n,instances,first,initial);
    watchMark(cmd);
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
// Every transfer already has an all-commands barrier on this single channel.
- (void)updateFence:(id<MTLFence>)f{VALIDATE([(id)f isKindOfClass:[TVFence class]]);}
- (void)waitForFence:(id<MTLFence>)f{VALIDATE([(id)f isKindOfClass:[TVFence class]]);}
// Shared buffers are coherent. The command's host barrier and completion
// readback cover CPU access, including textures staged via IOSurface.
- (void)synchronizeResource:(id<MTLResource>)r{
    VALIDATE([(id)r isKindOfClass:[TVResource class]]);
}
- (void)synchronizeTexture:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l{
    VALIDATE([(id)t isKindOfClass:[TVTexture class]]&&s<((TVTexture *)t)->slices&&l<t.mipmapLevelCount);
}
- (void)generateMipmapsForTexture:(id<MTLTexture>)t{
    TVTexture *a=(TVTexture *)t;
    VALIDATE([a isKindOfClass:[TVTexture class]]);
    if(a->levels==1)return;
    VALIDATE(a->aspect==VK_IMAGE_ASPECT_COLOR_BIT&&!a->backing);
    [cmd->keep addObject:a];
    for(unsigned l=1;l<a->levels;l++){
        barrier(cmd->cb);
        VkImageBlit b={.srcSubresource=plane(a,l-1,0),.dstSubresource=plane(a,l,0),
            .srcOffsets={{0,0,0},{mipExtent(a->w,l-1),mipExtent(a->h,l-1),1}},
            .dstOffsets={{0,0,0},{mipExtent(a->w,l),mipExtent(a->h,l),1}}};
        b.srcSubresource.layerCount=b.dstSubresource.layerCount=a->slices;
        vkCmdBlitImage(cmd->cb,a->image,VK_IMAGE_LAYOUT_GENERAL,a->image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);
    }
}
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
    if(([a isKindOfClass:[TVTexture class]]&&a->scale)||([b isKindOfClass:[TVTexture class]]&&b->scale)){
        [cmd fail:@"texture blit on reduced IOSurface"];return;
    }
    VALIDATE(region(a,o,n,sl,ss)&&region(b,d,n,dl,ds)&&a->pixel==b->pixel&&
             a->image!=b->image&&trackSurface(cmd,a,NO)&&trackSurface(cmd,b,YES));
    [cmd->keep addObject:a];[cmd->keep addObject:b];barrier(cmd->cb);
    vkCmdCopyImage(cmd->cb,a->image,VK_IMAGE_LAYOUT_GENERAL,b->image,VK_IMAGE_LAYOUT_GENERAL,1,&(VkImageCopy){
        .srcSubresource=plane(a,sl,ss),.dstSubresource=plane(b,dl,ds),
        .srcOffset={o.x,o.y,0},.dstOffset={d.x,d.y,0},.extent={n.width,n.height,1}});
}
- (void)copyFromTexture:(id<MTLTexture>)a sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
        toTexture:(id<MTLTexture>)b destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
        sliceCount:(NSUInteger)slices levelCount:(NSUInteger)levels{
    TVTexture *src=(TVTexture *)a,*dst=(TVTexture *)b;
    VALIDATE([src isKindOfClass:[TVTexture class]]&&[dst isKindOfClass:[TVTexture class]]&&
        span(ss,slices,src->slices)&&span(ds,slices,dst->slices)&&
        span(sl,levels,src->levels)&&span(dl,levels,dst->levels));
    for(unsigned l=0;l<levels;l++)for(unsigned i=0;i<slices;i++){
        MTLSize n=MTLSizeMake(mipExtent(src->w,sl+l),mipExtent(src->h,sl+l),1);
        [self copyFromTexture:a sourceSlice:ss+i sourceLevel:sl+l sourceOrigin:(MTLOrigin){0}
            sourceSize:n toTexture:b destinationSlice:ds+i destinationLevel:dl+l destinationOrigin:(MTLOrigin){0}];
        if(cmd->failure)return;
    }
}
- (void)copyFromTexture:(id<MTLTexture>)a toTexture:(id<MTLTexture>)b{
    VALIDATE([(id)a isKindOfClass:[TVTexture class]]);
    [self copyFromTexture:a sourceSlice:0 sourceLevel:0 toTexture:b destinationSlice:0 destinationLevel:0
        sliceCount:((TVTexture *)a)->slices levelCount:a.mipmapLevelCount];

}
- (void)copyFromBuffer:(id<MTLBuffer>)b sourceOffset:(NSUInteger)off sourceBytesPerRow:(NSUInteger)row sourceBytesPerImage:(NSUInteger)pitch
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)t destinationSlice:(NSUInteger)s destinationLevel:(NSUInteger)l destinationOrigin:(MTLOrigin)o{
    VALIDATE(transferAt(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,YES,l,s));
}
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o sourceSize:(MTLSize)n
     toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)pitch{
    VALIDATE(transferAt(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,NO,l,s));
}
- (void)copyFromBuffer:(id<MTLBuffer>)b sourceOffset:(NSUInteger)off sourceBytesPerRow:(NSUInteger)row
        sourceBytesPerImage:(NSUInteger)pitch sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)t
        destinationSlice:(NSUInteger)s destinationLevel:(NSUInteger)l destinationOrigin:(MTLOrigin)o options:(MTLBlitOption)opts{
    VALIDATE(opts==MTLBlitOptionNone);
    [self copyFromBuffer:b sourceOffset:off sourceBytesPerRow:row sourceBytesPerImage:pitch sourceSize:n
        toTexture:t destinationSlice:s destinationLevel:l destinationOrigin:o];
}
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o
        sourceSize:(MTLSize)n toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row
        destinationBytesPerImage:(NSUInteger)pitch options:(MTLBlitOption)opts{
    VALIDATE(opts==MTLBlitOptionNone);
    [self copyFromTexture:t sourceSlice:s sourceLevel:l sourceOrigin:o sourceSize:n toBuffer:b destinationOffset:off
        destinationBytesPerRow:row destinationBytesPerImage:pitch];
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
    if((self.device!=device&&self.device!=face)||self.pixelFormat!=MTLPixelFormatBGRA8Unorm||!(s.width>=1&&s.height>=1&&s.width<=8192&&s.height<=8192))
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
    if(!d||(d!=device&&d!=face))return refuse(NULL,@"foreign device");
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
    if(!pixels(image,data.mutableBytes,w*4,MTLRegionMake2D(0,0,w,h),0,0,NO))return NO;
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

static TVTexture *attachment(MTLRenderPassAttachmentDescriptor *a,VkRenderingAttachmentInfo *r){
    TVTexture *t=(TVTexture *)a.texture;
    if(![t isKindOfClass:[TVTexture class]]||a.depthPlane||a.resolveTexture||
        a.loadAction>MTLLoadActionClear||(a.storeAction>MTLStoreActionStore&&a.storeAction!=MTLStoreActionUnknown))return nil;
    if(t->scale)return refuse(NULL,@"render attachment on reduced IOSurface");
    t=subview(t,t->pixel,MTLTextureType2D,NSMakeRange(a.level,1),NSMakeRange(a.slice,1),YES);
    if(!t)return nil;
    *r=(VkRenderingAttachmentInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,.imageView=t->view,
        .imageLayout=VK_IMAGE_LAYOUT_GENERAL,.loadOp=a.loadAction==MTLLoadActionClear?VK_ATTACHMENT_LOAD_OP_CLEAR:
        (a.loadAction==MTLLoadActionLoad?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_DONT_CARE),
        .storeOp=a.storeAction!=MTLStoreActionDontCare?VK_ATTACHMENT_STORE_OP_STORE:VK_ATTACHMENT_STORE_OP_DONT_CARE};
    return t;
}
#include "Pass.inc"
@implementation TVCommand
- (instancetype)init{return [self initWithUsage:VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT];}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage{
    self=[super init];if(!self)return nil;
#ifdef TVK_WATCH
    watchBorn=CACurrentMediaTime();
#endif
    keep=[NSMutableArray array];handlers=[NSMutableArray array];scheduled=[NSMutableArray array];presents=[NSMutableArray array];
    if(tvResult(VK_SUCCESS))return refuse(NULL,@"Vulkan device lost");
    if(tvResult(vkCreateCommandPool(gpu,&(VkCommandPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool))||
       tvResult(vkAllocateCommandBuffers(gpu,&(VkCommandBufferAllocateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
          .commandPool=pool,.commandBufferCount=1},&cb))||
       tvResult(vkBeginCommandBuffer(cb,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
          .flags=usage})))return refuse(NULL,tvResult(VK_SUCCESS)?@"Vulkan device lost":@"Vulkan command allocation");
#ifdef TVK_WATCH
    if(!vkCreateQueryPool(gpu,&(VkQueryPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,.queryType=VK_QUERY_TYPE_TIMESTAMP,
        .queryCount=255},NULL,&watchPool))vkCmdResetQueryPool(cb,watchPool,0,255);
#endif
    return self;
}
- (void)releasePools{
#ifdef TVK_WATCH
    if(watchPool)vkDestroyQueryPool(gpu,watchPool,NULL);
    watchPool=NULL;
#endif
    if(pool)vkDestroyCommandPool(gpu,pool,NULL);
    if(descriptors)vkDestroyDescriptorPool(gpu,descriptors,NULL);
    for(unsigned i=0;i<nfull;i++)vkDestroyDescriptorPool(gpu,full[i],NULL);
    pool=NULL;cb=NULL;descriptors=NULL;nfull=0;
}
- (void)dealloc{[self releasePools];}
- (void)releaseRecording{
    [self releasePools];
    [keep removeAllObjects];[surfaces removeAllObjects];[writes removeAllObjects];
    [scheduled removeAllObjects];[handlers removeAllObjects];[presents removeAllObjects];
    table=nil;inlineData=nil;parts=nil;scheduled=nil;handlers=nil;presents=nil;keep=nil;surfaces=nil;writes=nil;
}
- (void)fail:(NSString *)why{@synchronized(self){if(!failure)failure=problem(why);}}
- (void)unsupported:(NSString *)why{[self fail:why];}
- (NSError *)error{@synchronized(self){return failure;}}
- (MTLCommandBufferStatus)status{@synchronized(self){return state;}}
- (id<MTLCommandQueue>)commandQueue{return owner;}
- (BOOL)retainedReferences{return !borrowed;}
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
    if(!beginPass(self,e,d)){[self fail:@"invalid attachments or unsupported multisample/store action"];return nil;}
    uint32_t w=e->target->w,h=e->target->h;
    [e setViewport:(MTLViewport){0,0,w,h,0,1}];[e setScissorRect:(MTLScissorRect){0,0,w,h}];
    [e setStencilReferenceValue:0];[e setDepthStencilState:nil];[e setCullMode:MTLCullModeNone];[e setFrontFacingWinding:MTLWindingClockwise];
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
- (void)checkResult:(VkResult)r{
    if(r)[self fail:r==VK_ERROR_DEVICE_LOST?@"Vulkan device lost":@"Vulkan fence or submission failed"];
}
- (void)submitGPU{
    if(self.error)return;
    @synchronized(device){[self checkResult:tvSubmit(cb,&fence)];}
}
#include "Queue.inc"
// A scheduled handler may itself lock the destination. Preserve the
// normal schedule on staged submissions, delay it only across direct locks.
- (void)scheduleAfterSubmit:(NSArray *)outputs{
    if(fence&&!started)for(TVTexture *t in outputs)if(t->direct){
        @synchronized(self){started=submitting;}
        delayedSchedule=YES;
        return;
    }
    [self didSubmit];
}
- (void)completeStores:(NSArray *)outputs{
    finishStores(self,outputs);
    if(delayedSchedule){
        delayedSchedule=NO;
        if(presents.count)[self deliverScheduled];
        else dispatch_async(completions,^{[self deliverScheduled];});
    }
}
#include "EventCommands.inc"
- (void)submitPublic{
    submitting=CACurrentMediaTime();
#ifdef TVK_WATCH
    readCost=(__typeof__(readCost)){0};
#endif
    [self submitParts];
    if(!self.error&&!uploadSurfaces(surfaces))[self fail:@"IOSurface upload failed"];
#ifdef TVK_WATCH
    watchCpu=-(double)clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9;
#endif
    if(writes.count&&!self.error){appendStores(self,cb,writes);if(!self.error)[self close];}
#ifdef TVK_WATCH
    watchUp=CACurrentMediaTime();
#endif
    [self submitGPU];
#ifdef TVK_WATCH
    watchSent=CACurrentMediaTime();watchCpu+=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9;
#endif
    [self scheduleAfterSubmit:writes];
}
// The chip is done and shared pictures hold the result. Always runs once, also
// after a failure, because commit waits for it.
- (void)storePublic{
    double start=presents.count?CACurrentMediaTime():0;
#ifdef TVK_WATCH
    double cpu=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9;
#endif
    [self checkResult:tvFinish(&fence)];
#ifdef TVK_WATCH
    watchDone=CACurrentMediaTime();watchCpu+=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9-cpu;
#endif
    @synchronized(self){if(started)stopped=CACurrentMediaTime();}
#ifdef TVK_WATCH
    watchRan=CACurrentMediaTime();
#endif
    if(writes.count){
        [self completeStores:writes];
#ifdef TVK_WATCH
        reportStores(watchDone-watchUp);
#endif
    }
#ifdef TVK_WATCH
    watchRead=CACurrentMediaTime();
#endif
    if(presents.count)timing.submit+=CACurrentMediaTime()-start;
    [gate lock];
    stored=YES;
    [gate broadcast];
    [gate unlock];
}
- (void)completePublic{
    [gate lock];
    callbackThread=[NSThread currentThread];
    scheduledDone=YES;
    [gate broadcast];
    [gate unlock];
    if(!self.error)for(TVDrawable *d in presents)if(![d publish])[self fail:@"present failed"];
    @synchronized(self){state=failure?MTLCommandBufferStatusError:MTLCommandBufferStatusCompleted;}
    for(MTLCommandBufferHandler block in handlers)block(self);
#ifdef TVK_WATCH
    watchList(self);
    watchFrame(submitting-watchBorn,watchUp-submitting,watchRan-watchUp,watchRead-watchRan,CACurrentMediaTime()-watchRead);
#endif
    [self releaseRecording];
    [gate lock];
    callbackThread=nil;
    finished=YES;
    if(!tvRetire(&flights,&owner->quota,ticket))__builtin_trap();
    [gate broadcast];
    [gate unlock];
}
- (void)commitRecording{
    @synchronized(self){
        if(committed){problem(@"duplicate commit");return;}
        committed=YES;
        if(encodingNow)[self fail:@"missing endEncoding"];
        if(!failure&&!writes.count)[self close];
        state=MTLCommandBufferStatusCommitted;
    }
    // Layout transitions, staging and presenter probes need their result now.
    if(!owner){[self run];return;}
}
- (void)admitRecording{
    BOOL present=presents.count!=0;
    [gate lock];
    // A presentation waiting for exclusive use must not be overtaken by
    // newly arriving commits. A callback cannot wait for its own slot.
    BOOL recursive=callbackThread==[NSThread currentThread];
    if(recursive&&(nextCaller!=admitting||!tvAdmit(&flights,&owner->quota,present,&ticket))){
        [gate unlock];
        [self fail:@"recursive commit would block completion"];
        @synchronized(self){state=MTLCommandBufferStatusError;}
        for(MTLCommandBufferHandler block in handlers)block(self);
        [self releaseRecording];
        [gate lock];
        finished=scheduledDone=stored=YES;
        [gate broadcast];
        [gate unlock];
        return;
    }
    if(!recursive){
        uint64_t turn=nextCaller++;
        while(turn!=admitting||!tvAdmit(&flights,&owner->quota,present,&ticket))[gate wait];
        admitting++;
        [gate broadcast];
    }
    if(present){
        [gate unlock];
        double start=CACurrentMediaTime();
        [self submitPublic];
        timing.submit+=CACurrentMediaTime()-start;
        [self storePublic];
        [self completePublic];
        return;
    }
    // Enqueue under the admission lock so concurrent callers cannot invert
    // tickets. Both blocks retain self, including its pools and resource list.
    dispatch_async(submissions,^{@autoreleasepool{
        [self submitPublic];
        // Two wrappers can alias the same IOSurface: store this one before the
        // next submission refreshes it. Not on the completion queue, where a
        // callback may be waiting for a lock that a caller of commit holds.
        BOOL early=self->writes.count!=0;
        if(early)[self storePublic];
        dispatch_async(completions,^{@autoreleasepool{
            if(!early)[self storePublic];
            [self completePublic];
        }});
    }});
    [gate unlock];
}
- (BOOL)close{return [self closeRecording:cb];}
- (BOOL)closeRecording:(VkCommandBuffer)recording{
    vkCmdPipelineBarrier(recording,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,
        1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_HOST_READ_BIT},0,NULL,0,NULL);
    VkResult result=tvResult(vkEndCommandBuffer(recording));
    if(result)[self fail:result==VK_ERROR_DEVICE_LOST?@"Vulkan device lost":@"vkEndCommandBuffer"];
    return !failure;
}
- (BOOL)run{
    [self submitGPU];
    [self checkResult:tvFinish(&fence)];
    return !self.error;
}
- (void)waitForCompletion:(BOOL)complete{
    @synchronized(self){if(!committed){[self fail:@"wait before commit"];return;}}
    [gate lock];
    while(!(complete?finished:scheduledDone)&&callbackThread!=[NSThread currentThread])[gate wait];
    [gate unlock];
}
- (void)waitUntilCompleted{[self waitForCompletion:YES];}
- (void)waitUntilScheduled{[self waitForCompletion:NO];}
@end
@implementation TVQueue
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences{
    TVCommand *c=(TVCommand *)[self commandBuffer];
    if(c){c->borrowed=YES;c->keep=nil;c->inlineData=[NSMutableArray array];}
    return c;
}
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
- (BOOL)areRasterOrderGroupsSupported{return NO;}
- (BOOL)supports32BitFloatFiltering{return NO;}
- (BOOL)supports32BitMSAA{return NO;}
- (BOOL)supportsBCTextureCompression{return NO;}
- (BOOL)supportsPullModelInterpolation{return NO;}
- (BOOL)supportsShaderBarycentricCoordinates{return NO;}
- (BOOL)supportsDynamicLibraries{return NO;}
- (BOOL)supportsRenderDynamicLibraries{return NO;}
- (BOOL)supportsRaytracing{return NO;}
- (BOOL)areProgrammableSamplePositionsSupported{return NO;}
- (BOOL)isDepth24Stencil8PixelFormatSupported{return NO;}
- (MTLReadWriteTextureTier)readWriteTextureSupport{return MTLReadWriteTextureTierNone;}
- (id<MTLFence>)newFence{return [TVFence new];}
- (id<MTLEvent>)newEvent{return [TVEvent new];}
- (id<MTLSharedEvent>)newSharedEvent{return [TVShared new];}
- (id<MTLSharedEvent>)newSharedEventWithHandle:(MTLSharedEventHandle *)handle{
    return refuse(NULL,@"cannot import shared events");
}
- (id<MTLHeap>)newHeapWithDescriptor:(MTLHeapDescriptor *)d{
    if(!d.size||d.size>64*1024*1024||d.type!=MTLHeapTypeAutomatic||
       (d.storageMode!=MTLStorageModePrivate&&d.storageMode!=MTLStorageModeShared)||d.cpuCacheMode)
        return refuse(NULL,@"need automatic shared or private heap");
    TVHeap *h=[TVHeap new];h->capacity=d.size;h->mode=d.storageMode;return h;
}
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    return heapOptions(o)?heapRequirements(n,nil):(MTLSizeAndAlign){0};
}
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)d{
    return heapRequirements(0,d);
}
- (id<MTLBuffer>)newBufferWithBytesNoCopy:(void *)p length:(NSUInteger)n options:(MTLResourceOptions)o
        deallocator:(void (^)(void *,NSUInteger))releaseBytes{
    return refuse(NULL,@"external buffer memory cannot be bound without copying");
}
- (id<MTLCommandQueue>)newCommandQueue{return [self newCommandQueueWithMaxCommandBufferCount:TVFlightLimit];}
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)n{
    if(!n)return refuse(NULL,@"empty queue");
    TVQueue *q=[TVQueue new];
    if(q)q->quota.limit=n<TVFlightLimit?(unsigned)n:TVFlightLimit;
    return q;
}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    // One memory for processor and chip: shared, managed and private are the same here.
    if((o&MTLResourceStorageModeMask)==MTLResourceStorageModeMemoryless)return refuse(NULL,@"memoryless buffer");
    return buffer(n,NULL);
}
- (id<MTLBuffer>)newBufferWithBytes:(const void *)p length:(NSUInteger)n options:(MTLResourceOptions)o{
    if(!p||(o&MTLResourceStorageModeMask)==MTLResourceStorageModeMemoryless)return refuse(NULL,@"need bytes and storage that keeps them");
    return buffer(n,p);
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d{return texture(d);}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d iosurface:(IOSurfaceRef)s plane:(NSUInteger)plane{
    size_t planes=s?IOSurfaceGetPlaneCount(s):0,texel=texelBytes(d.pixelFormat);
    // A plane's offset is part of the space it needs, so count from the surface's start.
    size_t start=s&&plane<planes?(size_t)((char *)IOSurfaceGetBaseAddressOfPlane(s,plane)-(char *)IOSurfaceGetBaseAddress(s)):0;
    if(!s||plane>=MAX(planes,1)||d.pixelFormat==MTLPixelFormatStencil8||d.textureType!=MTLTextureType2D||d.mipmapLevelCount!=1||
       (planes?IOSurfaceGetBytesPerElementOfPlane(s,plane)!=texel||IOSurfaceGetElementWidthOfPlane(s,plane)!=1||
           IOSurfaceGetElementHeightOfPlane(s,plane)!=1||d.width>IOSurfaceGetWidthOfPlane(s,plane)||
           d.height>IOSurfaceGetHeightOfPlane(s,plane)||start>=IOSurfaceGetAllocSize(s)||
           !tvPackedLayout(d.width,d.height,texel,IOSurfaceGetBytesPerRowOfPlane(s,plane),IOSurfaceGetAllocSize(s)-start)
        :IOSurfaceGetBytesPerElement(s)!=texel||IOSurfaceGetElementWidth(s)!=1||IOSurfaceGetElementHeight(s)!=1||
           d.width>IOSurfaceGetWidth(s)||d.height>IOSurfaceGetHeight(s)||
           !tvPackedLayout(d.width,d.height,texel,IOSurfaceGetBytesPerRow(s),IOSurfaceGetAllocSize(s))))
        return refuse(NULL,[NSString stringWithFormat:@"IOSurface %zux%zu planes %zu element %zu code %x for format %lu %lux%lu plane %lu",
            s?IOSurfaceGetWidth(s):0,s?IOSurfaceGetHeight(s):0,s?IOSurfaceGetPlaneCount(s):0,s?IOSurfaceGetBytesPerElement(s):0,
            s?IOSurfaceGetPixelFormat(s):0,(unsigned long)d.pixelFormat,(unsigned long)d.width,(unsigned long)d.height,(unsigned long)plane]);
    unsigned scale=1;
    NSUInteger width=d.width,height=d.height;
    if(d.arrayLength==1&&d.sampleCount==1&&d.depth==1&&d.storageMode!=MTLStorageModeMemoryless&&
       (d.usage&MTLTextureUsageShaderRead)&&!(d.usage&~(MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView))&&
       (d.pixelFormat==MTLPixelFormatR8Unorm||d.pixelFormat==MTLPixelFormatRG8Unorm||
        d.pixelFormat==MTLPixelFormatBGRA8Unorm||d.pixelFormat==MTLPixelFormatBGRA8Unorm_sRGB))
        scale=tvReduction(width,height,texel);
    if(scale>1){
        MTLTextureDescriptor *small=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:d.pixelFormat
            width:(width+scale-1)/scale height:(height+scale-1)/scale mipmapped:NO];
        small.storageMode=d.storageMode;small.usage=d.usage;d=small;
    }
    TVTexture *t=texture(d);
    if(t&&scale>1){t->scale=scale;t->originalW=width;t->originalH=height;}
    if(t){t->backing=(__bridge id)s;t->plane=(uint32_t)plane;}
    return t;
}
- (id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)d{return samplerState(d);}
- (id<MTLDepthStencilState>)newDepthStencilStateWithDescriptor:(MTLDepthStencilDescriptor *)d{
    if(!d||d.depthCompareFunction>MTLCompareFunctionAlways)return nil;
    TVDepth *z=[TVDepth new];z->compare=(VkCompareOp)d.depthCompareFunction;z->write=d.depthWriteEnabled;
    z->stencil=stencilUsed(d.frontFaceStencil)||stencilUsed(d.backFaceStencil);
    if(z->stencil)for(int i=0;i<2;i++){
        MTLStencilDescriptor *a=i?[d backFaceStencil]:[d frontFaceStencil];
        if(a.stencilCompareFunction>MTLCompareFunctionAlways||
           a.stencilFailureOperation>MTLStencilOperationDecrementWrap||
           a.depthFailureOperation>MTLStencilOperationDecrementWrap||
           a.depthStencilPassOperation>MTLStencilOperationDecrementWrap)return nil;
        z->faces[i]=(VkStencilOpState){(VkStencilOp)a.stencilFailureOperation,(VkStencilOp)a.depthStencilPassOperation,
            (VkStencilOp)a.depthFailureOperation,(VkCompareOp)a.stencilCompareFunction,a.readMask,a.writeMask,0};
    }
    return z;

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
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d
        options:(MTLPipelineOption)opts reflection:(MTLAutoreleasedRenderPipelineReflection *)reflection error:(NSError **)error{
    if(reflection)*reflection=nil;
    if(opts)return refuse(error,@"pipeline reflection and extra options unavailable");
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
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d options:(MTLPipelineOption)opts
        completionHandler:(MTLNewRenderPipelineStateWithReflectionCompletionHandler)done{
    if(!done)return;
    NSError *err=nil;
    id state=[self newRenderPipelineStateWithDescriptor:d options:opts reflection:NULL error:&err];
    done(state,nil,err);
}
UNSUPPORTED_ASYNC(newRenderPipelineStateWithTileDescriptor,MTLTileRenderPipelineDescriptor *,MTLNewRenderPipelineStateWithReflectionCompletionHandler)
UNSUPPORTED_ASYNC(newComputePipelineStateWithFunction,id<MTLFunction>,MTLNewComputePipelineStateWithReflectionCompletionHandler)
UNSUPPORTED_ASYNC(newComputePipelineStateWithDescriptor,MTLComputePipelineDescriptor *,MTLNewComputePipelineStateWithReflectionCompletionHandler)
@end

id<MTLDevice> TVKMetalCreateDevice(void){
    static dispatch_once_t once;
    dispatch_once(&once,^{if(tvk_m2v_abi()==1&&start())device=[TVDevice new];});
    return device;
}

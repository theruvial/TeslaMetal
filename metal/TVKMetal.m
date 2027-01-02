// SPDX-License-Identifier: MIT
// One trusted process, one bounded GPU queue. A command owns every resource
// referenced by recorded Vulkan commands until the fence has passed.
#import "TVKMetal.h"
#import <IOSurface/IOSurface.h>
#include "Desktop.h"
#include "Imports.h"
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/runtime.h>
#include <dispatch/dispatch.h>
#include <os/lock.h>
#include <dlfcn.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "tvk_m2v.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "tvk_layer.h"
#include "tvk_constants.h"
#include "DescriptorReuse.h"
#include "InlineBytes.h"
#include "../vulkan/core/tvk_abi.h"
static int (*showImage)(VkDevice,uint32_t,uint32_t,uint32_t,uint64_t,VkImage,VkBuffer,uint32_t);
static int delayPanel;
void TVKMetalDelayPanelSchedule(void){__atomic_store_n(&delayPanel,1,__ATOMIC_RELEASE);}
static void (*directBindings)(VkCommandBuffer,const struct tvk_direct_list *);
// Tells the chip driver which memory a draw's buffer addresses lie in, or NULL with an older driver. Without it every
// batch makes the kernel compare all buffers alive (2026-12-30). TVK_NAME_ALL, or the file name-all, keeps it that way.
static void (*nameAddress)(VkCommandBuffer,uint64_t);
// The same for a kernel, which may also write there. One small kernel per WebGL draw took 57 ms without (2026-12-31).
static void (*nameKernel)(VkCommandBuffer,uint64_t,uint32_t);
#include "probe_check.h"
#pragma clang diagnostic ignored "-Wprotocol"
#pragma clang diagnostic ignored "-Wobjc-protocol-property-synthesis"

#define INSTANCE(X) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(CreateDevice) X(GetDeviceProcAddr) \
 X(GetPhysicalDeviceFormatProperties)
#ifdef TVK_WATCH
typedef void (*WatchCallback)(const char *,unsigned);
static WatchCallback (*watchShader)(WatchCallback);
#define WATCHED(X) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)
#else
#define WATCHED(X)
#endif
#define DEVICE(X) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(CreateFence) X(DestroyFence) X(WaitForFences) X(GetFenceStatus) X(CmdPipelineBarrier) \
 X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory) \
 X(GetBufferDeviceAddress) X(UnmapMemory) X(FreeMemory) X(DestroyBuffer) X(CreateImage) X(DestroyImage) \
 X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
 X(CreateSampler) X(DestroySampler) X(CmdCopyBuffer) X(CmdFillBuffer) X(CmdCopyImageToBuffer) X(CmdCopyBufferToImage) X(CmdCopyImage) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreateComputePipelines) X(CmdDispatch) X(CmdDispatchIndirect) X(CreateGraphicsPipelines) X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData) X(MergePipelineCaches) X(CreatePipelineLayout) \
 X(DestroyPipeline) X(DestroyPipelineLayout) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CmdBlitImage) X(GetImageSubresourceLayout) \
 X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) \
 X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) X(CmdSetViewport) \
 X(CmdSetScissor) X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable) \
 X(CmdSetStencilOp) X(CmdSetStencilTestEnable) X(CmdSetStencilReference) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) \
 X(CmdSetDepthCompareOp) X(CmdSetPrimitiveTopology) X(CmdSetPrimitiveRestartEnable) X(CmdSetBlendConstants) \
 X(CreateQueryPool) X(DestroyQueryPool) X(CmdBeginQuery) X(CmdEndQuery) X(CmdCopyQueryPoolResults) WATCHED(X)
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
#include "Blocks.h"
#include "Volume.h"
#include "Resolve.h"
static NSCondition *gate;
static TVFlights flights;
#ifdef TVK_PRESSURE
// Independent of the non-recursive admission gate. Never take gate or
// invoke a handler while holding retirement.
static NSCondition *retirement;
static uint64_t issuedTickets,retiredTickets;
#endif
// A timed-out caller must leave no hole ahead of the next admission.
typedef struct TVCaller {struct TVCaller *next;} TVCaller;
static TVCaller *waiting;
static dispatch_queue_t submissions,completions;
// Three switches for the time between WindowServer's four steps (2026-12-30), each off unless the environment variable is "1"
// or, for WindowServer whose environment cannot be set, the file lies next to this library. Read once, at start.
static BOOL inlineSubmit; // TVK_INLINE_SUBMIT, inline-submit: a command that is alone is submitted on the thread that commits
static BOOL earlyFinish;  // TVK_EARLY_FINISH, early-finish: waiters wake after the handlers, not after the recording is freed
static BOOL chipReads;    // TVK_CHIP_READS, chip-reads: the chip fetches a changed shared picture itself (chipRead)
static int importMost=TVSlotsSafe; // registrations at once; more only with keepImports, and lowered to what the kernel allows
static BOOL keepImports;  // TVK_KEEP_IMPORTS, keep-imports: the desktop keeps other programs' pictures registered with the chip (Imports.h)
static BOOL urgentQueues; // TVK_QUEUE_QOS, queue-qos: both queues ask for user-interactive priority
static BOOL switchedOn(NSString *dir,const char *variable,NSString *file){
    const char *s=getenv(variable);
    return (s&&!strcmp(s,"1"))||!access([[dir stringByAppendingPathComponent:file] fileSystemRepresentation],F_OK);
}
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
static void (*lightClose)(VkCommandBuffer);
// How large a threadgroup the registers of the bound kernel allow, or NULL with an older driver.
static uint32_t (*computeThreads)(VkCommandBuffer);
#define INIT(x) if(!(x)){problem(@#x);return NO;}
const char *getprogname(void);
// WindowServer has the chip to itself or first. Every other program lives with an ordinary share of it.
static BOOL desktopProgram(void){return !strcmp(getprogname(),"WindowServer");}
static BOOL start(void) {
    Dl_info info;
    INIT(dladdr((void *)TVKMetalCreateDevice,&info))
    NSString *dir=[[NSString stringWithUTF8String:info.dli_fname] stringByDeletingLastPathComponent];
    void *lib=dlopen([[dir stringByAppendingPathComponent:@"libvulkan_tesla.dylib"] fileSystemRepresentation],RTLD_LOCAL|RTLD_NOW);
    INIT(lib)
    // Switch for WindowServer, whose environment cannot be set: with a file named literal-fs beside this library its
    // small fragment shaders get a third form that reads constants at fixed offsets. On our own colour shader that is
    // a fifth to a quarter fewer instructions a pixel (2026-12-30). TVK_LITERAL_FS in the environment wins.
    if(!strcmp(getprogname(),"WindowServer")&&switchedOn(dir,"TVK_LITERAL_FS",@"literal-fs"))
        setenv("TVK_LITERAL_FS","1",0);
    // WindowServer only, as above: a file lazy-flush sets TVK_LAZY_FLUSH (flush caches only when something changed).
    if(!strcmp(getprogname(),"WindowServer")&&switchedOn(dir,"TVK_LAZY_FLUSH",@"lazy-flush"))
        setenv("TVK_LAZY_FLUSH","1",0);
    // WindowServer only, as above: a file wide-half sets TVK_WIDE_HALF (no 16-bit rounding of half numbers).
    if(!strcmp(getprogname(),"WindowServer")&&switchedOn(dir,"TVK_WIDE_HALF",@"wide-half"))
        setenv("TVK_WIDE_HALF","1",0);
#ifdef TVK_TIMELINE
    if(!strcmp(getprogname(),"WindowServer")&&switchedOn(dir,"TVK_QUIET_TIME",@"quiet-time"))setenv("TVK_QUIET_TIME","1",0);
#endif
    // WindowServer only, as above: a file named group-tex-N (2 to 15) sets TVK_GROUP_TEX.
    if(!strcmp(getprogname(),"WindowServer")){
        // (Only its name is read: the import check allows no fread.)
        for(int i=2;i<=15;++i){
            NSString *file=[NSString stringWithFormat:@"group-tex-%d",i];
            if(!access([[dir stringByAppendingPathComponent:file] fileSystemRepresentation],F_OK))
                setenv("TVK_GROUP_TEX",[NSString stringWithFormat:@"%d",i].UTF8String,0);
        }
    }
#ifdef TVK_WATCH
    // Test switch for programs whose environment cannot be set (WindowServer): bake constant texture indexes.
    // A shader from the disk cache has no template to bake from, so the cache stays shut.
    if(!access([[dir stringByAppendingPathComponent:@"const-index"] fileSystemRepresentation],F_OK)){
        setenv("TVK_CONST_INDEX","1",1);setenv("TVK_CACHE_DIR","",1);
    }
    watchShader=(__typeof__(watchShader))dlsym(lib,"tvk_MetalWatchShader1");
    if(!watchShader)NSLog(@"TVKMetal watch: ICD shader markers unavailable");
#endif
    // Optional private ABI. Older drivers keep the normal address fetches.
    if(!getenv("TVK_NO_FAST_CONSTANTS"))
        directBindings=(__typeof__(directBindings))dlsym(lib,"tvk_MetalDirectBindings1");
    // The same for shaders without the per-fetch sampler checks (drawn with only when every bound sampler allows it).
    if(switchedOn(dir,"TVK_NORMALIZED_FS",@"normalized-fs"))setenv("TVK_NORMALIZED_FS","1",0);
    if(switchedOn(dir,"TVK_STATE_REUSE",@"state-reuse"))setenv("TVK_STATE_REUSE","1",0);
    if(!switchedOn(dir,"TVK_NAME_ALL",@"name-all")){
        nameAddress=(__typeof__(nameAddress))dlsym(lib,"tvk_MetalNames1");
        nameKernel=(__typeof__(nameKernel))dlsym(lib,"tvk_MetalNames2");
    }
    if(switchedOn(dir,"TVK_LIGHT_SUBMIT",@"light-submit"))
        lightClose=(__typeof__(lightClose))dlsym(lib,"tvk_MetalClose1");
    showImage=(__typeof__(showImage))dlsym(lib,"tvk_MetalShow1");
    batchFailed=(__typeof__(batchFailed))dlsym(lib,"tvk_MetalBatchFailed1");
    computeThreads=(__typeof__(computeThreads))dlsym(lib,"tvk_MetalComputeThreads1");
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
      .pEnabledFeatures=&(VkPhysicalDeviceFeatures){.drawIndirectFirstInstance=1,.independentBlend=1,.samplerAnisotropy=1,.fillModeNonSolid=1,.shaderInt64=1,.shaderSampledImageArrayDynamicIndexing=1,
         .shaderStorageImageArrayDynamicIndexing=1,.shaderStorageImageWriteWithoutFormat=1},
      .queueCreateInfoCount=1,.pQueueCreateInfos=&(VkDeviceQueueCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueCount=1,.pQueuePriorities=&(float){1}}},NULL,&gpu))
#define LOAD_DEVICE(x) INIT((vk##x=(PFN_vk##x)vkGetDeviceProcAddr(gpu,"vk" #x)))
    DEVICE(LOAD_DEVICE)
    vkGetDeviceQueue(gpu,0,0,&queue);
    if(vkCreatePipelineCache(gpu,&(VkPipelineCacheCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO},NULL,&shaderCache))
        shaderCache=VK_NULL_HANDLE; // slower, still correct
    gate=[NSCondition new];
#ifdef TVK_PRESSURE
    retirement=[NSCondition new];
    if(!retirement)return NO;
#endif
    inlineSubmit=switchedOn(dir,"TVK_INLINE_SUBMIT",@"inline-submit");
    earlyFinish=switchedOn(dir,"TVK_EARLY_FINISH",@"early-finish");
    chipReads=switchedOn(dir,"TVK_CHIP_READS",@"chip-reads");
    keepImports=desktopProgram()&&switchedOn(dir,"TVK_KEEP_IMPORTS",@"keep-imports");
    importMost=tvSlotMost(keepImports);
    urgentQueues=switchedOn(dir,"TVK_QUEUE_QOS",@"queue-qos");
    dispatch_queue_attr_t order=DISPATCH_QUEUE_SERIAL;
    if(urgentQueues)order=dispatch_queue_attr_make_with_qos_class(order,QOS_CLASS_USER_INTERACTIVE,0);
    submissions=dispatch_queue_create("org.thea.TVKMetal.submit",order);
    completions=dispatch_queue_create("org.thea.TVKMetal.complete",order);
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
#ifdef TVK_PRESSURE
static void reclaimIdle(void);
static __thread unsigned inFlightWorker;
static _Atomic unsigned pictures;
#endif
static BOOL allocate(VkMemoryRequirements r,VkDeviceMemory *m,BOOL mapped,BOOL address,VkMemoryPropertyFlags prefer) {
    // Tiled images each require their own kind. Buffers need a coherent mapping.
    uint32_t type=0;
    VkMemoryPropertyFlags need=mapped?VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT:VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    for(uint32_t i=0;prefer&&i<memory.memoryTypeCount;i++)
        if((r.memoryTypeBits&(1u<<i))&&(memory.memoryTypes[i].propertyFlags&(need|prefer))==(need|prefer)){need|=prefer;break;}
    while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
          (memory.memoryTypes[type].propertyFlags&need)!=need))type++;
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    if(type==memory.memoryTypeCount)return NO;
    VkDeviceMemory candidate=NULL;
    VkResult result=vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext=address?&flags:NULL,.memoryTypeIndex=type,.allocationSize=r.size},NULL,&candidate);
#ifdef TVK_PRESSURE
    if(result==VK_ERROR_OUT_OF_DEVICE_MEMORY||result==VK_ERROR_OUT_OF_HOST_MEMORY){
        // Wait only for the tickets already issued. A caller may hold a lock
        // needed by a handler. Never join either worker or wait indefinitely.
        if(!inFlightWorker){
            NSDate *until=[NSDate dateWithTimeIntervalSinceNow:0.15];
            [retirement lock];
            uint64_t stop=issuedTickets;
            while(retiredTickets<stop&&[retirement waitUntilDate:until]){}
            [retirement unlock];
        }
        reclaimIdle();
        candidate=NULL;
        result=vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext=address?&flags:NULL,.memoryTypeIndex=type,.allocationSize=r.size},NULL,&candidate);
        if(result)NSLog(@"TVKMetal retry failed bytes=%llu images=%u VkResult=%d",
            (unsigned long long)r.size,(unsigned)pictures,result);
    }
    if(!result&&!mapped)pictures++;
#endif
    BOOL ok=result==VK_SUCCESS;
    if(ok)*m=candidate;
    if(ok)watchMemory(*m,r.size,!mapped?0:prefer?2:1);
    return ok;
}
#include "Heap.inc"
static void releaseImport(const void *owner,BOOL destroy);
@interface TVBuffer:TVResource<MTLBuffer>{
@public NSUInteger placedAt; BOOL imported; void (^releaseHost)(void *,NSUInteger);
    TVBuffer *parent; NSUInteger base; // inline bytes: a window into parent, starting at base and ending at size
@public VkBuffer buf; VkDeviceMemory mem; void *map; NSUInteger size; VkDeviceAddress addr;
    NSUInteger shift; // where this buffer starts in `buf`; map and addr already point there
    unsigned small; // a place in a shared slab, counted from 1
    MTLStorageMode mode; // what the program asked for. The memory is the same for all.
}
@end
static void giveBack(unsigned place);
@implementation TVBuffer
- (NSUInteger)heapOffset{return placedAt;}
- (TVResource *)shared{return budget&&budget->placement?budget->arena:self;}
- (NSUInteger)allocatedSize{return budget&&budget->placement?size:[super allocatedSize];}
- (NSUInteger)length{return size;}
- (void *)contents{return self.storageMode==MTLStorageModePrivate?NULL:map;}
- (MTLStorageMode)storageMode{return budget?budget->mode:mode;}
- (MTLCPUCacheMode)cpuCacheMode{return MTLCPUCacheModeDefaultCache;}
- (void)dealloc{
    if(small){giveBack(small);return;}
    if(parent)return; // the chunk owns the handles
    if(imported){
        // The slot owns both Vulkan handles. Unwire before calling user code.
        releaseImport((__bridge const void *)self,YES);
        if(releaseHost)releaseHost(map,size);
        return;
    }
    if(map&&mem)vkUnmapMemory(gpu,mem);
    if(buf)vkDestroyBuffer(gpu,buf,NULL);
    if(mem){watchMemory(mem,0,0);vkFreeMemory(gpu,mem,NULL);}
}
@end
// Both strip directions are transfer-only. Keep staging off the global
// address list and prefer coherent system pages when the driver offers them.
static const VkBufferUsageFlags TVBufferUsage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|
       VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
static TVBuffer *allocateBuffer(NSUInteger n,const void *data,VkBufferUsageFlags transferUsage) {
    if(!n||n>32*1024*1024)return refuse(NULL,@"buffer length");
    TVBuffer *b=[TVBuffer new];
    b->size=n;
    if(vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=n,
       .usage=transferUsage?transferUsage:TVBufferUsage|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT},NULL,&b->buf))return refuse(NULL,@"vkCreateBuffer");
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(gpu,b->buf,&r);
    BOOL ok=allocate(r,&b->mem,YES,!transferUsage,transferUsage?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:0);
    // An exhausted wired heap must not prevent a smaller arena transfer.
    if(!ok&&transferUsage)ok=allocate(r,&b->mem,YES,NO,0);
    if(!ok||vkBindBufferMemory(gpu,b->buf,b->mem,0)||
       vkMapMemory(gpu,b->mem,0,VK_WHOLE_SIZE,0,&b->map))return refuse(NULL,@"shared arena allocation");
    if(!transferUsage)b->addr=vkGetBufferDeviceAddress(gpu,&(VkBufferDeviceAddressInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b->buf});
    if(data)memcpy(b->map,data,n);
    return b;
}
// The chip driver gives each program 1024 buffers. Apple's OpenGL takes a 4 KB one for nearly every
// draw and keeps them (Firefox ran out in seconds, 2026-12-30), so small ones share slabs.
// Then the 16 KB ones as well: 373 of the 440 buffers Patina held for one web page were of that size (2026-12-31).
#include "Slab.h"
static const NSUInteger slabSize[2]={4096,16384};
static TVBuffer *slabs[2][SLABS];
static SlabBook slabBook[2];
static NSLock *slabLock(void){
    static NSLock *lock;static dispatch_once_t once;dispatch_once(&once,^{lock=[NSLock new];});return lock;
}
static void giveBack(unsigned place){
    unsigned big=place>>31;place&=0x7fffffffu;
    __attribute__((objc_precise_lifetime,unused)) TVBuffer *gone=nil; // its memory goes outside the lock
    [slabLock() lock];
    unsigned n=slabGive(&slabBook[big],place);
    if(n){gone=slabs[big][n-1];slabs[big][n-1]=nil;}
    [slabLock() unlock];
}
static unsigned takePlace(unsigned big,TVBuffer *__strong *slab){
    unsigned place=slabTake(&slabBook[big]);
    if(place)*slab=slabs[big][(place-1)/SLAB_PLACES];
    return place;
}
static TVBuffer *buffer(NSUInteger n,const void *data){
    if(!n||n>slabSize[1])return allocateBuffer(n,data,0);
    unsigned big=n>slabSize[0];NSUInteger room=slabSize[big];
    TVBuffer *slab=nil;
    [slabLock() lock];unsigned place=takePlace(big,&slab);[slabLock() unlock];
    if(!place){
        // Not under the lock: with memory short this waits for finished work, whose thread gives places back.
        TVBuffer *fresh=allocateBuffer(room*SLAB_PLACES,NULL,0);
        [slabLock() lock];
        unsigned at=fresh?slabAdd(&slabBook[big],big?32:desktopProgram()?SLABS:SLABS/2):0;
        if(at)slabs[big][at-1]=fresh;
        place=takePlace(big,&slab);
        [slabLock() unlock];
    }
    if(!slab)return allocateBuffer(n,data,0);
    TVBuffer *b=[TVBuffer new];
    b->parent=slab;b->small=place|big<<31;b->shift=(place-1)%SLAB_PLACES*room;b->size=n;
    b->buf=slab->buf;b->addr=slab->addr+b->shift;b->map=(char *)slab->map+b->shift;
    memset(b->map,0,room); // Metal hands out zeroed buffers
    if(data)memcpy(b->map,data,n);
    return b;
}

// Apple's OpenGL makes private buffers of 4 KB, one per draw, and only uses one again if it still says private. Ours all
// said shared: 7,000 in 20 s, none used twice, and Firefox quit at 256 kernel buffers after about 8 pages (2026-12-31).
static TVBuffer *withMode(TVBuffer *b,MTLResourceOptions o){
    if(b)b->mode=(MTLStorageMode)((o&MTLResourceStorageModeMask)>>MTLResourceStorageModeShift);
    return b;
}
#include "Events.inc"
@interface TVQueue:TVObject<MTLCommandQueue>{
@public TVQuota quota; NSMutableArray *pending; BOOL draining;
}
@end
@interface TVCommand:TVObject<MTLCommandBuffer>{
@public VkCommandPool pool; VkCommandBuffer cb; VkDescriptorPool descriptors;
    VkDescriptorPool full[255]; unsigned nfull;
    NSMutableArray *keep,*handlers,*scheduled,*presents,*surfaces,*writes; NSArray *storing;
    NSMutableSet *discarded; // roots that can diverge even without writeback
    NSMutableSet *named; BOOL counted; // resources whose `busy` this command raises from commit until its results are stored
    BOOL encodingNow,committed,queued,borrowed;
    NSMutableArray *inlineData;
    TVBuffer *chunk; NSUInteger chunkUsed; // inline bytes and shader tables, see InlineBytes.h
    NSMutableArray *chunks; // of the standard size, to hand on when the chip is done
    CFTimeInterval submitting,started,stopped;
#ifdef TVK_WATCH
    unsigned descriptorHits,descriptorDraws;
    unsigned screenClears,screenLoads,screenUndefined,screenDiscards,screenStores;
    unsigned directStores,failedDirect,storeSegments,failedBinds;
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
    double at[6]; // TVK_TIMELINE
    char *notes; // TVK_TIMELINE: what is in it, printed when the chip needs over 20 ms
    double ours[3]; // TVK_TIMELINE: seconds inside this layer making the command, its passes and its draws
}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage;
- (void)commitRecording;
- (void)admitRecording;
- (void)announceScheduled;
- (BOOL)close;
- (BOOL)closeRecording:(VkCommandBuffer)recording;
- (BOOL)run;
- (void)fail:(NSString *)why;
@end
#ifdef TVK_TIMELINE
// A 100x60 WebGL picture kept the chip busy for 57 ms and nothing said with what (2026-12-31).
enum { NoteRoom=900 };
static void tvNote(TVCommand *c,const char *f,...) __attribute__((format(printf,2,3)));
static void tvNote(TVCommand *c,const char *f,...){
    if(!c->notes&&!(c->notes=calloc(1,NoteRoom)))return;
    size_t n=strlen(c->notes);
    va_list v;va_start(v,f);vsnprintf(c->notes+n,NoteRoom-n,f,v);va_end(v);
}
#define NOTE(...) tvNote(__VA_ARGS__)
// Begin to commit is mostly WindowServer's own code; these spans say how much of it is ours (2026-12-30).
typedef struct { double *sum,start; } TVSpan;
static void spanEnd(TVSpan *s){*s->sum+=CACurrentMediaTime()-s->start;}
#include <pthread.h>
typedef struct { unsigned name; double at[7],ours[3]; unsigned long given; unsigned surface,w,h; bool stored; } TVTimeLine;
static void timePrint(const TVTimeLine *l){
    const double *at=l->at;
    NSLog(@"TVKtime %04x %.1f begin, commit +%.1f submit +%.1f record +%.1f chip +%.1f told +%.1f handlers(%lu) +%.1f, writes 0x%x %ux%u%s, ours make %.1f pass %.1f draw %.1f",
        l->name,1e3*at[0],1e3*(at[1]-at[0]),1e3*(at[2]-at[1]),1e3*(at[3]-at[2]),1e3*(at[4]-at[3]),1e3*(at[5]-at[4]),l->given,
        1e3*(at[6]-at[5]),l->surface,l->w,l->h,l->stored?" stored":"",1e3*l->ours[0],1e3*l->ours[1],1e3*l->ours[2]);
}
// Does the logging itself slow the picture down (2026-12-30)? With TVK_QUIET_TIME=1 the lines wait in
// memory and are printed only once no command has finished for two seconds. The two ways can then be compared.
static void timeKeep(const TVTimeLine *l){
    enum { Room=16384 };
    static TVTimeLine kept[Room];
    static unsigned used,newest;
    static int quiet=-1;
    static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    if(quiet<0){const char *e=getenv("TVK_QUIET_TIME");quiet=e&&!strcmp(e,"1");}
    if(!quiet){pthread_mutex_unlock(&lock);timePrint(l);return;}
    if(used<Room)kept[used++]=*l;
    unsigned mine=++newest;
    pthread_mutex_unlock(&lock);
    if(mine%256&&mine!=1)return;
    // One waiting printer at a time would need more state; an extra one finds nothing left to print.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_BACKGROUND,0),^{
        for(unsigned seen=0;;){
            sleep(2);
            pthread_mutex_lock(&lock);
            bool still=seen==newest;seen=newest;
            if(!still){pthread_mutex_unlock(&lock);continue;}
            unsigned n=used;TVTimeLine *copy=n?malloc(n*sizeof *copy):NULL;
            if(copy)memcpy(copy,kept,n*sizeof *copy);
            used=0;
            pthread_mutex_unlock(&lock);
            for(unsigned i=0;copy&&i<n;i++){timePrint(copy+i);if(i%64==63)usleep(20000);}
            free(copy);
            return;
        }
    });
}
#define SPAN(command,part) __attribute__((cleanup(spanEnd),unused)) TVSpan span={&(command)->ours[part],CACurrentMediaTime()}
#else
#define NOTE(...) ((void)0)
#define SPAN(command,part) ((void)0)
#endif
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
    if(f==VK_FORMAT_R16_UNORM||f==VK_FORMAT_R16G16_UNORM||f==VK_FORMAT_R16G16B16A16_UNORM||
       f==VK_FORMAT_R8_SNORM||f==VK_FORMAT_R8G8_SNORM||f==VK_FORMAT_R8G8B8A8_SNORM||
       f==VK_FORMAT_R16_SNORM||f==VK_FORMAT_R16G16_SNORM||f==VK_FORMAT_R16G16B16A16_SNORM)
        need&=~VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    return (props.optimalTilingFeatures&need)==need?f:VK_FORMAT_UNDEFINED;
}
// Whole-number pictures: read and drawn to, never filtered or blended. Browsers keep drawing data in them.
static VkFormat wholeFormat(VkFormat f){
    VkFormatProperties props={0};
    vkGetPhysicalDeviceFormatProperties(physical,f,&props);
    VkFormatFeatureFlags need=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return (props.optimalTilingFeatures&need)==need?f:VK_FORMAT_UNDEFINED;
}
// Some pictures can only be read and copied: the compressed ones (the chip decodes BC1 to BC5, the driver unpacks
// BC6H and BC7) and RGB9E5, which the chip cannot draw into.
static VkFormat readOnlyFormat(VkFormat f){
    VkFormatProperties props={0};
    vkGetPhysicalDeviceFormatProperties(physical,f,&props);
    VkFormatFeatureFlags need=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return (props.optimalTilingFeatures&need)==need?f:VK_FORMAT_UNDEFINED;
}
// Metal name, Vulkan name, bytes of one 4x4 block.
#define PACKED(X) X(BC1_RGBA,BC1_RGBA_UNORM,8) X(BC1_RGBA_sRGB,BC1_RGBA_SRGB,8) \
    X(BC2_RGBA,BC2_UNORM,16) X(BC2_RGBA_sRGB,BC2_SRGB,16) X(BC3_RGBA,BC3_UNORM,16) X(BC3_RGBA_sRGB,BC3_SRGB,16) \
    X(BC4_RUnorm,BC4_UNORM,8) X(BC4_RSnorm,BC4_SNORM,8) X(BC5_RGUnorm,BC5_UNORM,16) X(BC5_RGSnorm,BC5_SNORM,16) \
    X(BC6H_RGBFloat,BC6H_SFLOAT,16) X(BC6H_RGBUfloat,BC6H_UFLOAT,16) X(BC7_RGBAUnorm,BC7_UNORM,16) \
    X(BC7_RGBAUnorm_sRGB,BC7_SRGB,16)
static unsigned blockSide(MTLPixelFormat f){
    switch(f){
#define CASE(m,v,n) case MTLPixelFormat##m:
    PACKED(CASE)
#undef CASE
        return 4;
    default:return 1;
    }
}
static BOOL readOnlyPixel(MTLPixelFormat f){return blockSide(f)!=1||f==MTLPixelFormatRGB9E5Float;}
#define WHOLE(X) X(R8,R8,1) X(RG8,R8G8,2) X(RGBA8,R8G8B8A8,4) X(R16,R16,2) X(RG16,R16G16,4) \
    X(RGBA16,R16G16B16A16,8) X(R32,R32,4) X(RG32,R32G32,8) X(RGBA32,R32G32B32A32,16)
static BOOL signedPixel(MTLPixelFormat f){
    switch(f){
#define CASE(m,v,n) case MTLPixelFormat##m##Sint:
    WHOLE(CASE)
#undef CASE
        return YES;
    default:return NO;
    }
}
static BOOL unsignedPixel(MTLPixelFormat f){
    switch(f){
#define CASE(m,v,n) case MTLPixelFormat##m##Uint:
    WHOLE(CASE)
#undef CASE
    case MTLPixelFormatRGB10A2Uint:
        return YES;
    default:return NO;
    }
}
static VkFormat format(MTLPixelFormat f) {
    switch(f){
#define CASE(m,v,n) case MTLPixelFormat##m##Uint:return wholeFormat(VK_FORMAT_##v##_UINT); \
    case MTLPixelFormat##m##Sint:return wholeFormat(VK_FORMAT_##v##_SINT);
    WHOLE(CASE)
#undef CASE
#define CASE(m,v,n) case MTLPixelFormat##m:return readOnlyFormat(VK_FORMAT_##v##_BLOCK);
    PACKED(CASE)
#undef CASE
    case MTLPixelFormatR8Snorm:return sampledFormat(VK_FORMAT_R8_SNORM);
    case MTLPixelFormatRG8Snorm:return sampledFormat(VK_FORMAT_R8G8_SNORM);
    case MTLPixelFormatRGBA8Snorm:return sampledFormat(VK_FORMAT_R8G8B8A8_SNORM);
    case MTLPixelFormatR16Snorm:return sampledFormat(VK_FORMAT_R16_SNORM);
    case MTLPixelFormatRG16Snorm:return sampledFormat(VK_FORMAT_R16G16_SNORM);
    case MTLPixelFormatRGBA16Snorm:return sampledFormat(VK_FORMAT_R16G16B16A16_SNORM);
    case MTLPixelFormatRGB10A2Uint:return wholeFormat(VK_FORMAT_A2B10G10R10_UINT_PACK32);
    case MTLPixelFormatRGB9E5Float:return readOnlyFormat(VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
    case MTLPixelFormatDepth16Unorm:return VK_FORMAT_D16_UNORM;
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
    case MTLPixelFormatRG32Float:return sampledFormat(VK_FORMAT_R32G32_SFLOAT);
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
    case MTLPixelFormatDepth32Float_Stencil8:{ // the chip pairs stencil with 24-bit depth only
        VkFormatProperties p={0};
        vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_D24_UNORM_S8_UINT,&p);
        return (p.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)?
            VK_FORMAT_D24_UNORM_S8_UINT:VK_FORMAT_UNDEFINED;
    }
    default:return VK_FORMAT_UNDEFINED;
    }
}
// Bytes per texel of what format() accepts; per block for compressed formats.
static uint32_t texelBytes(MTLPixelFormat f){
    switch(f){
#define CASE(m,v,n) case MTLPixelFormat##m##Uint:case MTLPixelFormat##m##Sint:return n;
    WHOLE(CASE)
#undef CASE
#define CASE(m,v,n) case MTLPixelFormat##m:return n;
    PACKED(CASE)
#undef CASE
    case MTLPixelFormatStencil8:case MTLPixelFormatA8Unorm:case MTLPixelFormatR8Unorm:
    case MTLPixelFormatR8Snorm:return 1;
    case MTLPixelFormatRG8Unorm:case MTLPixelFormatR16Unorm:case MTLPixelFormatR16Float:
    case MTLPixelFormatRG8Snorm:case MTLPixelFormatR16Snorm:case MTLPixelFormatDepth16Unorm:return 2;
    case MTLPixelFormatRGBA16Unorm:case MTLPixelFormatRGBA16Float:case MTLPixelFormatRG32Float:
    case MTLPixelFormatRGBA16Snorm:return 8;
    case MTLPixelFormatRGBA32Float:return 16;
    case MTLPixelFormatDepth32Float_Stencil8:return 8;
    default:return 4;
    }
}
@interface TVTexture:TVResource<MTLTexture>{
@public VkImage image; VkImageView view; VkDeviceMemory mem; uint32_t w,h,texel;
    uint32_t deep; // slices of a 3D texture; 0 counts as 1
    MTLPixelFormat pixel; VkImageAspectFlags aspect; MTLStorageMode storage; MTLTextureUsage usage;
    // A drawable's texture borrows the image of `base`, which owns it and outlives it.
    TVTexture *base;
    BOOL isView; // made by newTextureView; `ownsView` without it: a second texture for one IOSurface
    BOOL neutral; // the colour table of ColorTable.inc
    BOOL standIn; // StandIn.inc: no picture of its own, nothing is ever written to it
    BOOL ownsView; MTLTextureType kind; uint32_t level,levels,slice,slices;
    id backing; // Strong bridge keeps the IOSurface alive through completion.
    uint32_t originalW,originalH,scale; // nonzero only for reduced planes
    uint32_t lockedSeed;
    BOOL direct;
    uint32_t plane; // of that surface
    uint32_t seed; BOOL seeded; // the surface's change count that `image` matches
    // For an image that owns itself: the recorded copy to the window picture, and that picture.
    TVCommand *copy; id into;
    BOOL timed;
    uint32_t samples; // 1, or 4 for a multisample picture
    BOOL reusable; NSUInteger shape[5]; // Spare.inc: `image` may serve the next surface of this shape
    BOOL owed; unsigned written; // Lazy.inc
    MTLTextureSwizzleChannels map; BOOL swizzled; // a view that reorders channels (Apple's OpenGL)
    BOOL showPending;
    uint64_t generation;
    VkBuffer showHost; // busy import retained through READY or a superseding DROP
    void *showBase;
    uint32_t showStride;
}
@end
static uint32_t deepOf(TVTexture *t){return t->deep?t->deep:1;}
#include "Texture.inc"
// Every resource a public command uses, also one made with unretained references.
static void name(TVCommand *c,TVResource *r){
    if(!c->owner||!r)return;
    if(!c->named)c->named=[NSMutableSet set];
    [c->named addObject:r.shared];
}
// Only public commands register surfaces. Internal staging commands have no queue owner.
static BOOL trackSurface(TVCommand *c,TVTexture *t,BOOL write){
    if(!c->owner||!t->backing||t->standIn)return YES;
    while(t->base)t=t->base;
    if(!c->surfaces)c->surfaces=[NSMutableArray array];
    for(TVTexture *other in c->surfaces){
        if(other==t)continue;
        if(other->plane==t->plane&&IOSurfaceGetID((__bridge IOSurfaceRef)other->backing)==IOSurfaceGetID((__bridge IOSurfaceRef)t->backing)){
            // Two copies that nobody writes are equal. A write would leave the other one stale.
            if(!write&&![c->writes containsObject:other])continue;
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
static BOOL transferAt(TVCommand *c,TVTexture *t,MTLOrigin o,MTLSize s,TVBuffer *b,NSUInteger offset,NSUInteger row,NSUInteger image,BOOL upload,NSUInteger l,NSUInteger a) {
    if([t isKindOfClass:[TVTexture class]]&&t->standIn)return YES;
    if(c->owner&&[t isKindOfClass:[TVTexture class]]&&t->scale){
        [c fail:@"buffer blit on reduced IOSurface"];return NO;
    }
    // Depth and stencil together have no single layout in a buffer.
    if(!region(t,o,s,l,a)||(t->aspect&(t->aspect-1))||![b isKindOfClass:[TVBuffer class]]||offset%t->texel||row%t->texel)return NO;
    unsigned side=blockSide(t->pixel);
    if(row<tvBlocks(s.width,side)*t->texel||row>UINT32_MAX||
       !tvVolumeFits(b->size,offset,tvBufferBytes(s.width,s.height,side,t->texel,row),image,s.depth,t->texel))return NO;
    if(!trackSurface(c,t,upload))return NO;
    VkBufferImageCopy copy={.bufferOffset=b->shift+offset,.bufferRowLength=row/t->texel*side,.imageSubresource=plane(t,l,a),
        .imageOffset={o.x,o.y,0},.imageExtent={s.width,s.height,1}};
    [c->keep addObject:t];[c->keep addObject:b];name(c,t);name(c,b);
    barrier(c->cb);
    NOTE(c," %s %lux%lu",upload?"up":"down",(unsigned long)s.width,(unsigned long)s.height);
    for(NSUInteger slice=0;slice<s.depth;slice++){
        copy.bufferOffset=b->shift+offset+slice*image;copy.imageOffset.z=(int32_t)(o.z+slice);
        if(upload)vkCmdCopyBufferToImage(c->cb,b->buf,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
        else vkCmdCopyImageToBuffer(c->cb,t->image,VK_IMAGE_LAYOUT_GENERAL,b->buf,1,&copy);
    }
    return YES;
}
static BOOL transfer(TVCommand *c,TVTexture *t,MTLOrigin o,MTLSize s,TVBuffer *b,NSUInteger offset,NSUInteger row,BOOL upload){
    return transferAt(c,t,o,s,b,offset,row,0,upload,0,0);
}
// The command retains every destination through tvFinish, even in borrowed
// mode. Slots refer to the texture by identity only. Dealloc drops its slot
// before ARC releases backing. No idle slot owns a surface.
// An entry kept between pictures (Imports.h) belongs to the surface instead and holds it, so that its address cannot
// pass to another picture while the chip still has these pages.
static TVSlot imports[TVSlots];
static struct { VkBuffer buffer; VkDeviceMemory memory; const void *surface; } importParts[TVSlots];
static uint64_t importClock;
static void dropImport(int n){
    if(importParts[n].buffer)vkDestroyBuffer(gpu,importParts[n].buffer,NULL);
    if(importParts[n].memory)vkFreeMemory(gpu,importParts[n].memory,NULL);
    if(importParts[n].surface)CFRelease(importParts[n].surface);
    memset(&importParts[n],0,sizeof importParts[n]);
    imports[n]=(TVSlot){0};
}
static void releaseImport(const void *owner,BOOL destroy){
    @synchronized([TVBuffer class]){
        int n=owner?tvSlotFind(imports,owner):-1;
        if(n<0)return;
        if(destroy)dropImport(n);
        else{imports[n].busy=NO;imports[n].when=CACurrentMediaTime();}
    }
}
// A closed video's pictures must not stay wired. One timer runs while anything is kept.
static void dropStale(void){
    @synchronized([TVBuffer class]){
        static BOOL waiting;
        int n;
        BOOL any=NO;
        while((n=tvSlotStale(imports,CACurrentMediaTime()))>=0)dropImport(n);
        for(n=0;n<TVSlots;n++)any|=imports[n].owner&&imports[n].kept;
        if(!any||waiting)return;
        waiting=YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)((TV_KEPT_SECONDS+.1)*1e9)),
            dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
                @synchronized([TVBuffer class]){waiting=NO;}
                dropStale();
            });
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
// A live buffer holds a busy slot for its entire lifetime. Only idle
// IOSurface entries may be evicted. The kernel enforces global quotas.
static unsigned importRefusals; // by the driver, not by the limits here
static VkBuffer importOnce(const void *owner,void *address,size_t bytes,BOOL metal,BOOL kept){
    @synchronized([TVBuffer class]){
        int n=tvSlotFind(imports,owner),act;
        if(n>=0){
            if(imports[n].busy)return NULL;
            if(imports[n].address==address&&imports[n].bytes==bytes){
                imports[n].used=++importClock;imports[n].busy=YES;
                READ_COUNT(reused);
                return importParts[n].buffer;
            }
            dropImport(n);
        }
        while((act=tvSlotRoom(imports,bytes,kept,importMost,&n))==TVSlotDrop)dropImport(n);
        if(act==TVSlotNone)return NULL;
        __typeof__(&importParts[0]) slot=&importParts[n];
        VkExternalMemoryBufferCreateInfo external={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
            .handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
        if(vkCreateBuffer(gpu,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext=&external,.size=bytes,.usage=metal?TVBufferUsage:VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT},
            NULL,&slot->buffer))return NULL;
        VkMemoryRequirements r;
        vkGetBufferMemoryRequirements(gpu,slot->buffer,&r);
        uint32_t type=0;
        VkMemoryPropertyFlags need=VK_MEMORY_PROPERTY_HOST_CACHED_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        while(type<memory.memoryTypeCount&&(!(r.memoryTypeBits&(1u<<type))||
              (memory.memoryTypes[type].propertyFlags&need)!=need))type++;
        VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=slot->buffer};
        VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
            .flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
        if(metal)dedicated.pNext=&flags;
        VkImportMemoryHostPointerInfoEXT host={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
            .pNext=&dedicated,.handleType=external.handleTypes,.pHostPointer=address};
        if(type==memory.memoryTypeCount||r.size!=bytes||vkAllocateMemory(gpu,&(VkMemoryAllocateInfo){
            .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&host,.memoryTypeIndex=type,.allocationSize=bytes},
            NULL,&slot->memory)||vkBindBufferMemory(gpu,slot->buffer,slot->memory,0)){
            importRefusals++;dropImport(n);
            int have=0;
            for(int i=0;i<TVSlots;i++)have+=imports[i].owner!=NULL;
            importMost=MIN(importMost,MAX(have,desktopProgram()?TVSlotsSafe:2));
            return NULL;
        }
        imports[n]=(TVSlot){.owner=owner,.address=address,.bytes=bytes,.used=++importClock,.busy=YES,.kept=kept};
        if(kept)slot->surface=CFRetain(owner);
        if(!metal){READ_COUNT(created);}
        return slot->buffer;
    }
}
// An ordinary program may import nothing at all, or only two pieces at once (tvkshare). Make room by letting go of
// what is idle, and after four refusals without one success stop asking: a copy does the job.
static VkBuffer importAny(const void *owner,void *address,size_t bytes,BOOL metal,BOOL kept){
    @synchronized([TVBuffer class]){
        static BOOL worked;
        const BOOL desktop=desktopProgram();
        if(!desktop&&!worked&&importRefusals>=4)return NULL;
        for(unsigned tries=0;;tries++){
            unsigned before=importRefusals;
            VkBuffer b=importOnce(owner,address,bytes,metal,kept);
            if(b)worked=YES;
            if(b||before==importRefusals)return b;
            // The desktop lets go of kept pictures only, and not of all of them for one that can never be registered.
            int old=tvSlotOldest(imports,desktop);
            if(old<0||(desktop&&tries==3))return NULL;
            dropImport(old);
        }
    }
}
static VkBuffer importHost(const void *owner,void *address,size_t bytes,BOOL metal){
    return importAny(owner,address,bytes,metal,NO);
}
// Another program's whole picture, kept for its next turn. Release it with the surface as the owner.
static VkBuffer importKept(IOSurfaceRef s,size_t *bytes){
    void *base=IOSurfaceGetBaseAddress(s);
    if(!keepImports||!(*bytes=tvKeptSpan((uintptr_t)base,IOSurfaceGetAllocSize(s))))return NULL;
    VkBuffer b=importAny(s,base,*bytes,NO,YES);
    if(b)dropStale();
    return b;
}
// Acquire locks in surface ID order. Only one plane per surface can take
// this route. Other planes are staged after all write locks are released.
static void appendStores(TVCommand *c,VkCommandBuffer recording,NSArray *outputs){
    // The submission can change our tiled mirror even when staging or
    // its fence subsequently fails. Only successful stores revalidate it.
    for(TVTexture *t in outputs)t->seeded=NO;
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
        if(t->showHost&&base==t->showBase&&stride==t->showStride&&bytes)
            dst=t->showHost;
        else if(bytes)READ_TIME(allocation,dst=importHost((__bridge const void *)t,base,bytes,NO));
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
        if(!t->showHost)releaseImport((__bridge const void *)t,NO);
    }
    for(TVTexture *t in outputs)@autoreleasepool{
        if(!c.error&&!t->direct&&!surfacePixels(t,NULL,0,MTLRegionMake2D(0,0,t->w,t->h),YES))
            [c fail:@"IOSurface readback failed"];
        t->direct=NO;
    }
}
static TVBuffer *spareReadback;
#ifdef TVK_PRESSURE
static void dropSpares(double age);
static void reclaimIdle(void){
    dropSpares(0);
    @synchronized([TVBuffer class]){
        spareReadback=nil;
        for(int n;(n=tvSlotOldest(imports,0))>=0;)dropImport(n);
    }
}
#endif
static int stageStrip(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload) {
    if(!ptr||!region(t,r.origin,r.size,level,slice)||row<tvBlocks(r.size.width,blockSide(t->pixel))*t->texel||row>UINT32_MAX){problem(@"invalid 2D texture region");return 0;}
    unsigned side=blockSide(t->pixel);
    NSUInteger pitch=tvBlocks(r.size.width,side)*t->texel,rows=tvBlocks(r.size.height,side);
    TVBuffer *b=nil;
    if(upload)b=allocateBuffer(pitch*rows,NULL,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    else READ_TIME(allocation,{
        @synchronized([TVBuffer class]){b=spareReadback;spareReadback=nil;}
        if(!b||b->size<pitch*rows){
            b=nil;b=allocateBuffer(pitch*rows,NULL,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        }
    });
    if(!b)return -1;
    TVCommand *c=[TVCommand new];
    if(!c)return 0;
    if(upload&&t->scale)
        tvAverage(b->map,ptr,row,t->originalW,t->originalH,t->texel,t->scale,r.origin.y,r.size.height);
    else if(upload)tvRows(b->map,pitch,ptr,row,pitch,rows);
    if(!transferAt(c,t,r.origin,r.size,b,0,pitch,0,upload,level,slice))return 0;
    if(upload)[c commit];else READ_TIME(fence,[c commit]);
    if(c->failure)return 0;
    if(!upload){
        READ_TIME(rows,tvRows(ptr,row,b->map,pitch,pitch,rows));
        if(b->size<=(8u<<20))@synchronized([TVBuffer class]){spareReadback=b;}
    }
    return 1;
}
// Uploads go in strips of at most 1 MiB, smaller when even that does not fit. One
// 4 MiB block for a whole screen was not free after a few screenshots, although
// half of the chip's 31 MiB was (2026-12-29).
static BOOL stageParts(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload) {
    unsigned side=blockSide(t->pixel);
    NSUInteger pitch=tvBlocks(r.size.width,side)*t->texel,rows=r.size.height;
    if(upload&&pitch)rows=MAX(1,MIN(tvBlocks(rows,side),(1u<<20)/pitch))*side;
    if(!rows||r.size.depth>1)return stageStrip(t,ptr,row,r,level,slice,upload)==1;
    for(NSUInteger y=0;y<r.size.height;){
        MTLRegion part=r;
        part.origin.y+=y;part.size.height=MIN(rows,r.size.height-y);
        int done=0;
        @autoreleasepool{done=stageStrip(t,(char *)ptr+(ptr&&!t->scale?y/side*row:0),row,part,level,slice,upload);}
        if(done<0&&rows>16){rows=tvBlocks(rows/2,side)*side;continue;}
        if(done!=1)return NO;
        y+=part.size.height;
    }
    return YES;
}
// A readback split into strips can fail after writing the first rows.
// Try the whole GPU transfer first. Only a fragmented arena needs a
// second, packed host copy to keep failed strips out of the destination.
static BOOL stagePixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload) {
    if(upload)return stageParts(t,ptr,row,r,level,slice,YES);
    int done=stageStrip(t,ptr,row,r,level,slice,NO);
    if(done>=0||r.size.height<=16)return done==1;
    unsigned side=blockSide(t->pixel);
    NSUInteger pitch=tvBlocks(r.size.width,side)*t->texel,rows=tvBlocks(r.size.height,side);
    // stageStrip returned -1 only after validating region and pitch.
    void *packed=calloc(rows,pitch);
    if(!packed)return NO;
    BOOL ok=stageParts(t,packed,pitch,r,level,slice,NO);
    if(ok)tvRows(ptr,row,packed,pitch,pitch,rows);
    free(packed);
    return ok;
}

// The caller holds the surface's lock until this returns, and the chip is done by then. The processor needed 60 ms for the
// 4 MB of a browser window, so a 480p video showed 10 pictures a second (2026-12-30). NO: nothing was changed that the
// processor's copy would not write again.
#ifdef TVK_TIMELINE
static _Thread_local double fetchImport; // seconds chipRead spent on making or finding the import
#endif
static BOOL chipRead(TVTexture *t,char *base,size_t start,size_t stride,size_t total){
    const char *off=getenv("TVK_NO_SURFACE_IMPORT");
    size_t lead=0,bytes=0;
    if(!chipReads||t->scale||(off&&!strcmp(off,"1"))||((uintptr_t)base&4095)||
       !(bytes=tvReadSpan(start,stride,t->w,t->h,t->texel,total,&lead)))return NO;
#ifdef TVK_TIMELINE
    double asked=CACurrentMediaTime();
#endif
    size_t whole=0;
    const void *owner=(__bridge const void *)t->backing;
    VkBuffer from=importKept((__bridge IOSurfaceRef)t->backing,&whole);
    if(from)lead=start;
    else from=importHost(owner=(__bridge const void *)t,base+start-lead,bytes,NO);
#ifdef TVK_TIMELINE
    fetchImport=CACurrentMediaTime()-asked;
#endif
    if(!from)return NO;
    BOOL ok=NO;
    @autoreleasepool{
        TVCommand *c=[TVCommand new];
        if(c){
            [c->keep addObject:t];name(c,t);
            VkBufferImageCopy copy={.bufferOffset=lead,.bufferRowLength=(uint32_t)(stride/t->texel),.imageSubresource=plane(t,0,0),.imageExtent={t->w,t->h,1}};
            barrier(c->cb);
            vkCmdCopyBufferToImage(c->cb,from,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
            [c commit];
            ok=!c->failure;
        }
    }
    releaseImport(owner,NO);
    return ok;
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
        if(!ptr){
#ifdef TVK_TIMELINE
            double from=CACurrentMediaTime();fetchImport=0;
#endif
            BOOL chip=!write&&chipRead(t,IOSurfaceGetBaseAddress(s),start,stride,bytes);
            ok=chip||stagePixels(t,p,stride,r,0,0,!write);
#ifdef TVK_TIMELINE
            // Which shared pictures cost the time, and whether the chip or the processor moved them (2026-12-30).
            if(!write&&stride*t->h>=(64u<<10))NSLog(@"TVKfetch %x %lux%lu texel %zu stride %zu start %zu %s %.1f ms, import %.1f",IOSurfaceGetID(s),
                (unsigned long)t->w,(unsigned long)t->h,(size_t)t->texel,stride,start,chip?"chip":"processor",1000*(CACurrentMediaTime()-from),1000*fetchImport);
#endif
        }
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
#include "Lazy.inc"
// All changed pictures of one command in one submission, both planes of a video in one import. One by one, a video frame
// waited for the chip three or four times and wired its pages as often: 13 of 30 ms (2026-12-30). Whatever does not fit
// here keeps its old seed, so surfacePixels takes it afterwards.
typedef struct { size_t from,to,start,stride; const void *import; } TVFetch; // import: who to release it for
static void fetchTogether(NSArray<TVTexture *> *list){
    const char *off=getenv("TVK_NO_SURFACE_IMPORT");
    NSUInteger n=list.count;
    if(!chipReads||n<2||n>16||(off&&!strcmp(off,"1")))return;
    TVFetch f[16]={0};uint32_t seeds[16]={0};BOOL locked[16]={0},copied[16]={0};
#ifdef TVK_TIMELINE
    double began=CACurrentMediaTime(),importing=0;unsigned made=0,planes=0;
#endif
    for(NSUInteger i=0;i<n;i++){
        TVTexture *t=list[i];
        IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
        if(t->scale||IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL))continue;
        locked[i]=YES;seeds[i]=IOSurfaceGetSeed(s);
        if(t->seeded&&t->seed==seeds[i])continue;
        BOOL planar=IOSurfaceGetPlaneCount(s)>0;
        char *base=IOSurfaceGetBaseAddress(s),*p=planar?IOSurfaceGetBaseAddressOfPlane(s,t->plane):base;
        size_t stride=planar?IOSurfaceGetBytesPerRowOfPlane(s,t->plane):IOSurfaceGetBytesPerRow(s),total=IOSurfaceGetAllocSize(s),lead=0,bytes;
        if(!base||((uintptr_t)base&4095)||p<base||!(bytes=tvReadSpan((size_t)(p-base),stride,t->w,t->h,t->texel,total,&lead)))continue;
        f[i]=(TVFetch){.from=(size_t)(p-base)-lead,.to=(size_t)(p-base)-lead+bytes,.start=(size_t)(p-base),.stride=stride};
    }
    @autoreleasepool{
        TVCommand *c=nil;
        for(NSUInteger i=0;i<n;i++){
            if(!f[i].to||copied[i])continue;
            IOSurfaceRef s=(__bridge IOSurfaceRef)list[i]->backing;
            size_t from=f[i].from,to=f[i].to;
            BOOL with[16]={0};with[i]=YES;
            for(NSUInteger j=i+1;j<n;j++)if(f[j].to&&!copied[j]&&list[j]->backing==list[i]->backing&&
                MAX(to,f[j].to)-MIN(from,f[j].from)<=(8u<<20)){from=MIN(from,f[j].from);to=MAX(to,f[j].to);with[j]=YES;}
            if(!c&&!(c=[TVCommand new]))break;
#ifdef TVK_TIMELINE
            double asked=CACurrentMediaTime();
#endif
            size_t whole=0;
            const void *owner=s;
            VkBuffer b=importKept(s,&whole);
            if(b)from=0;
            else b=importHost(owner=(__bridge const void *)list[i],(char *)IOSurfaceGetBaseAddress(s)+from,to-from,NO);
#ifdef TVK_TIMELINE
            importing+=CACurrentMediaTime()-asked;made+=b!=VK_NULL_HANDLE;
#endif
            if(!b)continue;
            f[i].import=owner;
            for(NSUInteger j=i;j<n;j++)if(with[j]){
                TVTexture *t=list[j];
                [c->keep addObject:t];name(c,t);
                VkBufferImageCopy copy={.bufferOffset=f[j].start-from,.bufferRowLength=(uint32_t)(f[j].stride/t->texel),
                    .imageSubresource=plane(t,0,0),.imageExtent={t->w,t->h,1}};
                barrier(c->cb);
                vkCmdCopyBufferToImage(c->cb,b,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
                t->seeded=NO;copied[j]=YES;
#ifdef TVK_TIMELINE
                planes++;
#endif
            }
        }
        BOOL any=NO;
        for(NSUInteger i=0;i<n;i++)any|=copied[i];
        if(any){
            [c commit];
            for(NSUInteger i=0;i<n;i++){
                if(f[i].import)releaseImport(f[i].import,NO);
                if(copied[i]&&!c->failure){list[i]->seeded=YES;list[i]->seed=seeds[i];}
            }
        }
    }
    for(NSUInteger i=0;i<n;i++)if(locked[i]&&IOSurfaceUnlock((__bridge IOSurfaceRef)list[i]->backing,kIOSurfaceLockReadOnly,NULL))list[i]->seeded=NO;
#ifdef TVK_TIMELINE
    if(planes)NSLog(@"TVKtogether %u planes %u imports %.1f ms, import %.1f",planes,made,1000*(CACurrentMediaTime()-began),1000*importing);
#endif
}
static BOOL uploadSurfaces(NSArray *list){
    fetchTogether(list);
    // Reclaim temporary transfers one surface at a time on the small arena.
    for(TVTexture *t in list)@autoreleasepool{
        if(!surfacePixels(t,NULL,0,MTLRegionMake2D(0,0,t->w,t->h),NO))return NO;
    }
    return YES;
}
static BOOL pixels(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload){
    if(t->standIn)return YES; // what the program reads back stays as it was
    if(t->neutral&&!r.size.width)return YES; // the empty table's owner has nothing to write
    if(!t->backing)return stagePixels(t,ptr,row,r,level,slice,upload);
    // CPU callers see the original plane, including regions beyond the GPU copy.
    BOOL valid=t->scale?!level&&!slice&&!r.origin.z&&r.size.depth==1&&
        span(r.origin.x,r.size.width,t->originalW)&&span(r.origin.y,r.size.height,t->originalH):
        region(t,r.origin,r.size,level,slice);
    if(!ptr||!valid||row<t->texel*r.size.width||row>UINT32_MAX||
       !settleNow(t,ptr,row,r,upload)){
        problem(@"invalid IOSurface region or access failure");return NO;
    }
    return YES;
}
static TVTexture *lend(TVTexture *b);
#include "Spare.inc"
// A 3D region goes one slice at a time, `image` bytes apart in the caller's memory.
static void volume(TVTexture *t,void *ptr,NSUInteger row,NSUInteger image,MTLRegion r,NSUInteger level,NSUInteger slice,BOOL upload){
    if(r.size.depth==1){pixels(t,ptr,row,r,level,slice,upload);return;}
    if(!ptr||!region(t,r.origin,r.size,level,slice)||image<row*r.size.height){problem(@"invalid 3D texture region");return;}
    for(NSUInteger z=0;z<r.size.depth;z++){
        MTLRegion part=r;part.origin.z+=z;part.size.depth=1;
        if(!pixels(t,(char *)ptr+z*image,row,part,level,slice,upload))return;
    }
}
@implementation TVTexture
- (TVResource *)shared{TVTexture *t=self;while(t->base)t=t->base;return t;}
- (id<MTLTexture>)parentTexture{return isView?base:nil;}
- (NSUInteger)parentRelativeLevel{return isView?level-base->level:0;}
- (NSUInteger)parentRelativeSlice{return isView?slice-base->slice:0;}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f{
    return subview(self,f,kind,NSMakeRange(0,levels),NSMakeRange(0,slices),NO)?:standInView(self,f,kind);
}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)type
        levels:(NSRange)m slices:(NSRange)a{
    return subview(self,f,type,m,a,NO)?:standInView(self,f,type);
}
// Layer probes distinguish real imports from identical staged pixels.
- (BOOL)hasSurfaceImport{
    if(base)return [(id)base hasSurfaceImport];
    @synchronized([TVBuffer class]){
        return tvSlotFind(imports,(__bridge const void *)self)>=0;
    }
}
- (IOSurfaceRef)iosurface{return (__bridge IOSurfaceRef)backing;}
- (NSUInteger)iosurfacePlane{return plane;}
- (NSUInteger)width{return scale?originalW:w;}
- (NSUInteger)height{return scale?originalH:h;}
- (NSUInteger)depth{return deepOf(self);}
- (NSUInteger)mipmapLevelCount{return levels;}
- (NSUInteger)sampleCount{return samples;}
- (NSUInteger)arrayLength{return kind==MTLTextureType2DArray||kind==MTLTextureType1DArray?slices:1;}
- (MTLTextureType)textureType{return kind;}
- (MTLPixelFormat)pixelFormat{return pixel;}
- (MTLTextureUsage)usage{return usage;}
- (MTLStorageMode)storageMode{return storage;}
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m{volume(self,p,n,0,r,m,0,NO);}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m withBytes:(const void *)p bytesPerRow:(NSUInteger)n{volume(self,(void *)p,n,0,r,m,0,YES);}
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)pitch
        fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s{
    volume(self,p,n,pitch,r,m,s,NO);
}
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s withBytes:(const void *)p
        bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)pitch{
    volume(self,(void *)p,n,pitch,r,m,s,YES);
}
- (void)dealloc{
    if(base){if((isView||ownsView)&&view)vkDestroyImageView(gpu,view,NULL);return;}
    double start=CACurrentMediaTime();
    if(backing)releaseImport((__bridge const void *)self,YES);
    copy=nil;
    if(view)vkDestroyImageView(gpu,view,NULL);
    if(reusable&&image&&mem&&keepSpare((const SpareKey *)shape,image,mem))return;
    if(image)vkDestroyImage(gpu,image,NULL);
#ifdef TVK_PRESSURE
    if(mem)pictures--;
#endif
    if(mem){watchMemory(mem,0,0);vkFreeMemory(gpu,mem,NULL);}
    if(timed){cost.release+=CACurrentMediaTime()-start;cost.released++;}
}
@end
static TVTexture *lend(TVTexture *b){
    TVTexture *t=[TVTexture new];
    t->base=b;t->backing=b->backing;t->image=b->image;t->view=b->view;t->mem=b->mem;t->w=b->w;t->h=b->h;t->deep=b->deep;t->texel=b->texel;
    t->samples=b->samples;t->scale=b->scale;t->originalW=b->originalW;t->originalH=b->originalH;t->plane=b->plane;
    t->kind=b->kind;t->level=b->level;t->levels=b->levels;t->slice=b->slice;t->slices=b->slices;
    t->pixel=b->pixel;t->aspect=b->aspect;t->storage=b->storage;t->usage=b->usage;t->map=b->map;t->swizzled=b->swizzled;
    t->standIn=b->standIn;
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
    t->w=d.width;t->h=d.height;t->deep=d.depth;t->texel=texelBytes(d.pixelFormat);t->pixel=d.pixelFormat;t->storage=d.storageMode;t->usage=d.usage;
    t->kind=d.textureType;t->samples=ci.samples;t->levels=ci.mipLevels;t->slices=ci.arrayLayers;
    BOOL depth=ci.format==VK_FORMAT_D32_SFLOAT||ci.format==VK_FORMAT_D16_UNORM;
    double start=CACurrentMediaTime();
    t->aspect=d.pixelFormat==MTLPixelFormatDepth32Float_Stencil8?VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT:
        ci.format==VK_FORMAT_D24_UNORM_S8_UINT?VK_IMAGE_ASPECT_STENCIL_BIT:depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT;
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
#include "ColorTable.inc"
// For an IOSurface: the caller sets `backing`, and with it the surface becomes the source of every pixel.
static TVTexture *surfaceImage(MTLTextureDescriptor *d){
    SpareKey k;Spare s;
    _Static_assert(sizeof k==sizeof ((TVTexture *)0)->shape,"the shape is a SpareKey");
    if(!spareKey(d,&k))return makeTexture(d,NO);
    TVTexture *t=nil;
    if(takeSpare(&k,&s)){
        t=[TVTexture new];
        t->image=s.image;t->mem=s.mem;
        t->w=d.width;t->h=d.height;t->deep=1;t->texel=texelBytes(d.pixelFormat);t->pixel=d.pixelFormat;
        t->storage=d.storageMode;t->usage=d.usage;t->kind=MTLTextureType2D;t->samples=t->levels=t->slices=1;
        t->aspect=VK_IMAGE_ASPECT_COLOR_BIT;
        if(!createView(t,NO))return refuse(NULL,@"view of a reused image");
    }else t=makeTexture(d,NO);
    // Depth has other aspects, and no video picture has it.
    if(t&&t->aspect==VK_IMAGE_ASPECT_COLOR_BIT){t->reusable=YES;memcpy(t->shape,&k,sizeof k);}
    return t;
}
#include "StandIn.inc"
static TVTexture *texture(MTLTextureDescriptor *d){
    TVTexture *table=neutralTable(d);
    TVTexture *made=table?:makeTexture(d,NO);
    return made?:standInTexture(d,NULL);
}

#include "HeapAllocation.inc"
#include "Cache.h"
@interface TVLibrary:TVObject<MTLLibrary>{
@public TVKLib *lib; Digest hash;
    NSArray *calls; // TVFunctions a stitched library's functions call
}
@end
@interface TVFunction:TVObject<MTLFunction>{
@public TVLibrary *library; NSUInteger index;
    NSString *alias;
    NSMutableData *constants; NSArray *held; // TVKConstant rows, and what they point into
    BOOL specialized; // made with constant values or by descriptor: what a linked function needs to know
}
@end
#include "Linked.inc"
@implementation TVFunction
- (NSString *)name{return alias?:[NSString stringWithUTF8String:tvk_m2v_function(library->lib,index)->name];}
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
#ifdef TVK_WATCH
    NSLog(@"TVKMetal function %@",name);
#endif
    NSUInteger i=NSNotFound;
    const char *key=name.UTF8String;
    if(key)for(size_t k=0;k<tvk_m2v_count(lib);k++)
        if(!strcmp(key,tvk_m2v_function(lib,k)->name)){i=k;break;}
    // 5 is MTLFunctionTypeVisible.
    if(i==NSNotFound||!tvk_m2v_function(lib,i)->stage||(tvk_m2v_function(lib,i)->stage==5&&!linkingOn()))
        return refuse(NULL,@"unknown or unsupported AIR function");
    TVFunction *f=[TVFunction new];f->library=self;f->index=i;return f;
}
- (id<MTLFunction>)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)values error:(NSError **)err{
    // The accelerator plug-in replaces this method with its constant reader.
    if(values)return refuse(err,@"function constants require the accelerator plug-in");
    return [self newFunctionWithName:name]?:refuse(err,@"kernel name missing from library");
}
- (void)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)cv completionHandler:(void (^)(id<MTLFunction>,NSError *))done{
    NSError *err=nil;id f=[self newFunctionWithName:name constantValues:cv error:&err];if(done)done(f,err);
}
- (id<MTLFunction>)newFunctionWithDescriptor:(MTLFunctionDescriptor *)d error:(NSError **)err{
#ifdef TVK_WATCH
    NSLog(@"TVKMetal function %@ specialized %@ options %lu constants %d",d.name,d.specializedName,(unsigned long)d.options,d.constantValues!=nil);
#endif
    if(!d.name||d.options||d.binaryArchives.count)return refuse(err,@"need a function name without linking options or binary archives");
    TVFunction *f=(TVFunction *)[self newFunctionWithName:d.name constantValues:d.constantValues error:err];
    if(f){f->alias=[d.specializedName copy];f->specialized=YES;}
    return f;
}
- (void)newFunctionWithDescriptor:(MTLFunctionDescriptor *)d completionHandler:(void (^)(id<MTLFunction>,NSError *))done{
    NSError *err=nil;id f=[self newFunctionWithDescriptor:d error:&err];if(done)done(f,err);
}
@end
// The public API can set MTLFunctionConstantValues but not read it back, so whoever
// can read one hands the values over as rows: type, data, and name or index.
@implementation TVLibrary(Constants)
- (id<MTLFunction>)tvkFunctionWithName:(NSString *)name constants:(NSArray<NSDictionary *> *)rows{
#ifdef TVK_WATCH
    NSLog(@"TVKMetal function %@ constants %@",name,rows);
#endif
    TVFunction *f=(TVFunction *)[self newFunctionWithName:name];
    if(f)f->specialized=YES;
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
    size_t held=watchHeap();
    TVKLib *lib=tvk_m2v_open(data,n,why);
#ifdef TVK_WATCH
    NSLog(@"TVKMetal library of %zu KiB: heap %zu KiB before, %+ld",(size_t)n>>10,held>>10,((long)watchHeap()-(long)held)>>10);
#endif
    (void)held;
    if(!lib)return refuse(error,[NSString stringWithUTF8String:why]);
    TVLibrary *l=[TVLibrary new];l->lib=lib;l->hash=digest(data,n);return l;
}
#include "Stitch.inc"
// Apple's OpenGL needs GLBridge.inc, which is GPL-3.0-only (see its head). This layer is MIT and builds without it.
#if __has_include("GLBridge.inc")
#include "GLBridge.inc"
#else
static char tvglReturnKey;
static BOOL tvglIsApple(id f){(void)f;return NO;}
static id tvglFunction(id f){return f;}
#endif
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
@public BOOL standIn; // StandIn.inc: a pipeline that draws and computes nothing
    TVKPipe *pipe; const TVKOutput *out;
    VkPipelineLayout layout; VkPipeline pipeline; VkDescriptorSetLayout sets[2]; uint32_t count;
    BOOL fullImage[2];
    TVBuffer *constants[2]; // vertex, fragment
    VkSampler inner[16]; size_t ninner; // samplers written inside the shaders
    VkShaderModule vs,fs; VkFormat colors[8],depth; uint32_t colorCount,alphaMask; VkPipeline wire,normalized; uint32_t samplerMask;
}
@end
#ifdef TVK_WATCH
static void watchScissor(TVCommand *c,MTLScissorRect s){c->watchCut=s;}
// For a large step, the size and format of the target and of each picture its fragment shader names.
// "surface" is a copy of an IOSurface. Numbers only.
static NSString *watchPictures(TVTexture *t,TVPipeline *p,TVTexture *const __unsafe_unretained *bound){
    if((uint64_t)t->w*t->h<500000)return @"";
    NSMutableString *s=[NSMutableString stringWithFormat:@" into f%lu%@",(unsigned long)t->pixel,t->backing?@" surface":@""];
    for(size_t k=0;k<p->out->npush;k++){
        TVKPush a=p->out->push[k];
        if(a.kind!=TVK_TEXTURE||a.stages!=VK_SHADER_STAGE_FRAGMENT_BIT||a.index>=31||!bound[a.index])continue;
        TVTexture *u=bound[a.index];
        [s appendFormat:@" t%u %ux%u f%lu%@",(unsigned)a.index,u->w,u->h,(unsigned long)u->pixel,u->backing?@" surface":@""];
    }
    return s;
}
static void watchDraw(TVCommand *c,TVTexture *t,TVPipeline *p,NSUInteger n,TVTexture *const __unsafe_unretained *bound){
    if(!c->watchDraws)c->watchDraws=[NSMutableArray array];
    // Mark 0 before the first draw, then one after each: when all of it was finished on the chip.
    if(c->watchPool&&!c->watchDraws.count)vkCmdWriteTimestamp(c->cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,c->watchPool,0);
    [c->watchDraws addObject:[NSString stringWithFormat:@"%lux%lu cut %lu,%lu %lux%lu n%lu pipe %04x%@",(unsigned long)t->w,(unsigned long)t->h,
        (unsigned long)c->watchCut.x,(unsigned long)c->watchCut.y,(unsigned long)c->watchCut.width,(unsigned long)c->watchCut.height,
        (unsigned long)n,(unsigned)((uintptr_t)(__bridge void *)p>>4)&0xffff,watchPictures(t,p,bound)]];
}
static void watchMark(TVCommand *c){
    if(c->watchPool&&c->watchDraws.count<255)vkCmdWriteTimestamp(c->cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,c->watchPool,(uint32_t)c->watchDraws.count);
}
static BOOL watchAnswer(TVResource *r,const char *what){
    BOOL idle=r->busy==0,old=watchOld;
    NSString *kind=@"buffer";
    if([r isKindOfClass:[TVTexture class]]){
        TVTexture *t=(TVTexture *)r;
        kind=[NSString stringWithFormat:@"0x%x=%ux%u",t->backing?IOSurfaceGetID((__bridge IOSurfaceRef)t->backing):0,t->w,t->h];
    }
    @synchronized([TVCommand class]){
        if(!watchAsked)watchAsked=[NSCountedSet set];
        [watchAsked addObject:[NSString stringWithFormat:@"%s %@ %s",what,kind,idle?"idle":"busy"]];
    }
    return idle&&!old;
}
// Screen-sized work, also in parts split off at an event: one line each at commit, store and after the handlers.
static NSString *watchStored(TVCommand *c,BOOL *big){
    NSMutableArray *all=[NSMutableArray array];
    for(TVBoundary *part in c->parts)if(part->outputs)[all addObjectsFromArray:part->outputs];
    if(c->writes)[all addObjectsFromArray:c->writes];
    NSString *stored=@"";
    for(TVTexture *t in all){
        if(t->w>=1000&&t->h>=600)*big=YES;
        stored=[stored stringByAppendingFormat:@" 0x%x=%ux%u",IOSurfaceGetID((__bridge IOSurfaceRef)t->backing),t->w,t->h];
    }
    return stored;
}
static void watchStage(TVCommand *c,const char *stage){
    BOOL big=NO;NSString *stored=watchStored(c,&big);
    if(big)NSLog(@"TVKMetal screen command %04x %s%@%@",(unsigned)((uintptr_t)(__bridge void *)c>>4)&0xffff,stage,stored,c->failure?@" FAILED":@"");
}
static void watchList(TVCommand *c){
    // Every command buffer counts here. The two in eight below can miss a regular pattern.
    static NSCountedSet *census;static double since;
    static unsigned hits,draws;
    @synchronized([TVCommand class]){
        hits+=c->descriptorHits;draws+=c->descriptorDraws;
        if(!census)census=[NSCountedSet set];
        BOOL big=NO;NSString *stored=watchStored(c,&big);
        [census addObject:[NSString stringWithFormat:@"%lu draws%@%@",(unsigned long)c->watchDraws.count,stored,c->failure?@" FAILED":@""]];
        double now=CACurrentMediaTime();
        if(!since)since=now;
        if(now-since>=5){
            NSMutableString *line=[NSMutableString string];
            for(NSString *k in census)[line appendFormat:@"; %lu x %@",(unsigned long)[census countForObject:k],k];
            NSLog(@"TVKMetal descriptor reuse %u of %u",hits,draws);hits=draws=0;
            NSLog(@"TVKMetal census %.1f s%@",now-since,line);
            line=[NSMutableString string];
            for(NSString *k in watchAsked)[line appendFormat:@"; %lu x %@",(unsigned long)[watchAsked countForObject:k],k];
            NSLog(@"TVKMetal asked%s%@",watchOld?" (old answers)":"",line.length?line:@" nothing");
            [watchAsked removeAllObjects];
            [census removeAllObjects];since=now;
        }
    }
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
#define watchDraw(c,t,p,n,b) ((void)0)
#define watchMark(c) ((void)0)
#define watchStage(c,s) ((void)0)
#endif
@implementation TVPipeline
- (void)dealloc{
    for(size_t k=0;k<ninner;k++)if(inner[k])vkDestroySampler(gpu,inner[k],NULL);
    if(normalized)vkDestroyPipeline(gpu,normalized,NULL);
    if(wire)vkDestroyPipeline(gpu,wire,NULL);
    if(pipeline)vkDestroyPipeline(gpu,pipeline,NULL);
    if(layout)vkDestroyPipelineLayout(gpu,layout,NULL);
    for(int i=0;i<2;i++)if(sets[i])vkDestroyDescriptorSetLayout(gpu,sets[i],NULL);
    if(vs)vkDestroyShaderModule(gpu,vs,NULL);
    if(fs)vkDestroyShaderModule(gpu,fs,NULL);
    if(pipe)tvk_m2v_free(pipe);
}
@end
@interface TVRenderState:TVPipeline<MTLRenderPipelineState>{
@public uint32_t samples; // the pass must have the same number
}
@end
@implementation TVRenderState
@end
static BOOL shader(TVKStage stage,VkShaderModule *module){
    return stage.bytes&&stage.entry&&!vkCreateShaderModule(gpu,&(VkShaderModuleCreateInfo){.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=stage.bytes,.pCode=stage.words},NULL,module);
}
static BOOL layoutFor(TVPipeline *p){
    const TVKOutput *o=p->out=tvk_m2v_output(p->pipe);
    if(!o||o->nbinding>64||o->nrange>3||o->nvb>16||o->nva>16||o->nspec>40)return NO;
    for(int f=0;f<2;f++){
        TVKStage stage=f?o->fragment:o->compute.bytes?o->compute:o->vertex;
        p->fullImage[f]=tvNeedsFullImage(stage.words,stage.bytes);
        size_t n=0;const void *data=tvk_m2v_constant_data(p->pipe,f?VK_SHADER_STAGE_FRAGMENT_BIT:o->compute.bytes?VK_SHADER_STAGE_COMPUTE_BIT:VK_SHADER_STAGE_VERTEX_BIT,&n);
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
    if(tvglIsApple(d.vertexFunction)||tvglIsApple(d.fragmentFunction)){
        id gv=tvglFunction(d.vertexFunction),gf=tvglFunction(d.fragmentFunction);
        if(!gv||(d.fragmentFunction&&!gf))return refuse(error,@"GL shader not converted");
        d=[d copy];d.vertexFunction=gv;d.fragmentFunction=gf;
    }
    TVFunction *v=(TVFunction *)d.vertexFunction,*f=(TVFunction *)d.fragmentFunction;
    MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[0];
    if(![v isKindOfClass:[TVFunction class]]||![f isKindOfClass:[TVFunction class]]||v.functionType!=MTLFunctionTypeVertex||
       f.functionType!=MTLFunctionTypeFragment||
       (d.depthAttachmentPixelFormat&&d.depthAttachmentPixelFormat!=MTLPixelFormatDepth32Float&&
        d.depthAttachmentPixelFormat!=MTLPixelFormatDepth16Unorm&&
        d.depthAttachmentPixelFormat!=MTLPixelFormatDepth32Float_Stencil8)||
       (d.stencilAttachmentPixelFormat&&(!format(d.stencilAttachmentPixelFormat)||
        (d.stencilAttachmentPixelFormat==MTLPixelFormatDepth32Float_Stencil8?
         d.depthAttachmentPixelFormat&&d.depthAttachmentPixelFormat!=d.stencilAttachmentPixelFormat:
         d.depthAttachmentPixelFormat||d.stencilAttachmentPixelFormat!=MTLPixelFormatStencil8)))||
       (d.rasterSampleCount!=1&&d.rasterSampleCount!=4)||!d.rasterizationEnabled||d.alphaToOneEnabled)
        return refuse(error,[NSString stringWithFormat:@"need vertex and fragment functions, supported colors, optional D32 or S8, one or four samples; got color %lu depth %lu stencil %lu samples %lu raster %d v %@ f %@",(unsigned long)a.pixelFormat,(unsigned long)d.depthAttachmentPixelFormat,(unsigned long)d.stencilAttachmentPixelFormat,(unsigned long)d.rasterSampleCount,d.rasterizationEnabled,v,f]);
    // The translator knows the 24-bit pair by its own Metal name.
    TVKRender r={.color=a.pixelFormat,.depth=d.depthAttachmentPixelFormat==MTLPixelFormatDepth32Float_Stencil8?
        MTLPixelFormatDepth24Unorm_Stencil8:
        // Its device list has no 16-bit depth (seen on the test Mac, 2026-12-31). The shader code is the same for both.
        d.depthAttachmentPixelFormat==MTLPixelFormatDepth16Unorm?MTLPixelFormatDepth32Float:d.depthAttachmentPixelFormat};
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
    p->samples=d.rasterSampleCount;
    uint32_t formats[8];
    for(unsigned i=0;i<8;i++)formats[i]=d.colorAttachments[i].pixelFormat;
#ifdef TVK_WATCH
    watchSampler();watchCompiling++;
    __attribute__((cleanup(watchCompiled))) unsigned previous=watchID;
    (void)previous;
    watchID=++watchNext;
    NSLog(@"TVKMetal job %u begin %@ / %@ label %@",watchID,v.name,f.name,d.label);
    watchPhase("translate",0);
#endif
    double begun=CACurrentMediaTime();size_t held[3]={watchHeap(),0,0};
    NSMutableData *vertexRows=[NSMutableData data],*fragmentRows=[NSMutableData data];
    NSMutableArray *vertexLinked=[NSMutableArray array],*fragmentLinked=[NSMutableArray array];
    TVKLinks vl,fl;
    if(!linkRows(d.vertexLinkedFunctions,vertexRows,vertexLinked,&vl,error)||
       !linkRows(d.fragmentLinkedFunctions,fragmentRows,fragmentLinked,&fl,error))return nil;
    p->pipe=tvk_m2v_render_linked(v->library->lib,v->index,v->constants.bytes,v->constants.length/sizeof(TVKConstant),&vl,
        f->library->lib,f->index,f->constants.bytes,f->constants.length/sizeof(TVKConstant),&fl,&r,formats,why);
    if(!p->pipe)return refuse(error,[NSString stringWithUTF8String:why]);
    double translated=CACurrentMediaTime();held[1]=watchHeap();
    watchPhase("layer",0);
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
      .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=p->samples,
        .alphaToCoverageEnable=d.alphaToCoverageEnabled},
      .pDepthStencilState=&(VkPipelineDepthStencilStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO},
      .pColorBlendState=&(VkPipelineColorBlendStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=p->colorCount,.pAttachments=blends},
      .pDynamicState=&(VkPipelineDynamicStateCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=sizeof(dyn)/sizeof(*dyn),.pDynamicStates=dyn}};
    Digest key={0};
    int dir=pipelineKey(&key,v,f,vertexLinked,fragmentLinked,&r,p->depth,formats,blends,
        p->samples|(d.alphaToCoverageEnabled?256:0));
#ifdef TVK_WATCH
    NSLog(@"TVKMetal made pipe %04x: %@ / %@, label %@",(unsigned)((uintptr_t)(__bridge void *)p>>4)&0xffff,d.vertexFunction.name,d.fragmentFunction.name,d.label);
#endif
    VkResult pipeResult=VK_SUCCESS;const char *pipeStep=NULL;
#ifdef TVK_WATCH
    WatchCallback saved=watchShader?watchShader(watchPhase):NULL;
#endif
    watchPhase("cache",0);
    BOOL compiled=compilePair(dir,key,ci,p,&pipeResult,&pipeStep);
#ifdef TVK_WATCH
    if(watchShader)watchShader(saved);
    watchPhase(compiled?"success":"failed",0);
#endif
    if(!compiled)return refuse(error,[NSString stringWithFormat:
        @"graphics or wireframe pipeline: %s failed with VkResult %d",pipeStep?pipeStep:"pipeline",(int)pipeResult]);
    const char *option=getenv("TVK_NORMALIZED_FS");
    if(option&&!strcmp(option,"1")){
        for(size_t k=0;k<o->npush;k++){
            TVKPush field=o->push[k];
            if(field.stages==VK_SHADER_STAGE_FRAGMENT_BIT&&field.kind==TVK_SAMPLER&&field.index<31)
                p->samplerMask|=1u<<field.index;
        }
        // Keep the original fill and wire programs even if the extra compile fails.
        // The variant is translated without linked functions.
        if(p->samplerMask&&!vl.count&&!fl.count){
            TVKPipe *variant=tvk_m2v_normalized(p->pipe,v->library->lib,v->index,
                v->constants.bytes,v->constants.length/sizeof(TVKConstant),f->library->lib,f->index,
                f->constants.bytes,f->constants.length/sizeof(TVKConstant),&r,formats,NULL);
            if(variant){
                TVKStage stage=tvk_m2v_output(variant)->fragment;
                VkShaderModule module;
                if(shader(stage,&module)){
                    VkPipelineShaderStageCreateInfo stages[]={ci.pStages[0],ci.pStages[1]};
                    stages[1].module=module;stages[1].pName=stage.entry;
                    ci.pStages=stages;
                    VkPipeline extra=VK_NULL_HANDLE;
                    if(!vkCreateGraphicsPipelines(gpu,shaderCache,1,&ci,NULL,&extra))
                        p->normalized=extra;
                    vkDestroyShaderModule(gpu,module,NULL);
                }
                tvk_m2v_free(variant);
            }
        }
    }
    double done=CACurrentMediaTime();held[2]=watchHeap();
#ifdef TVK_WATCH
    NSLog(@"TVKMetal pipe heap: %zu KiB before, translate %+ld, compile %+ld, %.0f ms",held[0]>>10,
        ((long)held[1]-(long)held[0])>>10,((long)held[2]-(long)held[1])>>10,(done-begun)*1e3);
#endif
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
@public TVCommand *cmd; BOOL ended; Slots vertex,fragment; TVPipeline *ps; uint32_t dispatchRegion[8];
    TVDescriptorSnapshot previous;
    TVTexture *fetch[8]; // per color index: the snapshot a TVK_FETCHED_COLOR field reads, set by TVRender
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
    if(b){[cmd->keep addObject:b];name(cmd,(TVResource *)b);} slot.buf[i]=(TVBuffer *)b;slot.offset[i]=o; } \
- (void)set##prefix##BufferOffset:(NSUInteger)o atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&slot.buf[i]&&o<slot.buf[i]->size-slot.buf[i]->base);slot.offset[i]=slot.buf[i]->base+o;} \
- (void)set##prefix##Bytes:(const void *)data length:(NSUInteger)n atIndex:(NSUInteger)i{ \
    VALIDATE(data&&n&&n<=4096);TVBuffer *b=inlineBytes(cmd,data,n);VALIDATE(b);[cmd->inlineData addObject:b];[self set##prefix##Buffer:b offset:b->base atIndex:i];} \
- (void)set##prefix##Texture:(id<MTLTexture>)t atIndex:(NSUInteger)i{ \
    VALIDATE(i<31&&(!t||[(id)t isKindOfClass:[TVTexture class]]));if(t){[cmd->keep addObject:t];name(cmd,(TVResource *)t);}slot.tex[i]=(TVTexture *)t;} \
- (void)set##prefix##SamplerState:(id<MTLSamplerState>)s lodMinClamp:(float)lo lodMaxClamp:(float)hi atIndex:(NSUInteger)i{ \
    (void)lo;(void)hi; /* our samplers read the first level only; Apple's OpenGL sends this form */ \
    [self set##prefix##SamplerState:s atIndex:i];} \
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
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,480},{VK_DESCRIPTOR_TYPE_SAMPLER,512},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,128}};
    if(c->descriptors){
        if(c->nfull==sizeof(c->full)/sizeof(*c->full))return NO;
        c->full[c->nfull++]=c->descriptors;c->descriptors=VK_NULL_HANDLE;
    }
    return !vkCreateDescriptorPool(gpu,&(VkDescriptorPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=128,.poolSizeCount=5,.pPoolSizes=sizes},NULL,&c->descriptors);
}
// Chunks of finished commands, for the next ones. Making or freeing one makes the chip driver wait until the
// chip is idle, and a new one is cleared first (2026-12-30: small commands took 1.5 ms where they had taken 0.7).
static NSMutableArray *spareChunks;
static TVBuffer *spareChunk(void){
    @synchronized([TVBuffer class]){
        TVBuffer *b=spareChunks.lastObject;
        if(b)[spareChunks removeObjectIdenticalTo:b];
        return b;
    }
}
// Room for n bytes in this command's chunk. A chunk is only filled forward and dies with its command,
// so nothing is rewritten while the chip may read it.
static BOOL chunkRoom(TVCommand *c,NSUInteger n,NSUInteger *at){
    size_t a=c->chunk?tvInlineAt(c->chunkUsed,n,c->chunk->size):SIZE_MAX;
    if(a==SIZE_MAX){
        c->chunk=n<=TV_INLINE_CHUNK?spareChunk():nil;c->chunkUsed=0;a=0;
        if(!c->chunk)c->chunk=buffer(n>TV_INLINE_CHUNK?n:TV_INLINE_CHUNK,NULL);
        if(!c->chunk||!c->chunk->addr)return NO;
        [(c->inlineData?:c->keep) addObject:c->chunk];
        if(!c->chunks)c->chunks=[NSMutableArray array];
        [c->chunks addObject:c->chunk];
    }
    c->chunkUsed=a+n;*at=a;
    return YES;
}
// The view ends where the bytes end, so shaders get the same bounds as from a buffer of their own.
static TVBuffer *inlineBytes(TVCommand *c,const void *data,NSUInteger n){
    NSUInteger at;
    if(!chunkRoom(c,n,&at))return nil;
    TVBuffer *b=[TVBuffer new];
    b->parent=c->chunk;b->shift=c->chunk->shift;b->buf=c->chunk->buf;b->addr=c->chunk->addr;b->map=c->chunk->map;
    b->base=at;b->size=at+n;
    memcpy((char *)b->map+at,data,n);
    return b;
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
    const BOOL compute=e->ps->out->compute.bytes!=0;
    const VkPipelineBindPoint point=compute?VK_PIPELINE_BIND_POINT_COMPUTE:VK_PIPELINE_BIND_POINT_GRAPHICS;
    TVCommand *c=e->cmd;
    TVPipeline *p=e->ps;
    const TVKOutput *o=p->out;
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
        NSUInteger room;
        if(!chunkRoom(c,need,&room))LACKS(@"no room for a shader table of %u bytes",a.minimum);
        tables[f]=(char *)c->chunk->map+room;tableAddress[f]=c->chunk->addr+room;
        tableSize[f]=need;
        memset(tables[f],0,need);
    }
    VkDescriptorImageInfo images[15]={0},samplers[16]={0};
    VkDescriptorImageInfo stores[4]={0};unsigned written=0;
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
        case TVK_DISPATCH:
            if(!compute||a.size!=sizeof e->dispatchRegion)LACKS(@"invalid compute region");
            memcpy((far?tables[f]:(char *)bytes)+at,e->dispatchRegion,a.size);
            continue;
        case TVK_ADDRESS:
            if(compute&&!b)LACKS(@"missing compute buffer %u",i);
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
        case TVK_STORAGE_IMAGE:{
            if(!compute||!t||written>=4||t->kind!=MTLTextureType2D||t->levels!=1||t->scale||
               (t->usage&&!(t->usage&MTLTextureUsageShaderWrite))||!writablePixel(t->pixel))
                LACKS(@"need a writable single-level 2D texture in compute slot %u, got %@ kind %lu levels %lu scale %u usage %lu size %lux%lu",i,t?[NSString stringWithFormat:@"format %lu",(unsigned long)t->pixel]:@"none",
                    (unsigned long)(t?t->kind:0),(unsigned long)(t?t->levels:0),(unsigned)(t?t->scale:0),(unsigned long)(t?t->usage:0),(unsigned long)(t?t->w:0),(unsigned long)(t?t->h:0));
            TVTexture *root=t;
            while(root->base)root=root->base;
            if((root->usage&&!(root->usage&MTLTextureUsageShaderWrite))||!writablePixel(root->pixel)||!trackSurface(c,t,YES))LACKS(@"incompatible storage backing %u",i);
            stores[written]=(VkDescriptorImageInfo){NULL,t->view,VK_IMAGE_LAYOUT_GENERAL};
            value=((uint64_t)((t->pixel<<16)|0xd24)<<32)|written++;
            break;}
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
        case TVK_FETCHED_COLOR:{
            // The word is the heap element itself: the shader fetches the
            // snapshot of color i through it. TVRender filled e->fetch[i]
            // with a copy of the attachment taken before this draw.
            TVTexture *t=e->fetch[i];
            if(!f||!t)LACKS(@"framebuffer fetch of color %u without a snapshot",i);
            unsigned slot=imageSlot(images_n[f]++,f);
            if(slot>=15||images[slot].imageView||!trackSurface(c,t,NO))LACKS(@"fetched color slot %u",i);
            images[slot]=(VkDescriptorImageInfo){NULL,t->view,VK_IMAGE_LAYOUT_GENERAL};
            value=slot;break;}
        default:return NO;
        }
        if(a.size>8)return NO;
        // The driver looks at named memory again when it submits. A command with unretained references keeps nothing by
        // itself, so hold those buffers here. All of Apple's OpenGL comes that way (2026-12-31).
        if(c->borrowed&&(nameKernel||nameAddress)){
            if(a.kind==TVK_ADDRESS&&b)[c->inlineData addObject:b];
            else if(a.kind==TVK_CONSTANTS)[c->inlineData addObject:p];
        }
        if(nameKernel&&compute){
            if(a.kind==TVK_ADDRESS)nameKernel(c->cb,b->addr+s->offset[i],1);
            else if(a.kind==TVK_CONSTANTS||a.kind==TVK_ZEROS||a.kind==TVK_TABLE)nameKernel(c->cb,value,0);
        }
        if(nameAddress&&!compute){
            if(a.kind==TVK_ADDRESS)nameAddress(c->cb,b?b->addr+s->offset[i]:none->addr);
            else if(a.kind==TVK_CONSTANTS||a.kind==TVK_ZEROS||a.kind==TVK_TABLE)nameAddress(c->cb,value);
        }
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
    if(written)for(unsigned i=written;i<4;i++)stores[i]=stores[0];
    // No partially-bound descriptor arrays on Tesla.
    VkDescriptorImageInfo someImage={0},someSampler={0};
    for(unsigned i=0;i<15;i++)if(images[i].imageView)someImage=images[i];
    for(unsigned i=0;i<16;i++)if(samplers[i].sampler)someSampler=samplers[i];
    for(unsigned i=0;i<15;i++)if(!images[i].imageView)images[i]=someImage;
    for(unsigned i=0;i<16;i++)if(!samplers[i].sampler)samplers[i]=someSampler;
    // Only image and sampler arrays can be rebound. Buffer offsets move between
    // draws and storage images belong to compute, so both take the fresh path.
    BOOL eligible=p->count&&!c->borrowed;
    for(size_t k=0;eligible&&k<o->nbinding;k++){
        TVKBinding a=o->bindings[k];
        eligible=(a.type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE&&a.count==15)||
                 (a.type==VK_DESCRIPTOR_TYPE_SAMPLER&&a.count==16);
    }
    BOOL reuse=eligible&&tvSameDescriptors(&e->previous,p->layout,images,samplers);
#ifdef TVK_WATCH
    if(p->count)c->descriptorDraws++;
    if(reuse)c->descriptorHits++;
#endif
    VkDescriptorSet sets[2]={0};
    if(reuse){
        memcpy(sets,e->previous.sets,sizeof sets);
    }else{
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
        for(size_t k=0;k<o->nbinding;k++){
            TVKBinding a=o->bindings[k];
            VkWriteDescriptorSet w={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[a.set],
                .dstBinding=a.binding,.descriptorCount=a.count,.descriptorType=a.type};
            VkDescriptorBufferInfo info;
            if(a.type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE&&someImage.imageView&&a.count==15)w.pImageInfo=images;
            else if(a.type==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE&&written&&a.count==4)w.pImageInfo=stores;
            else if(a.type==VK_DESCRIPTOR_TYPE_SAMPLER&&someSampler.sampler&&a.count==16)w.pImageInfo=samplers;
            else if((a.type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||a.type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)&&a.count==1&&a.buffer<31){
                Slots *s=a.stages==VK_SHADER_STAGE_FRAGMENT_BIT?&e->fragment:&e->vertex;
                TVBuffer *b=s->buf[a.buffer];
                if(!b)return NO;
                NSUInteger off=s->offset[a.buffer]&~(NSUInteger)255;
                NSUInteger len=b->size-off;
                if(a.type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&len>65536)len=65536;
                info=(VkDescriptorBufferInfo){b->buf,b->shift+off,len};w.pBufferInfo=&info;
            }else return NO;
            vkUpdateDescriptorSets(gpu,1,&w,0,NULL);
        }
        if(eligible){
            tvRememberDescriptors(&e->previous,p->layout,images,samplers);
            memcpy(e->previous.sets,sets,sizeof sets);
        }
    }
    if(p->count)vkCmdBindDescriptorSets(c->cb,point,p->layout,0,p->count,sets,0,NULL);
    for(size_t k=0;k<o->nrange;k++){
        TVKRange a=o->ranges[k];
        vkCmdPushConstants(c->cb,p->layout,a.stages,a.offset,a.size,bytes+a.offset);
    }
    if(!compute&&directBindings)directBindings(c->cb,direct);
    return YES;
}
#include "StandInPass.inc"
#include "Compute.inc"
enum{ TVPoolQueries=64 };
// A pool of visibility queries, kept by the command until the chip is done with it.
@interface TVQueries:NSObject{ @public VkQueryPool pool; } @end
@implementation TVQueries
- (void)dealloc{if(pool)vkDestroyQueryPool(gpu,pool,NULL);}
@end
@interface TVRender:TVEncoder<MTLRenderCommandEncoder>{
@public TVTexture *target,*z; VkImage targets[8]; VkFormat formats[8]; uint32_t alphaMask;
    unsigned unresolved; BOOL lines,usingNormalized;
    TVTexture *attached[8],*snap[8]; // the pass's color textures, and one snapshot texture per index
    VkRenderingAttachmentInfo passColors[8],passDepth,passStencil; uint32_t passCount,passKind; // passKind bits: 1 depth, 2 stencil
    unsigned resolving; // attachments that have a resolve texture, bits as in `unresolved`
    MTLScissorRect cut; BOOL cutSet; // the covered part of the target a snapshot must copy
    TVBuffer *results; NSMutableArray *pools; NSMutableData *offsets; BOOL counting; // Visibility.inc
    BOOL muted; // the bound pipeline is a stand-in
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
    SPAN(cmd,1);
    if(unresolved)[cmd fail:@"missing deferred store action"];
    if(!ended&&!cmd->committed){[self stopCounting];vkCmdEndRendering(cmd->cb);[self storeResults];}
    [super endEncoding];
}
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p{
    muted=[(id)p isKindOfClass:[TVRenderState class]]&&((TVRenderState *)p)->standIn;
    if(muted){ps=nil;return;}
#ifdef TVK_WATCH
    if(![(id)p isKindOfClass:[TVRenderState class]])++cmd->failedBinds;
#endif
    VALIDATE([(id)p isKindOfClass:[TVRenderState class]]&&((TVRenderState *)p)->samples==target->samples);
    usingNormalized=NO;
    ps=(TVPipeline *)p;
    VALIDATE(ps->alphaMask==alphaMask&&!memcmp(ps->colors,formats,sizeof(formats))&&ps->depth==(z?format(z->pixel):VK_FORMAT_UNDEFINED));
    [cmd->keep addObject:p];vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,lines?ps->wire:ps->pipeline);
}
- (void)setTriangleFillMode:(MTLTriangleFillMode)m{
    VALIDATE(m<=MTLTriangleFillModeLines);
    usingNormalized=NO;
    lines=m==MTLTriangleFillModeLines;
    if(ps)vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,lines?ps->wire:ps->pipeline);
}
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i{
    VALIDATE(i<8&&(unresolved&(1u<<i))&&a<=(resolving&(1u<<i)?MTLStoreActionStoreAndMultisampleResolve:MTLStoreActionStore));
    unresolved&=~(1u<<i);
}
- (void)setDepthStoreAction:(MTLStoreAction)a{
    VALIDATE((unresolved&256)&&a<=(resolving&256?MTLStoreActionStoreAndMultisampleResolve:MTLStoreActionStore));
    unresolved&=~256u;
}
#include "Stencil.inc"
#include "Visibility.inc"
// Apple's OpenGL sends this at the start of each pass, usually to turn restart off (GL's default).
// Metal and our pipelines always restart strips at the all-ones index, so a GL program that draws
// that index as a real vertex in a strip would differ. NullMoth tracks it per draw.
- (void)setPrimitiveRestartEnabled:(BOOL)on index:(NSUInteger)index{
    VALIDATE(!on||index==0xffffu||index==0xffffffffu);
}
- (void)setViewport:(MTLViewport)v{
    VALIDATE(tvViewport(v.originX,v.originY,v.width,v.height,v.znear,v.zfar,
        limits.viewportBoundsRange[0],limits.viewportBoundsRange[1],
        limits.maxViewportDimensions[0],limits.maxViewportDimensions[1]));
    vkCmdSetViewport(cmd->cb,0,1,&(VkViewport){v.originX,v.originY+v.height,v.width,-v.height,v.znear,v.zfar});
}
- (void)setScissorRect:(MTLScissorRect)s{
    VALIDATE(s.x<=target->w&&s.y<=target->h&&s.width<=target->w-s.x&&s.height<=target->h-s.y);
    vkCmdSetScissor(cmd->cb,0,1,&(VkRect2D){{s.x,s.y},{s.width,s.height}});
    cut=s;cutSet=YES;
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
// Framebuffer fetch ([[color(n)]]): the chip cannot read the target it draws
// into, so before a draw whose fragment function fetches a color, copy the
// covered part of that attachment (the scissor rect, or the whole target when
// no scissor was set) into the snapshot texture and resume the pass with
// loads. The barriers are the layer's full barrier, so the copy sees every
// earlier draw of the pass and the fetch sees the copy. A later fetch draw
// snapshots again: the attachment has changed since. Returns NO with the
// command failed when an attachment cannot be snapshotted.
- (BOOL)snapshotFetches:(uint32_t)mask{
    VkRect2D area={{0,0},{target->w,target->h}};
    if(cutSet)area=(VkRect2D){{(int32_t)cut.x,(int32_t)cut.y},{(uint32_t)cut.width,(uint32_t)cut.height}};
    for(unsigned i=0;i<8;i++){
        if(!(mask&(1u<<i)))continue;
        TVTexture *src=attached[i];
        if(!src||src->kind!=MTLTextureType2D||src->levels!=1||src->slices!=1||(src->base&&src->base->kind==MTLTextureType3D)){
            [cmd fail:[NSString stringWithFormat:@"framebuffer fetch of color %u: no plain 2D attachment to snapshot",i]];
            return NO;
        }
        TVTexture *s=snap[i];
        if(!s||s->w!=src->w||s->h!=src->h||s->pixel!=src->pixel){
            s=texture([MTLTextureDescriptor texture2DDescriptorWithPixelFormat:src->pixel
                width:src->w height:src->h mipmapped:NO]);
            if(!s){[cmd fail:@"framebuffer fetch: snapshot texture"];return NO;}
            snap[i]=s;
        }
        [(cmd->inlineData?:cmd->keep) addObject:s];name(cmd,s); // ours, so also kept by a borrowed command
        fetch[i]=s;
    }
    // A count cannot be split across two Vulkan passes.
    if(counting){[cmd fail:@"framebuffer fetch while counting visible samples"];return NO;}
    vkCmdEndRendering(cmd->cb);
    barrier(cmd->cb);
    for(unsigned i=0;i<8;i++){
        if(!(mask&(1u<<i)))continue;
        vkCmdCopyImage(cmd->cb,attached[i]->image,VK_IMAGE_LAYOUT_GENERAL,snap[i]->image,VK_IMAGE_LAYOUT_GENERAL,1,
            &(VkImageCopy){.srcSubresource=plane(attached[i],0,0),.dstSubresource=plane(snap[i],0,0),
            .srcOffset={area.offset.x,area.offset.y,0},.dstOffset={area.offset.x,area.offset.y,0},
            .extent={area.extent.width,area.extent.height,1}});
    }
    barrier(cmd->cb);
    VkRenderingAttachmentInfo resumed[8];
    for(unsigned i=0;i<8;i++){resumed[i]=passColors[i];resumed[i].loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;}
    // Stencil resumes with its own store and resolve, not the depth's (review 2027-01-01): they are two
    // attachments of the Metal pass even when they are one texture.
    VkRenderingAttachmentInfo deep=passDepth,stencil=passStencil;
    deep.loadOp=stencil.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
    vkCmdBeginRendering(cmd->cb,&(VkRenderingInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea={{0,0},{target->w,target->h}},.layerCount=1,.colorAttachmentCount=passCount,
        .pColorAttachments=resumed,.pDepthAttachment=passKind&1?&deep:NULL,
        .pStencilAttachment=passKind&2?&stencil:NULL});
    return YES;
}
- (void)draw:(MTLPrimitiveType)type start:(NSUInteger)first count:(NSUInteger)n instances:(NSUInteger)instances
     indices:(TVBuffer *)ib offset:(NSUInteger)off indexType:(MTLIndexType)it base:(NSInteger)base initial:(NSUInteger)initial
     indirect:(TVBuffer *)args at:(NSUInteger)atArgs{
    if(muted)return;
    SPAN(cmd,2);
    VALIDATE(ps&&type>=MTLPrimitiveTypeTriangle&&type<=MTLPrimitiveTypeTriangleStrip&&first<=UINT32_MAX&&
        n<=UINT32_MAX&&instances<=UINT32_MAX&&initial<=UINT32_MAX&&base>=INT32_MIN&&base<=INT32_MAX);
    if(args){
        // Metal and Vulkan use the same four/five 32-bit fields. The ICD
        // consumes them in command order, including a preceding GPU write.
        NSUInteger bytes=ib?sizeof(VkDrawIndexedIndirectCommand):sizeof(VkDrawIndirectCommand);
        VALIDATE([args isKindOfClass:[TVBuffer class]]&&!args->imported&&!(atArgs%4)&&
            atArgs<=args->size&&bytes<=args->size-atArgs);
        [cmd->keep addObject:args];name(cmd,args);
    }else if(!n||!instances)return;
    watchDraw(cmd,target,ps,n,fragment.tex);
    vkCmdSetPrimitiveTopology(cmd->cb,type==MTLPrimitiveTypeTriangle?VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    vkCmdSetPrimitiveRestartEnable(cmd->cb,ib&&type==MTLPrimitiveTypeTriangleStrip);
    for(size_t k=0;k<ps->out->nvb;k++){
        TVKVertexBinding a=ps->out->vb[k];
        TVBuffer *b=vertex.buf[a.buffer];
        VkDeviceSize at=vertex.offset[a.buffer];
        VALIDATE(b&&at<b->size);
        VkDeviceSize place=b->shift+at;vkCmdBindVertexBuffers(cmd->cb,a.binding,1,&b->buf,&place);
    }
    if(ps->normalized&&!lines){
        // Samplers can change without another setRenderPipelineState call.
        uint32_t valid=0,pixels=0;
        for(uint32_t bits=ps->samplerMask;bits;bits&=bits-1){
            unsigned i=__builtin_ctz(bits);
            TVSampler *s=fragment.samp[i];
            if(s){
                valid|=1u<<i;
                if(s->flags&1u)pixels|=1u<<i;
            }
        }
        BOOL use=tvNormalizedDraw(ps->samplerMask,valid,pixels);
        if(use!=usingNormalized){
            vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_GRAPHICS,use?ps->normalized:ps->pipeline);
            usingNormalized=use;
        }
    }
    uint32_t fetchMask=0;
    for(size_t k=0;k<ps->out->npush;k++){
        TVKPush a=ps->out->push[k];
        if(a.kind==TVK_FETCHED_COLOR&&a.stages==VK_SHADER_STAGE_FRAGMENT_BIT&&a.index<8)fetchMask|=1u<<a.index;
    }
    if(fetchMask&&![self snapshotFetches:fetchMask])return;
    VALIDATE(bindResources(self,targets,z));
    if(ib){
        NSUInteger stride=it==MTLIndexTypeUInt16?2:4;
        VALIDATE([ib isKindOfClass:[TVBuffer class]]&&it<=MTLIndexTypeUInt32&&off%stride==0&&off<ib->size&&n<=(ib->size-off)/stride);
        [cmd->keep addObject:ib];name(cmd,(TVResource *)ib);
        vkCmdBindIndexBuffer(cmd->cb,ib->buf,ib->shift+off,stride==2?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32);
        NOTE(cmd," draw i%lu x%lu",(unsigned long)n,(unsigned long)instances);
        if(args)vkCmdDrawIndexedIndirect(cmd->cb,args->buf,args->shift+atArgs,1,sizeof(VkDrawIndexedIndirectCommand));
        else vkCmdDrawIndexed(cmd->cb,n,instances,0,base,initial);
    }else if(args)vkCmdDrawIndirect(cmd->cb,args->buf,args->shift+atArgs,1,sizeof(VkDrawIndirectCommand));
    else{NOTE(cmd," draw %lu x%lu",(unsigned long)n,(unsigned long)instances);vkCmdDraw(cmd->cb,n,instances,first,initial);}
    watchMark(cmd);
}
- (void)drawPrimitives:(MTLPrimitiveType)t indirectBuffer:(id<MTLBuffer>)a indirectBufferOffset:(NSUInteger)o{
    VALIDATE(a);
    [self draw:t start:0 count:0 instances:0 indices:nil offset:0 indexType:0 base:0 initial:0 indirect:(TVBuffer *)a at:o];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexType:(MTLIndexType)it indexBuffer:(id<MTLBuffer>)b
    indexBufferOffset:(NSUInteger)off indirectBuffer:(id<MTLBuffer>)a indirectBufferOffset:(NSUInteger)o{
    VALIDATE(a&&b);
    [self draw:t start:0 count:0 instances:0 indices:(TVBuffer *)b offset:off indexType:it base:0 initial:0 indirect:(TVBuffer *)a at:o];
}
#define DRAW drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n
- (void)DRAW{[self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:1];}
- (void)DRAW instanceCount:(NSUInteger)i{[self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:i baseInstance:0];}
- (void)DRAW instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b{
    [self draw:t start:s count:n instances:i indices:nil offset:0 indexType:0 base:0 initial:b indirect:nil at:0];
}
#define INDEXED drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)it indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
- (void)INDEXED{[self drawIndexedPrimitives:t indexCount:n indexType:it indexBuffer:b indexBufferOffset:o instanceCount:1];}
- (void)INDEXED instanceCount:(NSUInteger)i{
    [self drawIndexedPrimitives:t indexCount:n indexType:it indexBuffer:b indexBufferOffset:o instanceCount:i baseVertex:0 baseInstance:0];
}
- (void)INDEXED instanceCount:(NSUInteger)i baseVertex:(NSInteger)v baseInstance:(NSUInteger)initial{
    VALIDATE(b);[self draw:t start:0 count:n instances:i indices:(TVBuffer *)b offset:o indexType:it base:v initial:initial indirect:nil at:0];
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
    if(a->levels==1||a->standIn)return;
    VALIDATE(a->aspect==VK_IMAGE_ASPECT_COLOR_BIT&&!a->backing&&blockSide(a->pixel)==1);
    [cmd->keep addObject:a];name(cmd,(TVResource *)a);
    for(unsigned l=1;l<a->levels;l++){
        barrier(cmd->cb);
        VkImageBlit b={.srcSubresource=plane(a,l-1,0),.dstSubresource=plane(a,l,0),
            .srcOffsets={{0,0,0},{mipExtent(a->w,l-1),mipExtent(a->h,l-1),mipExtent(deepOf(a),l-1)}},
            .dstOffsets={{0,0,0},{mipExtent(a->w,l),mipExtent(a->h,l),mipExtent(deepOf(a),l)}}};
        b.srcSubresource.layerCount=b.dstSubresource.layerCount=a->slices;
        NOTE(cmd," mip %u",l);
        vkCmdBlitImage(cmd->cb,a->image,VK_IMAGE_LAYOUT_GENERAL,a->image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);
    }
}
- (void)copyFromBuffer:(id<MTLBuffer>)src sourceOffset:(NSUInteger)o toBuffer:(id<MTLBuffer>)dst destinationOffset:(NSUInteger)d size:(NSUInteger)n{
    TVBuffer *a=(TVBuffer *)src,*b=(TVBuffer *)dst;
    VALIDATE([a isKindOfClass:[TVBuffer class]]&&[b isKindOfClass:[TVBuffer class]]&&n&&o<a->size&&d<b->size&&
             n<=a->size-o&&n<=b->size-d&&(a!=b||o+n<=d||d+n<=o));
    [cmd->keep addObject:a];[cmd->keep addObject:b];name(cmd,(TVResource *)a);name(cmd,(TVResource *)b);barrier(cmd->cb);
    NOTE(cmd," copy %lu",(unsigned long)n);
    vkCmdCopyBuffer(cmd->cb,a->buf,b->buf,1,&(VkBufferCopy){a->shift+o,b->shift+d,n});
}
// macOS Metal wants a multiple of four for both, as the chip's fill does.
- (void)fillBuffer:(id<MTLBuffer>)buffer range:(NSRange)range value:(uint8_t)value{
    TVBuffer *b=(TVBuffer *)buffer;
    VALIDATE([b isKindOfClass:[TVBuffer class]]&&range.length&&range.location<b->size&&
             range.length<=b->size-range.location&&!(range.location&3)&&!(range.length&3));
    [cmd->keep addObject:b];name(cmd,(TVResource *)b);barrier(cmd->cb);
    NOTE(cmd," fill %lu",(unsigned long)range.length);
    vkCmdFillBuffer(cmd->cb,b->buf,b->shift+range.location,range.length,value*0x01010101u);
}
- (void)copyFromTexture:(id<MTLTexture>)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)o
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl destinationOrigin:(MTLOrigin)d{
    TVTexture *a=(TVTexture *)src,*b=(TVTexture *)dst;
    if(([a isKindOfClass:[TVTexture class]]&&a->standIn)||([b isKindOfClass:[TVTexture class]]&&b->standIn))return;
    if(([a isKindOfClass:[TVTexture class]]&&a->scale)||([b isKindOfClass:[TVTexture class]]&&b->scale)){
        [cmd fail:@"texture blit on reduced IOSurface"];return;
    }
    // One image may be both ends, but not one level and slice of it: those could overlap (review 2027-01-01).
    VALIDATE(region(a,o,n,sl,ss)&&region(b,d,n,dl,ds)&&a->pixel==b->pixel&&
             (a->image!=b->image||a->level+sl!=b->level+dl||a->slice+ss!=b->slice+ds)&&
             trackSurface(cmd,a,NO)&&trackSurface(cmd,b,YES));
    [cmd->keep addObject:a];[cmd->keep addObject:b];name(cmd,(TVResource *)a);name(cmd,(TVResource *)b);barrier(cmd->cb);
    NOTE(cmd," image %lux%lu",(unsigned long)n.width,(unsigned long)n.height);
    vkCmdCopyImage(cmd->cb,a->image,VK_IMAGE_LAYOUT_GENERAL,b->image,VK_IMAGE_LAYOUT_GENERAL,1,&(VkImageCopy){
        .srcSubresource=plane(a,sl,ss),.dstSubresource=plane(b,dl,ds),
        .srcOffset={o.x,o.y,o.z},.dstOffset={d.x,d.y,d.z},.extent={n.width,n.height,n.depth}});
}
- (void)copyFromTexture:(id<MTLTexture>)a sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl
        toTexture:(id<MTLTexture>)b destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl
        sliceCount:(NSUInteger)slices levelCount:(NSUInteger)levels{
    TVTexture *src=(TVTexture *)a,*dst=(TVTexture *)b;
    VALIDATE([src isKindOfClass:[TVTexture class]]&&[dst isKindOfClass:[TVTexture class]]&&
        span(ss,slices,src->slices)&&span(ds,slices,dst->slices)&&
        span(sl,levels,src->levels)&&span(dl,levels,dst->levels));
    for(unsigned l=0;l<levels;l++)for(unsigned i=0;i<slices;i++){
        MTLSize n=MTLSizeMake(mipExtent(src->w,sl+l),mipExtent(src->h,sl+l),mipExtent(deepOf(src),sl+l));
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
    if([(id)t isKindOfClass:[TVTexture class]]&&((TVTexture *)t)->neutral&&!n.width)return; // nothing to copy into the neutral table
    VALIDATE(transferAt(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,pitch,YES,l,s));
}
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o sourceSize:(MTLSize)n
     toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)pitch{
    VALIDATE(transferAt(cmd,(TVTexture *)t,o,n,(TVBuffer *)b,off,row,pitch,NO,l,s));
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
    id pendingFrame; BOOL posted;
    double presented; // when this layer last showed a frame
}
- (TVTexture *)drawableImage:(MTLTextureDescriptor *)d;
@property(nonatomic,strong) id<MTLDevice> device;
@property(nonatomic) MTLPixelFormat pixelFormat;
@property(nonatomic) CGSize drawableSize;
@end
@interface TVDrawable:TVObject<CAMetalDrawable>{
@public TVLayer *surface; TVTexture *image; BOOL shown; CFTimeInterval hold,absolute;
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
    // A program may ask from two threads: without the lock both could be lent the same image (review 2027-01-01).
    @synchronized(self){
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
- (void)presentAtTime:(CFTimeInterval)time{absolute=time;[self publish];}
- (void)presentAfterMinimumDuration:(CFTimeInterval)duration{
    hold=duration;[self publish];
}
- (BOOL)publish{
    @synchronized(self){
        if(shown){problem(@"duplicate present");return NO;}
        shown=YES;
    }
    BOOL main=[NSThread isMainThread];
    double last;
    @synchronized(surface){last=surface->presented;}
    // Keep the existing one-second upper bound for both forms of pacing.
    double wait=(absolute>0?absolute:(hold>0&&last?last+hold:0))-CACurrentMediaTime();
    if(wait>0)usleep((useconds_t)((wait<1?wait:1)*1e6));
    if(main){
        static BOOL registered;
        if(!registered){registered=YES;atexit(reportTiming);}
        timing.cgimage=cgimagePath();
        if(!timing.cgimage){
            if(![self publishSurface])return NO;
            @synchronized(surface){surface->pendingFrame=nil;surface->presented=CACurrentMediaTime();}
            return YES;
        }
    }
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
    // Snapshot before releasing the drawable. A synchronous hop can deadlock
    // a main thread waiting for command completion. Bound backlog to one frame.
    if(!main){
        TVLayer *layer=surface;
        @synchronized(layer){
            layer->pendingFrame=(__bridge_transfer id)frame;
            if(layer->posted)return YES;
            layer->posted=YES;
        }
        dispatch_async(dispatch_get_main_queue(),^{
            id ready;
            @synchronized(layer){
                ready=layer->pendingFrame;layer->pendingFrame=nil;layer->posted=NO;
                if(ready)layer->presented=CACurrentMediaTime();
            }
            if(ready){
                [CATransaction begin];[CATransaction setDisableActions:YES];
                layer.contents=ready;
                [CATransaction commit];
            }
        });
        return YES;
    }
    @synchronized(surface){surface->pendingFrame=nil;surface->presented=CACurrentMediaTime();}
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
        if(!b||b->size!=bytes)b=surface->staging=allocateBuffer(bytes,NULL,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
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

// `*into` receives the single sample picture the pass resolves to, or nil.
static TVTexture *attachment(MTLRenderPassAttachmentDescriptor *a,VkRenderingAttachmentInfo *r,
                             VkResolveModeFlagBits mode,TVTexture **into){
    TVTexture *t=(TVTexture *)a.texture,*to=(TVTexture *)a.resolveTexture;
    bool store=false,resolve=false;
    *into=nil;
    BOOL solid=[t isKindOfClass:[TVTexture class]]&&t->kind==MTLTextureType3D;
    if(![t isKindOfClass:[TVTexture class]]||(a.depthPlane&&!solid)||(solid&&(a.slice||to))||a.resolveDepthPlane||a.loadAction>MTLLoadActionClear||
        !tvEnd((unsigned)a.storeAction,to!=nil,t->samples,&store,&resolve))return nil;
    if(resolve&&[to isKindOfClass:[TVTexture class]]&&to->standIn)resolve=false;
    if(resolve){
        if(![to isKindOfClass:[TVTexture class]]||to->samples>1||to->scale||to->pixel!=t->pixel)return nil;
        to=subview(to,to->pixel,MTLTextureType2D,NSMakeRange(a.resolveLevel,1),NSMakeRange(a.resolveSlice,1),YES);
        if(!to)return nil;
        *into=to;
    }
    if(t->scale)return refuse(NULL,@"render attachment on reduced IOSurface");
    t=solid?sliceView(t,a.level,a.depthPlane):
        subview(t,t->pixel,MTLTextureType2D,NSMakeRange(a.level,1),NSMakeRange(a.slice,1),YES);
    if(!t)return nil;
    *r=(VkRenderingAttachmentInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,.imageView=t->view,
        .imageLayout=VK_IMAGE_LAYOUT_GENERAL,.loadOp=a.loadAction==MTLLoadActionClear?VK_ATTACHMENT_LOAD_OP_CLEAR:
        (a.loadAction==MTLLoadActionLoad?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_DONT_CARE),
        .storeOp=store?VK_ATTACHMENT_STORE_OP_STORE:VK_ATTACHMENT_STORE_OP_DONT_CARE};
    if(resolve){
        if(t->w!=(*into)->w||t->h!=(*into)->h)return nil;
        r->resolveMode=mode;r->resolveImageView=(*into)->view;r->resolveImageLayout=VK_IMAGE_LAYOUT_GENERAL;
    }
    return t;
}
#include "Pass.inc"
@implementation TVCommand
- (instancetype)init{return [self initWithUsage:VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT];}
- (instancetype)initWithUsage:(VkCommandBufferUsageFlags)usage{
    self=[super init];if(!self)return nil;
    at[0]=CACurrentMediaTime();
    SPAN(self,0);
#ifdef TVK_WATCH
    watchBorn=at[0];
#endif
    keep=[NSMutableArray array];handlers=[NSMutableArray array];scheduled=[NSMutableArray array];presents=[NSMutableArray array];
    if(tvResult(VK_SUCCESS))return refuse(NULL,@"Vulkan device lost");
    if(tvResult(vkCreateCommandPool(gpu,&(VkCommandPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool))||
       tvResult(vkAllocateCommandBuffers(gpu,&(VkCommandBufferAllocateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
          .commandPool=pool,.commandBufferCount=1},&cb))||
       tvResult(vkBeginCommandBuffer(cb,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
          .flags=usage})))return refuse(NULL,tvResult(VK_SUCCESS)?@"Vulkan device lost":@"Vulkan command allocation");
#ifdef TVK_WATCH
    // A bottom-of-pipe timestamp serializes the 3D engine on this chip.
    const char *off=getenv("TVK_NO_DRAW_TIMESTAMPS");
    if((!off||strcmp(off,"1"))&&!vkCreateQueryPool(gpu,&(VkQueryPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,.queryType=VK_QUERY_TYPE_TIMESTAMP,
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
// The results are in place, or never will be. Before the handlers: they may ask.
- (void)settle{
    if(counted)for(TVResource *r in named)r->busy--;
    counted=NO;named=nil;
}
- (void)releaseRecording{
    if(fence)return;
    [self settle];
    [self releasePools];
    discarded=nil;
    // No fence is left here, so a command that did not fail is finished with its memory.
    @synchronized([TVBuffer class]){
        if(!spareChunks)spareChunks=[NSMutableArray array];
        for(TVBuffer *b in chunks)if(tvChunkReusable(failure!=nil,b->size,spareChunks.count))[spareChunks addObject:b];
    }
    chunks=nil;
    [keep removeAllObjects];[surfaces removeAllObjects];[writes removeAllObjects];
    [scheduled removeAllObjects];[handlers removeAllObjects];[presents removeAllObjects];
    chunk=nil;chunkUsed=0;inlineData=nil;parts=nil;scheduled=nil;handlers=nil;presents=nil;keep=nil;surfaces=nil;writes=nil;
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
- (id<MTLComputeCommandEncoder>)computeCommandEncoder{
    if(![self beginEncoder])return nil;
    TVComputeEncoder *e=[TVComputeEncoder new];e->cmd=self;return e;
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDispatchType:(MTLDispatchType)t{
    if(t!=MTLDispatchTypeSerial){[self fail:@"concurrent compute unavailable"];return nil;}
    return [self computeCommandEncoder];
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDescriptor:(MTLComputePassDescriptor *)d{
    if(!d){[self fail:@"missing compute pass descriptor"];return nil;}
    return [self computeCommandEncoderWithDispatchType:d.dispatchType];
}
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d{
    SPAN(self,1);
    if(![self beginEncoder])return nil;
    if(standInPass(d)){TVMutedRender *none=[TVMutedRender new];none->cmd=self;return (id)none;}
    TVRender *e=[TVRender new];e->cmd=self;
    if(!beginPass(self,e,d)){[self fail:@"invalid attachments or unsupported multisample/store action"];return nil;}
    if(d.visibilityResultBuffer){
        TVBuffer *b=(TVBuffer *)d.visibilityResultBuffer;
        if(![b isKindOfClass:[TVBuffer class]]){[self fail:@"foreign visibility result buffer"];vkCmdEndRendering(cb);return nil;}
        e->results=b;[keep addObject:b];name(self,b);
    }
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
- (void)presentDrawable:(id<MTLDrawable>)d atTime:(CFTimeInterval)time{
    if(!committed&&[(id)d isKindOfClass:[TVDrawable class]])((TVDrawable *)d)->absolute=time;
    [self presentDrawable:d];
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
    if(r==VK_TIMEOUT){
        // No later completion can safely reclaim an unconfirmed recording.
        (void)(__bridge_retained void *)self;
        [self fail:@"GPU fence timeout, retaining command resources"];
    }else if(r)[self fail:r==VK_ERROR_DEVICE_LOST?@"Vulkan device lost":@"Vulkan fence or submission failed"];
}
- (void)finishGPU:(VkCommandBuffer)recording{
    VkResult result=tvFinishRecording(&fence,recording);
    if(result==VK_ERROR_UNKNOWN)[self fail:@"GPU command failed, device available"];
    else [self checkResult:result];
}
- (void)submitGPU{
    if(self.error)return;
    @synchronized(device){[self checkResult:tvSubmit(cb,&fence)];}
}
#include "Queue.inc"
// A scheduled handler may itself lock the destination. Preserve the
// normal schedule on staged submissions, delay it only across direct locks.
- (void)scheduleAfterSubmit:(NSArray *)outputs{
    if(fence&&!started)for(TVTexture *t in outputs)if(t->direct||t->generation||
        (__atomic_load_n(&delayPanel,__ATOMIC_ACQUIRE)&&t->w==1280&&t->h==800)){
        @synchronized(self){started=submitting;}
        delayedSchedule=YES;
        return;
    }
    [self didSubmit];
}
- (void)completeStores:(NSArray *)outputs{
#ifdef TVK_WATCH
    ++storeSegments;
    for(TVTexture *t in outputs)if(t->direct){
        ++directStores;
        if(self.error)++failedDirect;
    }
#endif
    finishStores(self,outputs);
    if(outputs==storing)publishShown(self,writes);
    if(delayedSchedule){
        delayedSchedule=NO;
        [self announceScheduled];
    }
}
#include "EventCommands.inc"
- (void)submitPublic{
    submitting=CACurrentMediaTime();at[2]=submitting;
#ifdef TVK_WATCH
    readCost=(__typeof__(readCost)){0};
#endif
    if(presents.count){
        // An exclusive presentation runs on its caller. Drain the timer list on
        // its own queue first and use only eager stores for this command.
        __block BOOL drained=NO;
        dispatch_sync(submissions,^{drained=settleAllPictures();});
        if(!drained)[self fail:@"late store before present"];
    }
    if(!self.error)for(TVTexture *t in discarded)
        if(!settleOthers(@[t],YES)){[self fail:@"late store before discard"];break;}
    [self submitParts];
    if(surfaces.count&&!settleOthers(surfaces,NO))[self fail:@"late surface before upload"];
    if(!self.error&&!uploadSurfaces(surfaces))[self fail:@"IOSurface upload failed"];
#ifdef TVK_WATCH
    watchCpu=-(double)clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9;
#endif
    for(TVTexture *t in discarded)t->seeded=NO;
    storing=self.error?writes:storesNow(self,writes);
    if(writes.count&&!self.error){appendStores(self,cb,storing);if(!self.error)[self close];}
#ifdef TVK_WATCH
    watchUp=CACurrentMediaTime();
#endif
    at[3]=CACurrentMediaTime();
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
    [self finishGPU:cb];
    at[4]=CACurrentMediaTime();
#ifdef TVK_WATCH
    watchDone=CACurrentMediaTime();watchCpu+=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)/1e9-cpu;
#endif
    @synchronized(self){if(started)stopped=CACurrentMediaTime();}
#ifdef TVK_WATCH
    watchRan=CACurrentMediaTime();
#endif
    if(self.error)for(TVTexture *t in writes)if(t->owed)t->seeded=NO;
    if(storing.count||writes.count){
        [self completeStores:storing];
#ifdef TVK_WATCH
        reportStores(watchDone-watchUp);
#endif
    }
#ifdef TVK_WATCH
    watchRead=CACurrentMediaTime();
#endif
    if(presents.count)timing.submit+=CACurrentMediaTime()-start;
#ifdef TVK_WATCH
    if(screenClears||screenLoads||screenUndefined||presents.count||failedBinds||failedDirect)
        NSLog(@"TVKMetal frame %04x clear %u load %u undefined %u discard %u store %u draws %u bindErrors %u segments %u direct %u directErrors %u presents %u error %u",
              (unsigned)((uintptr_t)(__bridge void *)self>>4)&0xffff,screenClears,screenLoads,screenUndefined,
              screenDiscards,screenStores,(unsigned)watchDraws.count,failedBinds,storeSegments,directStores,
              failedDirect,(unsigned)presents.count,(unsigned)(self.error!=nil));
#endif
    watchStage(self,"stored");
    if(!fence)[self settle];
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
    if(!self.error)for(TVDrawable *d in presents)if(![d publish]){
        [self fail:@"present failed"];break;
    }
    @synchronized(self){state=failure?MTLCommandBufferStatusError:MTLCommandBufferStatusCompleted;}
    at[5]=CACurrentMediaTime();
    NSUInteger given=handlers.count;
    for(MTLCommandBufferHandler block in handlers)block(self);
    watchStage(self,"handled");
    // The handlers have run and the results were settled before them. What follows only logs and frees. The ticket is
    // still retired at the end, so admission counts this command until then.
    if(earlyFinish){
        [gate lock];
        finished=YES;
        [gate broadcast];
        [gate unlock];
    }
#ifdef TVK_TIMELINE // one line per command, in ms
    {
        TVTexture *t=writes.lastObject;
        TVTimeLine line={(unsigned)((uintptr_t)(__bridge void *)self>>4)&0xffff,{at[0],at[1],at[2],at[3],at[4],at[5],CACurrentMediaTime()},
            {ours[0],ours[1],ours[2]},(unsigned long)given,t?IOSurfaceGetID((__bridge IOSurfaceRef)t->backing):0,t?t->w:0,t?t->h:0,storing.count!=0};
        timeKeep(&line);
        if(notes){
            if(at[4]-at[3]>.02)NSLog(@"TVKslow %04x chip %.1f ms:%s",line.name,1e3*(at[4]-at[3]),notes);
            free(notes);notes=NULL;
        }
    }
#else
    (void)given;
#endif
#ifdef TVK_WATCH
    watchList(self);
    watchFrame(submitting-watchBorn,watchUp-submitting,watchRan-watchUp,watchRead-watchRan,CACurrentMediaTime()-watchRead);
#endif
    [self releaseRecording];
    [gate lock];
    callbackThread=nil;
    finished=YES;
    if(!tvRetire(&flights,&owner->quota,ticket))__builtin_trap();
#ifdef TVK_PRESSURE
    [retirement lock];
    retiredTickets=flights.head;
    [retirement broadcast];
    [retirement unlock];
#endif
    [gate broadcast];
    [gate unlock];
}
- (void)commitRecording{
    @synchronized(self){
        if(committed){problem(@"duplicate commit");return;}
        committed=YES;at[1]=CACurrentMediaTime();
        for(TVResource *r in named)r->busy++;
        counted=YES;
        watchStage(self,"commit");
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
    BOOL admitted=NO;
    if(recursive)admitted=!waiting&&tvAdmit(&flights,&owner->quota,present,&ticket);
    else{
        TVCaller caller={0},**link=&waiting;
        while(*link)link=&(*link)->next;
        *link=&caller;
        NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:20];
        do{
            admitted=waiting==&caller&&tvAdmit(&flights,&owner->quota,present,&ticket);
        }while(!admitted&&[gate waitUntilDate:deadline]);
        link=&waiting;
        while(*link!=&caller)link=&(*link)->next;
        *link=caller.next;
        [gate broadcast];
    }
    if(!admitted){
        [gate unlock];
        [self fail:recursive?@"recursive commit would block completion":@"command admission timeout"];
        [self settle];
        @synchronized(self){state=MTLCommandBufferStatusError;}
        // The scheduled handlers run too, and first: a program may count on both (review 2027-01-01). The flag is set
        // before them, so that one may call waitUntilScheduled.
        [gate lock];scheduledDone=YES;[gate broadcast];[gate unlock];
#ifdef TVK_PRESSURE
        inFlightWorker++;
#endif
        for(MTLCommandBufferHandler block in scheduled)block(self);
        for(MTLCommandBufferHandler block in handlers)block(self);
#ifdef TVK_PRESSURE
        inFlightWorker--;
#endif
        [self releaseRecording];
        [gate lock];
        finished=scheduledDone=stored=YES;
        [gate broadcast];
        [gate unlock];
        return;
    }
#ifdef TVK_PRESSURE
    [retirement lock];
    issuedTickets=flights.issued;
    [retirement unlock];
#endif
    if(present){
        [gate unlock];
        double start=CACurrentMediaTime();
#ifdef TVK_PRESSURE
        inFlightWorker++;
#endif
        [self submitPublic];
        timing.submit+=CACurrentMediaTime()-start;
        [self storePublic];
        [self completePublic];
#ifdef TVK_PRESSURE
        inFlightWorker--;
#endif
        return;
    }
    // Alone, without event boundaries or scheduled handlers (one that committed would be refused): the caller waits for the store anyway, so do the work here and save waking the
    // submission thread. Admission stays shut (presenting) until the completion is queued, so nothing gets in front.
    if(inlineSubmit&&!recursive&&writes.count&&!parts.count&&!scheduled.count&&flights.count==1){
        flights.presenting=1;
        [gate unlock];
        dispatch_sync(submissions,^{ // an idle serial queue runs this on the calling thread
#ifdef TVK_PRESSURE
            inFlightWorker++;
#endif
            @autoreleasepool{[self submitPublic];[self storePublic];}
#ifdef TVK_PRESSURE
            inFlightWorker--;
#endif
        });
        [gate lock];
        dispatch_async(completions,^{
#ifdef TVK_PRESSURE
            inFlightWorker++;
#endif
            @autoreleasepool{[self completePublic];}
#ifdef TVK_PRESSURE
            inFlightWorker--;
#endif
        });
        flights.presenting=0;
        [gate broadcast];
        [gate unlock];
        return;
    }
    // Enqueue under the admission lock so concurrent callers cannot invert
    // tickets. Both blocks retain self, including its pools and resource list.
    dispatch_async(submissions,^{
#ifdef TVK_PRESSURE
        inFlightWorker++;
#endif
        @autoreleasepool{
        [self submitPublic];
        // Two wrappers can alias the same IOSurface: store this one before the
        // next submission refreshes it. Not on the completion queue, where a
        // callback may be waiting for a lock that a caller of commit holds.
        BOOL early=self->writes.count!=0;
        if(early)[self storePublic];
        dispatch_async(completions,^{
#ifdef TVK_PRESSURE
            inFlightWorker++;
#endif
            @autoreleasepool{
            if(!early)[self storePublic];
            [self completePublic];
            }
#ifdef TVK_PRESSURE
            inFlightWorker--;
#endif
        });
        }
#ifdef TVK_PRESSURE
        inFlightWorker--;
#endif
    });
    [gate unlock];
}
- (BOOL)close{return [self closeRecording:cb];}
- (BOOL)closeRecording:(VkCommandBuffer)recording{
    if(lightClose)lightClose(recording);
    else vkCmdPipelineBarrier(recording,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,
        1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_HOST_READ_BIT},0,NULL,0,NULL);
    VkResult result=tvResult(vkEndCommandBuffer(recording));
    if(result)[self fail:result==VK_ERROR_DEVICE_LOST?@"Vulkan device lost":@"vkEndCommandBuffer"];
    return !failure;
}
- (BOOL)run{
    [self submitGPU];
    [self finishGPU:cb];
    return !self.error;
}
- (void)waitForCompletion:(BOOL)complete{
    @synchronized(self){if(!committed){[self fail:@"wait before commit"];return;}}
    [gate lock];
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:20];
    while(!(complete?finished:scheduledDone)&&callbackThread!=[NSThread currentThread]){
        if(![gate waitUntilDate:deadline]){
            [gate unlock];
            [self fail:@"command completion or scheduling timeout"];
            return;
        }
    }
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
// Linear allocations use the same 256-byte alignment as texel buffers
// (tvk_device.c and tvk_physical_device.c). Creation may still return nil.
- (NSUInteger)minimumLinearTextureAlignmentForPixelFormat:(MTLPixelFormat)fmt{
    return MAX(limits.minTexelBufferOffsetAlignment,texelBytes(fmt));
}
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(MTLPixelFormat)fmt{
    return [self minimumLinearTextureAlignmentForPixelFormat:fmt];
}
- (BOOL)isLowPower{return YES;}
- (BOOL)isHeadless{return NO;}
- (BOOL)isRemovable{return NO;}
- (BOOL)hasUnifiedMemory{return YES;}
- (NSUInteger)maxBufferLength{return 32*1024*1024;}
- (MTLSize)maxThreadsPerThreadgroup{return (MTLSize){512,512,64};}
- (NSUInteger)maxThreadgroupMemoryLength{return 16352;}
// Forwarded by the accelerator before its older fallback answers are installed.
- (NSUInteger)maxComputeBuffers{return 31;}
- (NSUInteger)maxComputeTextures{return 15;}
- (NSUInteger)maxComputeSamplers{return 15;}
- (BOOL)supportsCompute{return YES;}
- (NSUInteger)maxComputeThreadgroupMemory{return 16352;}
- (NSUInteger)maxComputeThreadsPerThreadgroup{return 512;}
- (BOOL)supportsTextureSampleCount:(NSUInteger)n{
    return n==1||(n==4&&(limits.framebufferColorSampleCounts&VK_SAMPLE_COUNT_4_BIT));
}
- (BOOL)supportsFamily:(MTLGPUFamily)family{return NO;}
- (BOOL)supportsFeatureSet:(MTLFeatureSet)set{return NO;}
- (BOOL)areRasterOrderGroupsSupported{return NO;}
- (BOOL)supports32BitFloatFiltering{return NO;}
- (BOOL)supports32BitMSAA{return NO;}
- (BOOL)supportsBCTextureCompression{return format(MTLPixelFormatBC1_RGBA)&&format(MTLPixelFormatBC7_RGBAUnorm);}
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
    // cpuCacheMode is a CPU-side access hint. This device has one coherent
    // memory (every resource already answers DefaultCache), so accept the
    // hint and ignore it instead of refusing the heap.
    if(!d.size||d.size>64*1024*1024||(d.type!=MTLHeapTypeAutomatic&&d.type!=MTLHeapTypePlacement)||
       (d.storageMode!=MTLStorageModePrivate&&d.storageMode!=MTLStorageModeShared))
        return refuse(NULL,@"need automatic shared or private heap");
    TVHeap *h=[TVHeap new];h->capacity=d.size;h->mode=d.storageMode;
    if(d.type==MTLHeapTypePlacement){
        h->arena=allocateBuffer(d.size,NULL,0); // places are bound to its memory
        if(!h->arena)return nil;
        h->placement=YES;h->used=d.size;
    }
    return h;
}
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    return heapOptions(o)?heapRequirements(n,nil):(MTLSizeAndAlign){0};
}
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)d{
    return heapRequirements(0,d);
}
- (id<MTLBuffer>)newBufferWithBytesNoCopy:(void *)p length:(NSUInteger)n options:(MTLResourceOptions)o
        deallocator:(void (^)(void *,NSUInteger))releaseBytes{
    // Monterey x86_64 and TVK_PAGE_SIZE use 4 KiB. Never round into another allocation.
    const char *enable=getenv("TVK_HOST_BUFFERS");
    if((enable&&!strcmp(enable,"0"))||!p||!n||n>(8u<<20)||(((uintptr_t)p|n)&4095u)||
       (o&~(MTLResourceOptions)MTLResourceHazardTrackingModeMask)||
       (o&MTLResourceHazardTrackingModeMask)==MTLResourceHazardTrackingModeMask){
        NSLog(@"TVKMetal no-copy declined length %lu options %lx aligned %d",
              (unsigned long)n,(unsigned long)o,!(((uintptr_t)p|n)&4095u));
        return nil;
    }
    TVBuffer *b=[TVBuffer new];
    if(!b)return nil;
    b->buf=importHost((__bridge const void *)b,p,n,YES);
    if(!b->buf)return refuse(NULL,@"no-copy host import failed");
    b->imported=YES;
    b->addr=vkGetBufferDeviceAddress(gpu,&(VkBufferDeviceAddressInfo){
        .sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b->buf});
    if(!b->addr)return refuse(NULL,@"no-copy missing device address");
    b->map=p;b->size=n;
    b->releaseHost=[releaseBytes copy];
#ifdef TVK_WATCH
    NSLog(@"TVKMetal no-copy imported length %lu options %lx",(unsigned long)n,(unsigned long)o);
#endif
    return b;
}
- (id<MTLCommandQueue>)newCommandQueue{return [self newCommandQueueWithMaxCommandBufferCount:TVFlightLimit];}
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)n{
    if(!n)return refuse(NULL,@"empty queue");
    TVQueue *q=[TVQueue new];
    if(q)q->quota.limit=n<TVFlightLimit?(unsigned)n:TVFlightLimit;
    return q;
}
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o{
    if(!n&&__atomic_load_n(&neutralGiven,__ATOMIC_ACQUIRE))n=NEUTRAL_BUFFER; // the empty table's staging
    // One memory for processor and chip: shared, managed and private are the same here.
    if((o&MTLResourceStorageModeMask)==MTLResourceStorageModeMemoryless)return refuse(NULL,@"memoryless buffer");
    return withMode(buffer(n,NULL),o);
}
- (id<MTLBuffer>)newBufferWithBytes:(const void *)p length:(NSUInteger)n options:(MTLResourceOptions)o{
    if(!p||(o&MTLResourceStorageModeMask)==MTLResourceStorageModeMemoryless)return refuse(NULL,@"need bytes and storage that keeps them");
    return withMode(buffer(n,p),o);
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d{return texture(d);}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d iosurface:(IOSurfaceRef)s plane:(NSUInteger)plane{
    size_t planes=s?IOSurfaceGetPlaneCount(s):0,texel=texelBytes(d.pixelFormat);
    // A plane's offset is part of the space it needs, so count from the surface's start.
    size_t start=s&&plane<planes?(size_t)((char *)IOSurfaceGetBaseAddressOfPlane(s,plane)-(char *)IOSurfaceGetBaseAddress(s)):0;
    if(!s||plane>=MAX(planes,1)||d.pixelFormat==MTLPixelFormatStencil8||blockSide(d.pixelFormat)!=1||d.textureType!=MTLTextureType2D||d.mipmapLevelCount!=1||
       (planes?IOSurfaceGetBytesPerElementOfPlane(s,plane)!=texel||IOSurfaceGetElementWidthOfPlane(s,plane)!=1||
           IOSurfaceGetElementHeightOfPlane(s,plane)!=1||d.width>IOSurfaceGetWidthOfPlane(s,plane)||
           d.height>IOSurfaceGetHeightOfPlane(s,plane)||start>=IOSurfaceGetAllocSize(s)||
           !tvPackedLayout(d.width,d.height,texel,IOSurfaceGetBytesPerRowOfPlane(s,plane),IOSurfaceGetAllocSize(s)-start)
        :IOSurfaceGetBytesPerElement(s)!=texel||IOSurfaceGetElementWidth(s)!=1||IOSurfaceGetElementHeight(s)!=1||
           d.width>IOSurfaceGetWidth(s)||d.height>IOSurfaceGetHeight(s)||
           !tvPackedLayout(d.width,d.height,texel,IOSurfaceGetBytesPerRow(s),IOSurfaceGetAllocSize(s))))
    {
        refuse(NULL,[NSString stringWithFormat:@"IOSurface %zux%zu planes %zu element %zu code %x for format %lu %lux%lu plane %lu",
            s?IOSurfaceGetWidth(s):0,s?IOSurfaceGetHeight(s):0,s?IOSurfaceGetPlaneCount(s):0,s?IOSurfaceGetBytesPerElement(s):0,
            s?IOSurfaceGetPixelFormat(s):0,(unsigned long)d.pixelFormat,(unsigned long)d.width,(unsigned long)d.height,(unsigned long)plane]);
        TVTexture *none=standInTexture(d,s);if(none)none->plane=(uint32_t)plane;
        return none;
    }
    unsigned scale=1;
    NSUInteger width=d.width,height=d.height;
    if(d.arrayLength==1&&d.sampleCount==1&&d.depth==1&&d.storageMode!=MTLStorageModeMemoryless&&
       (d.usage&MTLTextureUsageShaderRead)&&!(d.usage&~(MTLTextureUsageShaderRead|MTLTextureUsagePixelFormatView))&&
       (d.pixelFormat==MTLPixelFormatR8Unorm||d.pixelFormat==MTLPixelFormatRG8Unorm||
        d.pixelFormat==MTLPixelFormatBGRA8Unorm||d.pixelFormat==MTLPixelFormatBGRA8Unorm_sRGB))
        scale=tvReduction(width,height,texel);
    // macOS wraps one surface in several textures and uses them in one command buffer: on 2026-12-29 at
    // 08:24 it ended the first desktop login on this driver. Let them all use the first one's image.
    static NSHashTable *live;
    // Prefer an existing full image even when this read-only wrapper alone would shrink.
    @synchronized([TVTexture class]){
        for(TVTexture *b in live)if(b->backing==(__bridge id)s&&b->plane==plane&&!b->scale&&
            b->w==d.width&&b->h==d.height&&b->texel==texel){
            TVTexture *t=lend(b);
            t->pixel=d.pixelFormat;t->usage=d.usage;t->storage=d.storageMode;t->view=VK_NULL_HANDLE;t->ownsView=YES;
            if(createView(t,NO))return t;
            refuse(NULL,@"view of a shared IOSurface image");
            TVTexture *none=standInTexture(d,s);if(none)none->plane=(uint32_t)plane;
            return none;
        }
    }
    // Raising the default trades arena space for exact addressing on medium planes.
    if(scale>1){
        const char *native=getenv("TVK_NATIVE_PLANE_MIB");
        size_t limit=8;
        if(native){
            limit=!strcmp(native,"8")?8:!strcmp(native,"16")?16:4;
            if(limit==4&&strcmp(native,"4"))problem(@"invalid TVK_NATIVE_PLANE_MIB (4, 8 or 16)");
        }
        if(width*height*texel<=(limit<<20))scale=1;
    }
    if(scale>1){
        MTLTextureDescriptor *small=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:d.pixelFormat
            width:(width+scale-1)/scale height:(height+scale-1)/scale mipmapped:NO];
        small.storageMode=d.storageMode;small.usage=d.usage;d=small;
    }
    TVTexture *t=surfaceImage(d);
    if(!t){
        TVTexture *none=standInTexture(d,s); // at the size asked for, not the reduced one
        if(none){none->w=(uint32_t)width;none->h=(uint32_t)height;none->plane=(uint32_t)plane;}
        return none;
    }
    if(t&&scale>1){t->scale=scale;t->originalW=width;t->originalH=height;}
    if(t){t->backing=(__bridge id)s;t->plane=(uint32_t)plane;}
    if(t&&scale==1)@synchronized([TVTexture class]){
        if(!live)live=[NSHashTable weakObjectsHashTable];
        [live addObject:t];
    }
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
    return standInRender(renderState(d,error),d,error);
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d
        options:(MTLPipelineOption)opts reflection:(MTLAutoreleasedRenderPipelineReflection *)reflection error:(NSError **)error{
    if(reflection)*reflection=nil;
    // Apple's OpenGL asks which slot each buffer and texture of a pipeline landed in (2026-12-30).
    // 0x40000 is not in the public header; Apple's OpenGL sends it with the two info bits (0x40003 on the test Mac).
    if(opts&~(MTLPipelineOptionArgumentInfo|MTLPipelineOptionBufferTypeInfo|0x40000)){
        NSLog(@"TVKMetal render pipeline options 0x%lx refused",(unsigned long)opts);
        return standInRender(refuse(error,@"extra render pipeline options unavailable"),d,error);
    }
    id state=standInRender(renderState(d,error),d,error);
    if(state&&reflection&&opts&&!((TVPipeline *)state)->standIn){
        TVFunction *gv=tvglFunction(d.vertexFunction),*gf=tvglFunction(d.fragmentFunction); // cached
        TVReflection *v=reflectKernel(gv);
        TVReflection *f=gf?reflectKernel(gf):nil;
        if(!v||(d.fragmentFunction&&!f))return standInRender(refuse(error,@"unsupported render reflection"),d,error);
        TVReflection *both=[TVReflection new];both->args=v->args;both->fragment=f?f->args:@[];
        both->vertexData=objc_getAssociatedObject(gv,&tvglReturnKey);
        both->fragmentData=gf?objc_getAssociatedObject(gf,&tvglReturnKey):nil;
        *reflection=(MTLRenderPipelineReflection *)both;
    }
    return state;
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)err{
    return computeState(d.computeFunction,d,0,NULL,err);
}
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d completionHandler:(MTLNewComputePipelineStateCompletionHandler)done{
    NSError *err=nil;id p=[self newComputePipelineStateWithDescriptor:d error:&err];if(done)done(p,err);
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)f options:(MTLPipelineOption)o
        reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)err{
    return computeState(f,nil,o,r,err);
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o
        reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)err{
    return computeState(d.computeFunction,d,o,r,err);
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)function error:(NSError **)error{
    return computeState(function,nil,0,NULL,error);
}
- (void)newLibraryWithSource:(NSString *)src options:(MTLCompileOptions *)opts completionHandler:(MTLNewLibraryCompletionHandler)done{
    NSError *err=nil;[self newLibraryWithSource:src options:opts error:&err];if(done)done(nil,err);
}
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d error:(NSError **)error{
    // Off, the answer is the one the plug-in gave before this method existed.
    if(!linkingOn())return refuse(error,NSStringFromSelector(_cmd));
    return stitchedLibrary(d,error);
}
- (void)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d completionHandler:(MTLNewLibraryCompletionHandler)done{
    if(!linkingOn()){if(done)done(nil,problem(NSStringFromSelector(_cmd)));return;}
    NSError *err=nil;id l=stitchedLibrary(d,&err);if(done)done(l,err);
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d completionHandler:(MTLNewRenderPipelineStateCompletionHandler)done{
    NSError *err=nil;id p=[self newRenderPipelineStateWithDescriptor:d error:&err];if(done)done(p,err);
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
    NSError *err=nil;MTLRenderPipelineReflection *r=nil;
    id state=[self newRenderPipelineStateWithDescriptor:d options:opts reflection:&r error:&err];
    done(state,r,err);
}
UNSUPPORTED_ASYNC(newRenderPipelineStateWithTileDescriptor,MTLTileRenderPipelineDescriptor *,MTLNewRenderPipelineStateWithReflectionCompletionHandler)
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)f options:(MTLPipelineOption)o completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)done{
    NSError *err=nil;MTLComputePipelineReflection *r=nil;
    id p=computeState(f,nil,o,&r,&err);if(done)done(p,r,err);
}
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)done{
    NSError *err=nil;MTLComputePipelineReflection *r=nil;
    id p=computeState(d.computeFunction,d,o,&r,&err);if(done)done(p,r,err);
}
@end

#include "Hints.inc"
id<MTLDevice> TVKMetalCreateDevice(void){
#ifdef TVK_WATCH
    watchPatches();
#endif
    static dispatch_once_t once;
    dispatch_once(&once,^{if(tvk_m2v_abi()==1&&start()){device=[TVDevice new];makeBlank();}});
    return device;
}

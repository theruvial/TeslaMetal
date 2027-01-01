/* Exercise the real acquire and present entry points against a mock window
 * and binary payloads, independently of the driver or Mesa allocator. */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tvk_pixels.h"
#include "tvk_present.h"
/* What Mesa's debug utils take a named object's handle for, and write the name into. */
struct vk_device;
struct vk_object_base { struct vk_device *device; int type; char *object_name; };
#include "slots.inc"
#include "../../backend/tvk_platform.h"
#ifndef MIN2
#define MIN2(a,b) ((a)<(b)?(a):(b))
#endif
#ifndef MAX2
#define MAX2(a,b) ((a)>(b)?(a):(b))
#endif
static void set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name,value ? value : "");
#else
    if (value) setenv(name,value,1); else unsetenv(name);
#endif
}

/* Exercise the real enumeration and kind mask with one representative
 * tiled kind. The test supplies the topology, independent of IOKit. */
struct tvk_mem_type { unsigned domain, kind; };
struct tvk_physical_device {
    uint64_t vram_size, bar_size, system_size;
    unsigned heap_count, type_count;
    VkMemoryHeap heaps[2];
    VkMemoryType types[4];
    struct tvk_mem_type mem[4];
};
#define TVK_TILED_KIND_COUNT 1
static const unsigned tvk_tiled_kinds[] = { 0x70 };
#include "choose.inc"
static void check_heaps(uint64_t bytes)
{
    struct tvk_physical_device p = { .vram_size=15<<20, .bar_size=15<<20, .system_size=bytes };
    struct tvk_physical_device *pdev = &p;
#include "heaps.inc"
    assert(p.type_count == 3 + !!bytes && p.heap_count == 1 + !!bytes);
    assert(p.heaps[0].size == (15<<20) && p.heaps[0].flags == VK_MEMORY_HEAP_DEVICE_LOCAL_BIT);
    assert(tvk_memory_type_bits(&p,0x70) == 2 && p.mem[1].domain == TVK_DOMAIN_VRAM);
    assert(presentation_type(p.types,p.type_count,2) == p.type_count);
    assert(presentation_type(p.types,p.type_count,5) == 2);
    unsigned linear = tvk_memory_type_bits(&p,0);
    assert(linear == (bytes ? 13 : 5));
    assert(buffer_type_bits(&p,VK_BUFFER_USAGE_TRANSFER_DST_BIT) == linear);
    assert(buffer_type_bits(&p,VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT) == 5);
    assert(buffer_type_bits(&p,VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) == 5);
    assert(buffer_type_bits(&p,(1ull << 40) | VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 5);
    assert(image_type_bits(&p,0,VK_IMAGE_USAGE_TRANSFER_DST_BIT) == linear);
    assert(image_type_bits(&p,0,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 5);
    assert(image_type_bits(&p,0x70,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 2);
    unsigned i = presentation_type(p.types,p.type_count,linear);
    if (bytes) {
        assert(i == 3 && p.types[i].heapIndex == 1 && p.mem[i].domain == TVK_DOMAIN_SYSTEM);
        assert(p.heaps[1].size == bytes && !p.heaps[1].flags);
        assert(p.types[i].propertyFlags == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT));
    } else assert(i == 2 && p.types[i].heapIndex == 0);
}

struct vk_device { bool lost; VkAllocationCallbacks alloc; };
struct vk_queue { struct { struct vk_device *device; } base; };
struct tvk_device { struct vk_device vk; int fd; };
struct tvk_image { struct { size_t pitch; } level[1]; };
struct vk_sync { unsigned value; };
#define tvk_device_from_handle(x) ((struct tvk_device *)(x))
#define vk_device_is_lost_no_report(d) ((d)->lost)
#define vk_queue_from_handle(x) ((struct vk_queue *)(x))
#define tvk_image_from_handle(x) ((struct tvk_image *)(x))
#define vk_semaphore_from_handle(x) ((struct vk_sync *)(x))
#define vk_fence_from_handle(x) ((struct vk_sync *)(x))
#define vk_semaphore_get_active_sync(x) (x)
#define vk_fence_get_active_sync(x) (x)
#define vk_sync_signal(dev,s,v) ((s)->value=1,VK_SUCCESS)
#define vk_sync_reset(dev,s) ((s)->value=0,VK_SUCCESS)
#define vk_sync_wait(dev,s,v,f,t) ((s)->value ? VK_SUCCESS : VK_TIMEOUT)
static VkExtent2D window={2,2};
static VkResult tvk_layer_size(void *layer, VkExtent2D *out)
{
    *out=window;
    return layer ? VK_SUCCESS : VK_ERROR_SURFACE_LOST_KHR;
}
/* Direct present: which surfaces the window server holds, and a clock that only sleeping moves. */
static uint64_t ticks;
static uint64_t os_time_get_nano(void) { return ticks; }
static void usleep(unsigned us) { ticks += us * 1000ull; }
static bool held[6];
static bool *shown_surface;
static bool present_fails;
static int tvk_surface_in_use(void *surface) { return *(bool *)surface; }
static VkResult tvk_layer_present_surface(void *layer,VkExtent2D size,void *surface,int immediate)
{
    if (present_fails) return VK_ERROR_SURFACE_LOST_KHR;
    shown_surface=surface;
    return VK_SUCCESS;
}
static unsigned commits;
static VkResult tvk_layer_present(void *layer,VkExtent2D size,void *map,size_t pitch,int immediate,int bgra)
{
    if (!layer) return VK_ERROR_SURFACE_LOST_KHR;
    if (window.width != size.width) return VK_ERROR_OUT_OF_DATE_KHR;
    assert(pitch==12 && map==layer);
    assert(immediate==(commits>=100));
    assert(bgra==(commits%2));
    ++commits;
    return VK_SUCCESS;
}
#include "present.inc"

/* Creation and destruction against objects that remember which allocator made
 * them. Vulkan requires the same one to free them (review, 2026-12-28). */
struct object { struct tvk_image image; const VkAllocationCallbacks *a; };

struct tvk_device_memory { struct tvk_bo bo; const VkAllocationCallbacks *a; };
#define tvk_device_memory_from_handle(x) ((struct tvk_device_memory *)(x))
#define tvk_physical_device_to_handle(x) ((VkPhysicalDevice)(x))
static struct tvk_physical_device machine;
static unsigned live_images, live_memory, live_surfaces, live_chains, surfaces_allowed;
static const VkAllocationCallbacks *chain_owner;
static struct tvk_physical_device *tvk_device_physical(struct tvk_device *d) { (void)d; return &machine; }
static void *vk_zalloc(const VkAllocationCallbacks *a,size_t n,size_t align,int scope)
{ (void)align; (void)scope; chain_owner=a; live_chains++; return calloc(1,n); }
static void vk_free(const VkAllocationCallbacks *a,void *p)
{ assert(a==chain_owner); live_chains--; free(p); }
static VkResult tvk_CreateImage(VkDevice d,const VkImageCreateInfo *c,const VkAllocationCallbacks *a,VkImage *out)
{
    (void)d;
    struct object *o=calloc(1,sizeof(*o));
    o->image.level[0].pitch=c->extent.width*4; o->a=a; live_images++;
    *out=(VkImage)o;
    return VK_SUCCESS;
}
static void tvk_DestroyImage(VkDevice d,VkImage image,const VkAllocationCallbacks *a)
{
    (void)d;
    if (!image) return;
    assert(((struct object *)image)->a==a); live_images--; free((void *)image);
}
static void tvk_GetImageMemoryRequirements2(VkDevice d,const VkImageMemoryRequirementsInfo2 *i,VkMemoryRequirements2 *r)
{ (void)d; (void)i; r->memoryRequirements=(VkMemoryRequirements){4096,4096,8}; }
static VkResult tvk_AllocateMemory(VkDevice d,const VkMemoryAllocateInfo *i,const VkAllocationCallbacks *a,VkDeviceMemory *out)
{
    (void)d; (void)i;
    struct tvk_device_memory *m=calloc(1,sizeof(*m));
    m->a=a; live_memory++; *out=(VkDeviceMemory)m;
    return VK_SUCCESS;
}
static void tvk_FreeMemory(VkDevice d,VkDeviceMemory memory,const VkAllocationCallbacks *a)
{
    (void)d;
    if (!memory) return;
    assert(((struct tvk_device_memory *)memory)->a==a); live_memory--; free((void *)memory);
}
static VkResult tvk_BindImageMemory2(VkDevice d,uint32_t n,const VkBindImageMemoryInfo *i) { (void)d; (void)n; (void)i; return VK_SUCCESS; }
int tvk_bo_map_read(tvk_dev_t fd,struct tvk_bo *bo) { (void)fd; bo->map=&machine; return 0; }
static void *tvk_surface_new(VkExtent2D size,size_t pitch,size_t bytes,void **base)
{
    (void)size; (void)pitch; (void)bytes;
    if (live_surfaces>=surfaces_allowed) return NULL;
    live_surfaces++;
    bool *surface=calloc(1,sizeof(*surface));
    *base=surface;
    return surface;
}
static void tvk_surface_free(void *surface) { if (surface) { live_surfaces--; free(surface); } }
static unsigned live_bases;
static void vk_object_base_init(struct vk_device *d,struct vk_object_base *b,int type)
{ b->device=d; b->type=type; b->object_name=NULL; live_bases++; }
static void vk_object_base_finish(struct vk_object_base *b) { free(b->object_name); live_bases--; }
#include "alloc.inc"

static void check_creation(void)
{
    VkAllocationCallbacks own={0};
    struct tvk_device dev={0};
    struct vk_queue q={{&dev.vk}};
    struct VkSurfaceKHR_T s={&machine};
    machine.type_count=4;
    machine.types[3].propertyFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|
                                   VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    machine.mem[3].domain=TVK_DOMAIN_SYSTEM;
    set_env("TVK_PRESENT","direct");
    set_env("TVK_DIRECT_PROBED","1");
    VkSwapchainCreateInfoKHR c={.surface=&s,.minImageCount=2,.imageFormat=VK_FORMAT_B8G8R8A8_UNORM,
        .imageColorSpace=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,.imageExtent=window,.imageArrayLayers=1,
        .imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT,.preTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,.presentMode=VK_PRESENT_MODE_IMMEDIATE_KHR};
    /* How many surfaces fit, the images the application asks for, and what it gets. */
    static const struct { unsigned fit, wanted, images; bool direct; } cases[]={
        {9,2,7,true},{6,7,7,true},{5,2,6,true},{4,2,5,true},{5,7,7,false},{3,2,2,false},{0,3,3,false}};
    for (unsigned t=0;t<sizeof(cases)/sizeof(*cases);t++)
        for (unsigned custom=0;custom<2;custom++) {
            const VkAllocationCallbacks *a=custom ? &own : NULL;
            VkSwapchainKHR sc;
            surfaces_allowed=cases[t].fit;
            c.minImageCount=cases[t].wanted;
            assert(!tvk_CreateSwapchainKHR((VkDevice)&dev,&c,a,&sc));
            assert(sc->count==cases[t].images && sc->direct==cases[t].direct);
            for (unsigned i=0;i<sc->count;i++)
                assert(sc->slots[i].image && sc->slots[i].memory); /* no image without memory */
            assert(live_images==sc->count && live_memory==sc->count);
            assert(live_surfaces==(sc->direct ? sc->count-1 : 0));
            /* A program names the swapchain: the name goes into the object header, not over the fields. */
            struct vk_object_base *named=(struct vk_object_base *)sc;
            assert(named->device==&dev.vk && named->type==VK_OBJECT_TYPE_SWAPCHAIN_KHR && live_bases==1);
            named->object_name=strdup("the window's pictures");
            assert(sc->surface==&s && sc->count==cases[t].images && sc->size.width==window.width);
            /* Hold every surface so that acquire has to use all it has. */
            VkPresentInfoKHR p={.swapchainCount=1,.pSwapchains=&sc};
            uint32_t index;
            p.pImageIndices=&index;
            for (unsigned i=0;sc->direct && i+1<sc->count;i++) {
                assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,sc,UINT64_MAX,0,0,&index));
                bool *surface=sc->slots[index].surface;
                assert(surface && !tvk_QueuePresentKHR((VkQueue)&q,&p));
                *surface=true;
            }
            if (sc->direct) {
                assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,sc,UINT64_MAX,0,0,&index));
                assert(sc->slots[index].quad);
            }
            tvk_DestroySwapchainKHR((VkDevice)&dev,sc,a);
            assert(!live_images && !live_memory && !live_surfaces && !live_chains && !s.active && !live_bases);
        }
    set_env("TVK_PRESENT",NULL);
    set_env("TVK_DIRECT_PROBED",NULL);
}

int main(void)
{
    check_heaps(0);
    check_heaps(256ull << 20);
    unsigned char src[24]={1,2,3,4,5,6,7,8,0,0,0,0,9,10,11,12,13,14,15,16};
    unsigned char dst[32]={0};
    unsigned char expected[32]={3,2,1,255,7,6,5,255,[16]=11,10,9,255,15,14,13,255};
    assert(!tvk_copy_opaque(dst,16,31,src,12,2,2));
    assert(!tvk_copy_opaque(dst,16,32,src,7,2,2));
    assert(tvk_copy_opaque(dst,16,32,src,12,2,2));
    assert(!memcmp(expected,dst,32));
    memset(dst,0xcc,sizeof dst);
    assert(!tvk_copy_bgra(dst,16,31,src,12,2,2));
    assert(!tvk_copy_bgra(dst,16,32,src,7,2,2));
    assert(tvk_copy_bgra(dst,16,32,src,12,2,2));
    for (int i=0;i<32;++i)
        assert(dst[i]==(i%16<8 ? src[12*(i/16)+i%16] : 0xcc));

    struct tvk_image img={{{12}}};
    struct tvk_device dev={0};
    struct vk_queue q={{&dev.vk}};
    struct VkSurfaceKHR_T s={src};
    struct VkSwapchainKHR_T chain={.surface=&s,.size={2,2},.count=2};
    VkSwapchainKHR sc=s.active=&chain;
    struct vk_sync sem={0},fence={0};
    VkSemaphore wait=(VkSemaphore)&sem;
    uint32_t index;
    VkPresentInfoKHR p={.swapchainCount=1,.pSwapchains=&sc,.pImageIndices=&index,
        .waitSemaphoreCount=1,.pWaitSemaphores=&wait};
    VkPresentModeKHR modes[2];
    uint32_t n=0;
    assert(!tvk_GetPhysicalDeviceSurfacePresentModesKHR(NULL,&s,&n,NULL) && n==2);
    n=1;
    assert(tvk_GetPhysicalDeviceSurfacePresentModesKHR(NULL,&s,&n,modes)==VK_INCOMPLETE && n==1);
    assert(modes[0]==VK_PRESENT_MODE_FIFO_KHR);
    n=2;
    assert(!tvk_GetPhysicalDeviceSurfacePresentModesKHR(NULL,&s,&n,modes));
    assert(modes[1]==VK_PRESENT_MODE_IMMEDIATE_KHR);
    /* Direct swapchains report seven images; other surfaces three. The
     * probe variable is what turns direct on, not the request alone. */
    {
        VkSurfaceCapabilitiesKHR caps;
        set_env("TVK_PRESENT",NULL);
        set_env("TVK_DIRECT_PROBED",NULL);
        assert(!tvk_GetPhysicalDeviceSurfaceCapabilitiesKHR(NULL,&s,&caps));
        assert(caps.minImageCount==2 && caps.maxImageCount==3);
        set_env("TVK_PRESENT","direct");
        assert(!tvk_GetPhysicalDeviceSurfaceCapabilitiesKHR(NULL,&s,&caps));
        assert(caps.maxImageCount==3);
        set_env("TVK_DIRECT_PROBED","1");
        assert(!tvk_GetPhysicalDeviceSurfaceCapabilitiesKHR(NULL,&s,&caps));
        assert(caps.maxImageCount==7);
        set_env("TVK_PRESENT",NULL);
        set_env("TVK_DIRECT_PROBED",NULL);
    }
    for (unsigned i=0;i<200;i++) {
        chain.immediate=i>=100;
        chain.bgra=i%2;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,(VkFence)&fence,&index));
        assert(sem.value && fence.value && index==i%2);
        fence.value=0;
        sc->slots[index].map=src;
        sc->slots[index].image=(VkImage)&img;
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&p));
        assert(!sem.value && commits==i+1);
        assert(tvk_QueuePresentKHR((VkQueue)&q,&p)==VK_TIMEOUT);
    }
    assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index));
    /* Direct: a surface in use, or one of the two shown last, is never handed out to be written. */
    {
        struct VkSwapchainKHR_T direct={.surface=&s,.size={2,2},.count=4,.direct=true};
        VkSwapchainKHR d=&direct;
        s.active=d;
        for (unsigned i=0;i<4;i++) { direct.slots[i].surface=&held[i]; direct.slots[i].image=(VkImage)&img; }
        VkPresentInfoKHR one={.swapchainCount=1,.pSwapchains=&d,.pImageIndices=&index};
        uint32_t last=9, before=9;
        for (unsigned i=0;i<40;i++) {
            assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,d,0,wait,0,&index));
            assert(index!=last && index!=before && !held[index]);
            assert(!tvk_QueuePresentKHR((VkQueue)&q,&one) && shown_surface==&held[index]);
            before=last; last=index;
        }
        /* Every older surface held: no wait, a bounded wait, and never for ever. */
        for (unsigned i=0;i<4;i++) held[i]=true;
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,d,0,wait,0,&index)==VK_NOT_READY);
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,d,1000000,wait,0,&index)==VK_TIMEOUT);
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,d,2000000000ull,wait,0,&index)==VK_TIMEOUT);
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,d,UINT64_MAX,wait,0,&index)==VK_ERROR_SURFACE_LOST_KHR);
        /* One released: that one and no other. */
        unsigned free_one=0;
        while (free_one==last || free_one==before) free_one++;
        held[free_one]=false;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,d,0,wait,0,&index) && index==free_one);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&one));
        for (unsigned i=0;i<4;i++) held[i]=false;
        s.active=sc;
    }
    /* Six surfaces and the ordinary slot. The copy counter belongs to the
     * loop above; restore it. */
    {
        unsigned saved_commits=commits;
        struct VkSwapchainKHR_T deep={.surface=&s,.size={2,2},.count=7,.direct=true,.immediate=true};
        VkSwapchainKHR dp=&deep;
        s.active=dp;
        for (unsigned i=0;i<6;i++) { deep.slots[i].surface=&held[i]; deep.slots[i].image=(VkImage)&img; }
        deep.slots[6].quad=true; deep.slots[6].image=(VkImage)&img; deep.slots[6].map=src;
        VkImage all[8];
        n=8;
        assert(!tvk_GetSwapchainImagesKHR((VkDevice)&dev,dp,&n,all) && n==7);
        for (unsigned i=0;i<7;i++) assert(all[i]==(VkImage)&img);
        n=3;
        assert(tvk_GetSwapchainImagesKHR((VkDevice)&dev,dp,&n,all)==VK_INCOMPLETE && n==3);
        n=0;
        assert(!tvk_GetSwapchainImagesKHR((VkDevice)&dev,dp,&n,NULL) && n==7);
        VkPresentInfoKHR pone={.swapchainCount=1,.pSwapchains=&dp,.pImageIndices=&index};
        for (unsigned i=0;i<6;i++) {
            assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index==i);
            assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[i]);
        }
        /* A frame that failed was never shown: the last two stay off limits. */
        uint64_t presents=deep.presents;
        for (unsigned i=0;i<3;i++) {
            assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index<4);
            present_fails=true;
            assert(tvk_QueuePresentKHR((VkQueue)&q,&pone)==VK_ERROR_SURFACE_LOST_KHR);
            present_fails=false;
        }
        assert(deep.presents==presents);
        for (unsigned i=0;i<4;i++) held[i]=true;
        /* A poll never waits, but the free ordinary slot is an answer. */
        uint64_t before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index==6);
        assert(ticks==before && !deep.waits && deep.quad_frames==1 && !deep.stuck);
        /* With that one taken there is nothing left. */
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index)==VK_NOT_READY);
        index=6;
        deep.bgra=commits%2;
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone));
        /* A wait shorter than the grace still gets the copy, inside its budget,
         * and does not mark the chain as stuck. */
        before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,1000000,wait,0,&index) && index==6);
        assert(ticks-before>=500000 && ticks-before<=1000000 && deep.waits==1 && !deep.stuck);
        deep.bgra=commits%2;
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone));
        /* A real wait: the grace runs out at 100 ms, then the copy serves. */
        before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,UINT64_MAX,wait,0,&index) && index==6);
        assert(ticks-before>=100000000ull && ticks-before<110000000ull && deep.stuck);
        deep.bgra=commits%2;
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone));
        /* Stuck now: no second grace is paid. */
        before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,UINT64_MAX,wait,0,&index) && index==6);
        assert(ticks==before && deep.waits==2 && deep.quad_frames==4);
        deep.bgra=commits%2;
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone));
        /* A surface comes back: direct service resumes, no counters move. */
        held[1]=false;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index==1);
        assert(deep.waits==2 && deep.quad_frames==4);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[1]);
        for (unsigned i=0;i<6;i++) held[i]=false;
        s.active=sc;
        commits=saved_commits;
    }

    check_creation();
    window.width++;
    assert(tvk_QueuePresentKHR((VkQueue)&q,&p)==VK_ERROR_OUT_OF_DATE_KHR);
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_OUT_OF_DATE_KHR);
    s.layer=NULL;
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_SURFACE_LOST_KHR);
    assert(!sem.value && commits==200);
}

/* Exercise the real acquire and present entry points against a mock window
 * and binary payloads, independently of the driver or Mesa allocator. */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "tvk_pixels.h"
#include "tvk_present.h"
#include "slots.inc"
#include "../../backend/tvk_platform.h"
#ifndef MIN2
#define MIN2(a,b) ((a)<(b)?(a):(b))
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

struct vk_device { bool lost; };
struct vk_queue { struct { struct vk_device *device; } base; };
struct tvk_device { struct vk_device vk; };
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
static int tvk_surface_in_use(void *surface) { return *(bool *)surface; }
static VkResult tvk_layer_present_surface(void *layer,VkExtent2D size,void *surface,int immediate)
{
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
/* Lazy backing, as the driver promises it: the slot gains a surface and
 * stops being lazy, in the order acquire asks. Slot 4 can be refused. */
static unsigned back_attempts[7], back_order[7], back_count;
static bool back_refuse_4;
VkResult tvk_wsi_back_slot(VkDevice d, VkSwapchainKHR sc, unsigned i)
{
    (void)d;
    assert(i<7 && sc->slots[i].lazy && !sc->slots[i].surface);
    back_attempts[i]++;
    if (back_refuse_4 && i==4) return VK_ERROR_FEATURE_NOT_PRESENT;
    sc->slots[i].surface=&held[i];
    sc->slots[i].lazy=false;
    back_order[back_count++]=i;
    return VK_SUCCESS;
}
#include "present.inc"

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
    struct VkSwapchainKHR_T chain={&s,{2,2},2};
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
        struct VkSwapchainKHR_T direct={&s,{2,2},4,.direct=true};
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
    /* Direct with spare slots: seven reported, four backed, two lazy, one
     * ordinary. The copy counter belongs to the loop above; restore it. */
    {
        unsigned saved_commits=commits;
        struct VkSwapchainKHR_T deep={&s,{2,2},7,.direct=true,.immediate=true};
        VkSwapchainKHR dp=&deep;
        s.active=dp;
        for (unsigned i=0;i<4;i++) { deep.slots[i].surface=&held[i]; deep.slots[i].image=(VkImage)&img; }
        for (unsigned i=4;i<6;i++) { deep.slots[i].lazy=true; deep.slots[i].image=(VkImage)&img; }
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
        /* Show each backed surface once, then the server holds all four. */
        for (unsigned i=0;i<4;i++) {
            assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index==i);
            assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[i]);
        }
        for (unsigned i=0;i<4;i++) held[i]=true;
        /* A poll spends nothing: no wait, no surface, no fallback. */
        assert(tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index)==VK_NOT_READY);
        assert(!back_count && !deep.waits && !deep.quad_frames);
        /* A real wait: the grace runs out at 100 ms, then slot 4 is backed. */
        uint64_t before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,UINT64_MAX,wait,0,&index));
        assert(index==4 && back_count==1 && back_order[0]==4 && back_attempts[4]==1);
        assert(deep.waits==1 && deep.late_backed==1 && deep.longest_wait>=100000000ull);
        assert(ticks-before>=100000000ull);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[4]);
        held[4]=true;
        /* Stuck now: no second grace is paid. Slot 5 is backed at once. */
        before=ticks;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,UINT64_MAX,wait,0,&index));
        assert(index==5 && back_count==2 && back_order[1]==5);
        assert(deep.waits==1 && ticks-before<1000000ull);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[5]);
        held[5]=true;
        /* Nothing left to spend: the quad slot, whose present copies. */
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,UINT64_MAX,wait,0,&index));
        assert(index==6 && deep.quad_frames==1);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone));
        /* A surface comes back: direct service resumes, no counters move. */
        held[1]=false;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,dp,0,wait,0,&index) && index==1);
        assert(deep.waits==1 && deep.quad_frames==1 && back_count==2);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&pone) && shown_surface==&held[1]);
        for (unsigned i=0;i<6;i++) held[i]=false;
        s.active=sc;
        commits=saved_commits;
    }
    /* A backing the driver refuses is not retried; the next lazy slot serves. */
    {
        unsigned saved_commits=commits;
        struct VkSwapchainKHR_T deep2={&s,{2,2},7,.direct=true,.immediate=true};
        VkSwapchainKHR d2=&deep2;
        s.active=d2;
        for (unsigned i=0;i<4;i++) { deep2.slots[i].surface=&held[i]; deep2.slots[i].image=(VkImage)&img; }
        for (unsigned i=4;i<6;i++) { deep2.slots[i].lazy=true; deep2.slots[i].image=(VkImage)&img; }
        deep2.slots[6].quad=true; deep2.slots[6].image=(VkImage)&img; deep2.slots[6].map=src;
        VkPresentInfoKHR ptwo={.swapchainCount=1,.pSwapchains=&d2,.pImageIndices=&index};
        for (unsigned i=0;i<4;i++) {
            assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,d2,0,wait,0,&index) && index==i);
            assert(!tvk_QueuePresentKHR((VkQueue)&q,&ptwo) && shown_surface==&held[i]);
        }
        for (unsigned i=0;i<4;i++) held[i]=true;
        back_refuse_4=true;
        unsigned attempts4=back_attempts[4], backed_before=back_count;
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,d2,UINT64_MAX,wait,0,&index));
        assert(index==5 && back_attempts[4]==attempts4+1 && back_count==backed_before+1);
        assert(deep2.waits==1 && deep2.late_backed==1);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&ptwo) && shown_surface==&held[5]);
        held[5]=true;
        /* Slot 4 is spent: the quad slot serves and 4 is not retried. */
        assert(!tvk_AcquireNextImageKHR((VkDevice)&dev,d2,UINT64_MAX,wait,0,&index));
        assert(index==6 && back_attempts[4]==attempts4+1 && deep2.quad_frames==1);
        assert(!tvk_QueuePresentKHR((VkQueue)&q,&ptwo));
        back_refuse_4=false;
        for (unsigned i=0;i<6;i++) held[i]=false;
        s.active=sc;
        commits=saved_commits;
    }
    window.width++;
    assert(tvk_QueuePresentKHR((VkQueue)&q,&p)==VK_ERROR_OUT_OF_DATE_KHR);
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_OUT_OF_DATE_KHR);
    s.layer=NULL;
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_SURFACE_LOST_KHR);
    assert(!sem.value && commits==200);
}

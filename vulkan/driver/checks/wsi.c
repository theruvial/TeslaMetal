/* Exercise the real acquire and present entry points against a mock window
 * and binary payloads, independently of the driver or Mesa allocator. */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include "tvk_pixels.h"
#include "slots.inc"
#include "../../backend/tvk_platform.h"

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
    window.width++;
    assert(tvk_QueuePresentKHR((VkQueue)&q,&p)==VK_ERROR_OUT_OF_DATE_KHR);
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_OUT_OF_DATE_KHR);
    s.layer=NULL;
    assert(tvk_AcquireNextImageKHR((VkDevice)&dev,sc,0,wait,0,&index)==VK_ERROR_SURFACE_LOST_KHR);
    assert(!sem.value && commits==200);
}

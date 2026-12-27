/* TVK1 completes work on the CPU. Keep swapchain images mapped so WAIT
 * refreshes their shadows, then let Core Animation own an independent copy. */
#include "tvk_private.h"
#include "vk_fence.h"
#include "vk_semaphore.h"
#include "tvk_layer.h"
#include "tvk_present.h"
#include "util/os_time.h"

struct VkSurfaceKHR_T {
   void *layer;
   VkSwapchainKHR active;
};
struct slot {
   VkImage image;
   VkDeviceMemory memory;
   void *map;
   bool acquired;
};
struct VkSwapchainKHR_T {
   VkSurfaceKHR surface;
   VkExtent2D size;
   uint32_t count, cursor;
   struct slot slots[3];
   bool immediate, bgra;
};

static VkResult
surface_create(VkInstance instance, const void *object, bool view,
               const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
   if (!a) a = &tvk_instance_from_handle(instance)->vk.alloc;
   VkSurfaceKHR s = vk_zalloc(a, sizeof(*s), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
   s->layer = tvk_layer_open(object, view);
   if (!s->layer) {
      vk_free(a, s);
      return VK_ERROR_INITIALIZATION_FAILED;
   }
   *out = s;
   return VK_SUCCESS;
}

VkResult
tvk_CreateMacOSSurfaceMVK(VkInstance i, const VkMacOSSurfaceCreateInfoMVK *c,
                          const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
   return surface_create(i, c->pView, true, a, out);
}

VkResult
tvk_CreateMetalSurfaceEXT(VkInstance i, const VkMetalSurfaceCreateInfoEXT *c,
                          const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
   return surface_create(i, c->pLayer, false, a, out);
}

void
tvk_DestroySurfaceKHR(VkInstance i, VkSurfaceKHR s, const VkAllocationCallbacks *a)
{
   if (!s) return;
   tvk_layer_close(s->layer);
   vk_free(a ? a : &tvk_instance_from_handle(i)->vk.alloc, s);
}

VkResult
tvk_GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice p, uint32_t family,
                                       VkSurfaceKHR s, VkBool32 *ok)
{
   *ok = family == 0;
   VkExtent2D size;
   return tvk_layer_size(s->layer, &size);
}

VkResult
tvk_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice p, VkSurfaceKHR s,
                                           VkSurfaceCapabilitiesKHR *caps)
{
   *caps = (VkSurfaceCapabilitiesKHR){
      .minImageCount = 2, .maxImageCount = 3,
      .minImageExtent = {1,1}, .maxImageExtent = {8192,8192},
      .maxImageArrayLayers = 1,
      .supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
   };
   return tvk_layer_size(s->layer, &caps->currentExtent);
}

VkResult
tvk_GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice p, VkSurfaceKHR s,
                                      uint32_t *n, VkSurfaceFormatKHR *formats)
{
   uint32_t count = tvk_quad_enabled() ? 2 : 1;
   if (formats && !*n) return VK_INCOMPLETE;
   if (formats) *formats = (VkSurfaceFormatKHR){
      VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
   if (formats && *n < count) return VK_INCOMPLETE;
   if (formats && count == 2) formats[1] = (VkSurfaceFormatKHR){
      VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
   *n = count;
   return VK_SUCCESS;
}

VkResult
tvk_GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice p, VkSurfaceKHR s,
                                           uint32_t *n, VkPresentModeKHR *modes)
{
   if (!modes) {
      *n = 2;
      return VK_SUCCESS;
   }
   if (*n) modes[0] = VK_PRESENT_MODE_FIFO_KHR;
   if (*n < 2) return VK_INCOMPLETE;
   modes[1] = VK_PRESENT_MODE_IMMEDIATE_KHR;
   *n = 2;
   return VK_SUCCESS;
}

void
tvk_DestroySwapchainKHR(VkDevice d, VkSwapchainKHR sc, const VkAllocationCallbacks *a)
{
   if (!sc) return;
   if (sc->surface->active == sc) sc->surface->active = NULL;
   for (unsigned i = 0; i < sc->count; ++i) {
      tvk_DestroyImage(d, sc->slots[i].image, a);
      tvk_FreeMemory(d, sc->slots[i].memory, a);
   }
   vk_free(a ? a : &tvk_device_from_handle(d)->vk.alloc, sc);
}

/* Prefer coherent cached RAM. Retain the legacy read-only arena path
 * on 1.0/1.1 and whenever the kernel declines system DMA. */
static unsigned
presentation_type(const VkMemoryType *types, unsigned count, uint32_t bits)
{
   unsigned fallback = count;
   for (unsigned i = 0; i < count; ++i) {
      VkMemoryPropertyFlags flags = types[i].propertyFlags;
      if (!(bits & (1u << i)) || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
          !(flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) continue;
      if (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) return i;
      if (fallback == count) fallback = i;
   }
   return fallback;
}

static VkResult
allocate_slot(VkDevice d, const VkSwapchainCreateInfoKHR *c,
              const VkAllocationCallbacks *a, struct slot *slot)
{
   VkImageCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D, .format = c->imageFormat,
      .extent = {c->imageExtent.width,c->imageExtent.height,1},
      .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_LINEAR, .usage = c->imageUsage,
   };
   VkResult r = tvk_CreateImage(d, &info, a, &slot->image);
   if (r) return r;
   VkMemoryRequirements2 req = { VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2 };
   tvk_GetImageMemoryRequirements2(d, &(VkImageMemoryRequirementsInfo2){
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
      .image = slot->image }, &req);
   struct tvk_physical_device *p = tvk_device_physical(tvk_device_from_handle(d));
   unsigned t = presentation_type(p->types, p->type_count, req.memoryRequirements.memoryTypeBits);
   if (t == p->type_count || (c->imageFormat == VK_FORMAT_B8G8R8A8_UNORM &&
       p->mem[t].domain != TVK_DOMAIN_SYSTEM)) return VK_ERROR_FEATURE_NOT_PRESENT;
   r = tvk_AllocateMemory(d, &(VkMemoryAllocateInfo){
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.memoryRequirements.size, .memoryTypeIndex = t }, a, &slot->memory);
   if (r) return r;
   r = tvk_BindImageMemory2(d, 1, &(VkBindImageMemoryInfo){
      .sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO,
      .image = slot->image, .memory = slot->memory });
   if (r) return r;
   /* Only the GPU writes this private image. A CPU read grant avoids
    * allocating the kext's before-image and scanning it for CPU edits. */
   struct tvk_bo *bo = &tvk_device_memory_from_handle(slot->memory)->bo;
   if (tvk_bo_map_read(tvk_device_from_handle(d)->fd, bo))
      return VK_ERROR_MEMORY_MAP_FAILED;
   slot->map = bo->map;
   return VK_SUCCESS;
}

VkResult
tvk_CreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR *c,
                       const VkAllocationCallbacks *a, VkSwapchainKHR *out)
{
   VkSurfaceKHR s = c->surface;
   if (s->active != c->oldSwapchain) return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
   s->active = NULL; /* The old chain retires even if allocation fails. */
   VkSurfaceCapabilitiesKHR caps;
   struct tvk_device *dev = tvk_device_from_handle(d);
   VkResult r = tvk_GetPhysicalDeviceSurfaceCapabilitiesKHR(
      tvk_physical_device_to_handle(tvk_device_physical(dev)),s,&caps);
   if (r) return r;
   if (!c->imageExtent.width || !c->imageExtent.height ||
       c->imageExtent.width != caps.currentExtent.width ||
       c->imageExtent.height != caps.currentExtent.height) return VK_ERROR_OUT_OF_DATE_KHR;
   bool bgra = c->imageFormat == VK_FORMAT_B8G8R8A8_UNORM && tvk_quad_enabled() &&
               c->imageUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT;
   if (c->minImageCount < 2 || c->minImageCount > 3 || c->flags ||
       c->imageArrayLayers != 1 || (!bgra && c->imageFormat != VK_FORMAT_R8G8B8A8_UNORM) ||
       c->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
       (c->presentMode != VK_PRESENT_MODE_FIFO_KHR && c->presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR) ||
       c->compositeAlpha != VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ||
       c->preTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ||
       (c->imageUsage & ~caps.supportedUsageFlags)) return VK_ERROR_INITIALIZATION_FAILED;
   VkSwapchainKHR sc = vk_zalloc(a ? a : &dev->vk.alloc, sizeof(*sc), 8,
                                 VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!sc) return VK_ERROR_OUT_OF_HOST_MEMORY;
   sc->surface = s;
   sc->size = c->imageExtent;
   sc->immediate = c->presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR;
   sc->bgra = bgra;
   sc->count = c->minImageCount;
   for (unsigned i = 0; i < sc->count; ++i) {
      r = allocate_slot(d,c,a,&sc->slots[i]);
      if (r) {
         tvk_DestroySwapchainKHR(d,sc,a);
         return r;
      }
   }
   *out = s->active = sc;
   return VK_SUCCESS;
}

VkResult
tvk_GetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR sc, uint32_t *n, VkImage *images)
{
   *n = images ? MIN2(*n,sc->count) : sc->count;
   if (images)
      for (unsigned i = 0; i < *n; ++i) images[i] = sc->slots[i].image;
   return *n < sc->count ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult
tvk_AcquireNextImageKHR(VkDevice d, VkSwapchainKHR sc, uint64_t timeout,
                        VkSemaphore sem, VkFence fence, uint32_t *index)
{
   struct vk_device *dev = &tvk_device_from_handle(d)->vk;
   if (vk_device_is_lost_no_report(dev)) return VK_ERROR_DEVICE_LOST;
   if (sc->surface->active != sc) return VK_ERROR_OUT_OF_DATE_KHR;
   VkExtent2D size;
   VkResult r = tvk_layer_size(sc->surface->layer, &size);
   if (r) return r;
   if (size.width != sc->size.width || size.height != sc->size.height)
      return VK_ERROR_OUT_OF_DATE_KHR;
   for (unsigned i = 0; i < sc->count; ++i) {
      unsigned k = (sc->cursor + i) % sc->count;
      if (sc->slots[k].acquired) continue;
      if (sem) r = vk_sync_signal(dev, vk_semaphore_get_active_sync(vk_semaphore_from_handle(sem)), 0);
      if (!r && fence) r = vk_sync_signal(dev, vk_fence_get_active_sync(vk_fence_from_handle(fence)), 0);
      if (r) return r;
      sc->slots[k].acquired = true;
      sc->cursor = (k+1) % sc->count;
      *index = k;
      return VK_SUCCESS;
   }
   /* Only possible with every image held by the caller. Present is synchronous. */
   return timeout ? VK_TIMEOUT : VK_NOT_READY;
}

VkResult
tvk_AcquireNextImage2KHR(VkDevice d, const VkAcquireNextImageInfoKHR *c, uint32_t *index)
{
   if (c->deviceMask != 1) return VK_ERROR_FEATURE_NOT_PRESENT;
   return tvk_AcquireNextImageKHR(d,c->swapchain,c->timeout,c->semaphore,c->fence,index);
}

VkResult
tvk_QueuePresentKHR(VkQueue q, const VkPresentInfoKHR *p)
{
   struct vk_device *dev = vk_queue_from_handle(q)->base.device;
   if (vk_device_is_lost_no_report(dev)) return VK_ERROR_DEVICE_LOST;
   for (unsigned i = 0; i < p->waitSemaphoreCount; ++i) {
      struct vk_sync *sync = vk_semaphore_get_active_sync(vk_semaphore_from_handle(p->pWaitSemaphores[i]));
      VkResult r = vk_sync_wait(dev,sync,0,VK_SYNC_WAIT_COMPLETE,UINT64_MAX);
      if (!r) r = vk_sync_reset(dev,sync);
      if (r) return r;
   }
   VkResult result = VK_SUCCESS;
   for (unsigned i = 0; i < p->swapchainCount; ++i) {
      VkSwapchainKHR sc = p->pSwapchains[i];
      unsigned k = p->pImageIndices[i];
      VkResult r = VK_ERROR_OUT_OF_DATE_KHR;
      if (k < sc->count && sc->slots[k].acquired) {
         struct slot *slot = &sc->slots[k];
         struct tvk_image *img = tvk_image_from_handle(slot->image);
         r = tvk_layer_present(sc->surface->layer,sc->size,slot->map,img->level[0].pitch,sc->immediate,sc->bgra);
         slot->acquired = false;
      }
      if (p->pResults) p->pResults[i] = r;
      if (!result || r == VK_ERROR_SURFACE_LOST_KHR) result = r;
   }
   return result;
}

VkResult
tvk_GetDeviceGroupPresentCapabilitiesKHR(VkDevice d, VkDeviceGroupPresentCapabilitiesKHR *caps)
{
   memset(caps->presentMask,0,sizeof(caps->presentMask));
   caps->presentMask[0] = 1;
   caps->modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
   return VK_SUCCESS;
}

VkResult
tvk_GetDeviceGroupSurfacePresentModesKHR(VkDevice d, VkSurfaceKHR surface,
                                        VkDeviceGroupPresentModeFlagsKHR *modes)
{
   *modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
   return VK_SUCCESS;
}

VkResult
tvk_GetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice p, VkSurfaceKHR surface,
                                         uint32_t *n, VkRect2D *rects)
{
   VkExtent2D size;
   VkResult r = tvk_layer_size(surface->layer,&size);
   if (r) return r;
   if (rects && !*n) return VK_INCOMPLETE;
   if (rects) *rects = (VkRect2D){{0,0},size};
   *n = 1;
   return VK_SUCCESS;
}

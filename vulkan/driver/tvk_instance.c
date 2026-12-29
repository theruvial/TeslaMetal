/*
 * Instancia Vulkan del driver «tesla».
 * SPDX-License-Identifier: MIT
 */
#include "tvk_private.h"

#include "util/build_id.h"
#include "util/u_debug.h"
#include "vulkan/wsi/wsi_common.h"

VKAPI_ATTR VkResult VKAPI_CALL
tvk_EnumerateInstanceVersion(uint32_t *pApiVersion)
{
   *pApiVersion = VK_MAKE_API_VERSION(0, 1, 3, VK_HEADER_VERSION);
   return VK_SUCCESS;
}

static const struct vk_instance_extension_table instance_extensions = {
#ifdef VK_USE_PLATFORM_MACOS_MVK
   .KHR_surface = true,
   .MVK_macos_surface = true,
   .EXT_metal_surface = true,
#elif defined(TVK_USE_WSI_PLATFORM)
   .KHR_get_surface_capabilities2 = true,
   .KHR_surface = true,
   .EXT_swapchain_colorspace = true,
#endif
#ifdef VK_USE_PLATFORM_WAYLAND_KHR
   .KHR_wayland_surface = true,
#endif
#ifdef VK_USE_PLATFORM_XCB_KHR
   .KHR_xcb_surface = true,
#endif
#ifdef VK_USE_PLATFORM_XLIB_KHR
   .KHR_xlib_surface = true,
#endif
   .KHR_get_physical_device_properties2 = true,
   .KHR_external_memory_capabilities = true,
   .KHR_external_fence_capabilities = true,
   .KHR_external_semaphore_capabilities = true,
   .KHR_device_group_creation = true,
   .EXT_debug_report = true,
   .EXT_debug_utils = true,
};

VKAPI_ATTR VkResult VKAPI_CALL
tvk_EnumerateInstanceLayerProperties(uint32_t *pPropertyCount, VkLayerProperties *pProperties)
{
   *pPropertyCount = 0;
   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
tvk_EnumerateInstanceExtensionProperties(const char *pLayerName,
                                         uint32_t *pPropertyCount,
                                         VkExtensionProperties *pProperties)
{
   if (pLayerName)
      return vk_error(NULL, VK_ERROR_LAYER_NOT_PRESENT);

   return vk_enumerate_instance_extension_properties(&instance_extensions,
                                                     pPropertyCount, pProperties);
}

VKAPI_ATTR VkResult VKAPI_CALL
tvk_CreateInstance(const VkInstanceCreateInfo *pCreateInfo,
                   const VkAllocationCallbacks *pAllocator,
                   VkInstance *pInstance)
{
   if (pAllocator == NULL)
      pAllocator = vk_default_allocator();

   struct tvk_instance *instance =
      vk_zalloc(pAllocator, sizeof(*instance), 8, VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);
   if (!instance)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   struct vk_instance_dispatch_table dispatch_table;
   vk_instance_dispatch_table_from_entrypoints(&dispatch_table,
                                               &tvk_instance_entrypoints, true);

   VkResult result = vk_instance_init(&instance->vk, &instance_extensions,
                                      &dispatch_table, pCreateInfo, pAllocator);
   if (result != VK_SUCCESS) {
      vk_free(pAllocator, instance);
      return result;
   }

#ifdef __APPLE__
   /* macOS has no DRM devices for Mesa to walk: enumerate through the platform
    * backend instead (iokit-backend README item 1). */
   instance->vk.physical_devices.enumerate = tvk_enumerate_physical_devices;
#endif
   instance->vk.physical_devices.destroy = tvk_physical_device_destroy;

   const struct build_id_note *note = build_id_find_nhdr_for_addr(tvk_CreateInstance);
   /* Mach-O LC_UUID is 16 bytes. The instance starts zeroed. */
   if (note && build_id_length(note) >= VK_UUID_SIZE)
      memcpy(instance->driver_build_sha, build_id_data(note), VK_UUID_SIZE);

   /* Cache ABI 2 includes an optional direct constant variant. */
   instance->driver_build_sha[0] ^= 2;
   *pInstance = tvk_instance_to_handle(instance);
   return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL
tvk_DestroyInstance(VkInstance _instance, const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(tvk_instance, instance, _instance);
   if (!instance)
      return;

   vk_instance_finish(&instance->vk);
   vk_free(&instance->vk.alloc, instance);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
tvk_GetInstanceProcAddr(VkInstance _instance, const char *pName)
{
   VK_FROM_HANDLE(tvk_instance, instance, _instance);
   return vk_instance_get_proc_addr(instance ? &instance->vk : NULL,
                                    &tvk_instance_entrypoints, pName);
}

PUBLIC VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr(VkInstance instance, const char *pName)
{
   return tvk_GetInstanceProcAddr(instance, pName);
}

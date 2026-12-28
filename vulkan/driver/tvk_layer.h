/* Main-thread presentation bridge. No AppKit objects in Mesa headers. */
#pragma once
#include <vulkan/vulkan_core.h>
void *tvk_layer_open(const void *object, int is_view);
void tvk_layer_close(void *layer);
VkResult tvk_layer_size(void *layer, VkExtent2D *size);
VkResult tvk_layer_publish(void *layer, VkExtent2D size, const unsigned char *map, size_t pitch,
                           int immediate, int bgra, uint64_t ns[5]);
VkResult tvk_layer_present(void *layer, VkExtent2D size, const unsigned char *map, size_t pitch, int immediate,int bgra);
/* TVK_PRESENT=direct: surfaces the chip writes itself. tvk_surface_new gives NULL unless the surface
 * has exactly this pitch, at least this many bytes and a page aligned address. */
void *tvk_surface_new(VkExtent2D size, size_t pitch, size_t bytes, void **base);
int tvk_surface_in_use(void *surface);
void tvk_surface_free(void *surface);
VkResult tvk_layer_present_surface(void *layer, VkExtent2D size, void *surface, int immediate);

/* Main-thread presentation bridge. No AppKit objects in Mesa headers. */
#pragma once
#include <vulkan/vulkan_core.h>
void *tvk_layer_open(const void *object, int is_view);
void tvk_layer_close(void *layer);
VkResult tvk_layer_size(void *layer, VkExtent2D *size);
VkResult tvk_layer_publish(void *layer, VkExtent2D size, const unsigned char *map, size_t pitch,
                           int immediate, int bgra, uint64_t ns[5]);
VkResult tvk_layer_present(void *layer, VkExtent2D size, const unsigned char *map, size_t pitch, int immediate,int bgra);

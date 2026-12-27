/* Direct ICD tests, adapted from tesla-vulkan pruebas/comun.h and copia.c.
 * The target only has CLT, with no loader or shader compiler. Resolve each
 * stage as needed so even an incomplete ICD can report the first failure.
 * SPDX-License-Identifier: MIT */
#pragma once
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dlfcn.h>


#define INSTANCE(X) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
    X(CreateDevice) X(GetDeviceProcAddr) X(DestroyInstance)
#define DEVICE(X) X(GetDeviceQueue) X(DestroyDevice)
#define COPY(X) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(FreeCommandBuffers) X(CmdCopyBuffer) \
    X(CmdPipelineBarrier) X(CreateFence) X(DestroyFence) X(WaitForFences) X(QueueSubmit) \
    X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) \
    X(MapMemory) X(UnmapMemory) X(DestroyBuffer) X(FreeMemory)
#define CLEAR(X) X(CreateImage) X(GetImageMemoryRequirements) X(BindImageMemory) \
    X(CreateImageView) X(CreateRenderPass) X(CreateFramebuffer) X(CmdBeginRenderPass) \
    X(CmdEndRenderPass) X(CmdCopyImageToBuffer) X(DestroyFramebuffer) X(DestroyRenderPass) \
    X(DestroyImageView) X(DestroyImage)
#define DRAW(X) X(CreateShaderModule) X(CreateGraphicsPipelines) X(CreatePipelineLayout) \
    X(CmdBindPipeline) X(CmdBindVertexBuffers) X(CmdDraw) X(DestroyShaderModule) \
    X(DestroyPipelineLayout) X(DestroyPipeline)
#define DECLARE(name) static PFN_vk##name vk##name;
DECLARE(CreateInstance)
INSTANCE(DECLARE)
DEVICE(DECLARE)
COPY(DECLARE)
CLEAR(DECLARE)
DRAW(DECLARE)
#ifndef EXTRA_INSTANCE
#define EXTRA_INSTANCE(X)
#endif
#ifndef EXTRA_DEVICE
#define EXTRA_DEVICE(X)
#endif
EXTRA_INSTANCE(DECLARE)
EXTRA_DEVICE(DECLARE)

static VkInstance instance;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties memory;
static VkPhysicalDevice pd;
static PFN_vkGetInstanceProcAddr gipa;
#define REQUIRE(test, label) do { if (!(test)) fail(label, -1, __LINE__); } while (0)
#define VK(name, ...) do { VkResult rc_ = vk##name(__VA_ARGS__); \
    if (rc_ != VK_SUCCESS) fail("vk" #name, rc_, __LINE__); } while (0)
#define FROM_INSTANCE(name) vk##name = (PFN_vk##name)gipa(instance, "vk" #name); \
    REQUIRE(vk##name, "lookup vk" #name);
#define FROM_DEVICE(name) vk##name = (PFN_vk##name)vkGetDeviceProcAddr(dev, "vk" #name); \
    REQUIRE(vk##name, "lookup vk" #name);

static void start(void)
{
    void *lib = dlopen("./build/libvulkan_tesla.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        fprintf(stderr, "%s\n", dlerror());
        fail("dlopen", -1, __LINE__);
    }
    gipa =
        (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
    REQUIRE(gipa, "vk_icdGetInstanceProcAddr");
    FROM_INSTANCE(CreateInstance)
    VK(CreateInstance, &(VkInstanceCreateInfo){
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
#ifdef LIVE_WINDOW
        .enabledExtensionCount = 2,
        .ppEnabledExtensionNames = (const char *[]){"VK_KHR_surface","VK_MVK_macos_surface"},
#endif
        .pApplicationInfo = &(VkApplicationInfo){
            .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 }
    }, NULL, &instance);
    INSTANCE(FROM_INSTANCE)
    EXTRA_INSTANCE(FROM_INSTANCE)
    uint32_t n = 1;
    VK(EnumeratePhysicalDevices, instance, &n, &pd);
    REQUIRE(n == 1, "one physical device");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(pd, &props);
    REQUIRE(props.vendorID == 0x10de && props.deviceID == 0x08a0, "PCI ID");
    VkQueueFamilyProperties family;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, &family);
    REQUIRE(n && family.queueCount && (family.queueFlags & VK_QUEUE_GRAPHICS_BIT), "graphics queue 0");
    vkGetPhysicalDeviceMemoryProperties(pd, &memory);
    VK(CreateDevice, pd, &(VkDeviceCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
#ifdef LIVE_WINDOW
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = (const char *[]){"VK_KHR_swapchain"},
#endif
        .pQueueCreateInfos = &(VkDeviceQueueCreateInfo){
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
            .pQueuePriorities = &(float){1.0f} }
    }, NULL, &dev);
    DEVICE(FROM_DEVICE)
    EXTRA_DEVICE(FROM_DEVICE)
#ifdef LIVE_WINDOW
    COPY(FROM_DEVICE)
    CLEAR(FROM_DEVICE)
    DRAW(FROM_DEVICE)
#endif
    vkGetDeviceQueue(dev, 0, 0, &queue);
    REQUIRE(queue, "vkGetDeviceQueue");
}

static VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags)
{
    uint32_t t = 0;
    for (; t < memory.memoryTypeCount; ++t) {
        if ((req.memoryTypeBits & (1u << t)) &&
            (memory.memoryTypes[t].propertyFlags & flags) == flags)
            break;
    }
    REQUIRE(t != memory.memoryTypeCount, "memory type");
    VkDeviceMemory m;
    VK(AllocateMemory, dev, &(VkMemoryAllocateInfo){
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = t
    }, NULL, &m);
    return m;
}

struct buffer { VkBuffer b; VkDeviceMemory mem; void *map; };
static struct buffer buffer_new(size_t size, VkBufferUsageFlags usage)
{
    struct buffer out;
    VK(CreateBuffer, dev, &(VkBufferCreateInfo){
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage
    }, NULL, &out.b);
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, out.b, &req);
    VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    /* The 1.2 readback tests must exercise RAM if present. Let allocate
     * reject a missing type bit rather than silently testing the arena. */
    if (usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT && memory.memoryHeapCount > 1)
        flags |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    out.mem = allocate(req, flags);
    VK(BindBufferMemory, dev, out.b, out.mem, 0);
    VK(MapMemory, dev, out.mem, 0, VK_WHOLE_SIZE, 0, &out.map);
    return out;
}

static void buffer_free(struct buffer b)
{
    vkUnmapMemory(dev, b.mem);
    vkDestroyBuffer(dev, b.b, NULL);
    vkFreeMemory(dev, b.mem, NULL);
}

static inline VkCommandBuffer begin(void)
{
    VkCommandBuffer cmd;
    VK(AllocateCommandBuffers, dev, &(VkCommandBufferAllocateInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .commandBufferCount = 1
    }, &cmd);
    VK(BeginCommandBuffer, cmd, &(VkCommandBufferBeginInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    });
    return cmd;
}


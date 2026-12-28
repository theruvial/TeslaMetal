/* TVK_PRESENT=quad writes the window picture with the 3D unit into a linear
 * BGRA image in normal RAM. That had never run on the machine, so a program
 * may only use it after the probe here has drawn known pictures that way and
 * read every byte back (2026-12-27). Anything wrong means the copy path.
 * Include after vulkan-tests/setup.h. SPDX-License-Identifier: MIT */
#include "probe_check.h"

static PFN_vkCmdBlitImage present_blit;
static PFN_vkCmdCopyBufferToImage present_upload;
static int present_quad;
static const char *present_name="copy"; /* what the last present_choose picked */

static void present_load(void)
{
    present_blit=(PFN_vkCmdBlitImage)vkGetDeviceProcAddr(dev,"vkCmdBlitImage");
    present_upload=(PFN_vkCmdCopyBufferToImage)vkGetDeviceProcAddr(dev,"vkCmdCopyBufferToImage");
    REQUIRE(present_blit && present_upload,"lookup present functions");
}

static void present_barrier(VkCommandBuffer cmd,VkImage image,VkImageLayout from,VkImageLayout to)
{
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0,0,NULL,0,NULL,1,&(VkImageMemoryBarrier){
            .sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.image=image,
            .oldLayout=from,.newLayout=to,
            .srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,
            .dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}});
}

/* One to one, no filtering: the only blit the quad path makes. */
static void present_quad_blit(VkCommandBuffer cmd,VkImage from,VkImage to,uint32_t w,uint32_t h)
{
    VkImageSubresourceLayers sub={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    present_blit(cmd,from,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,to,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,
        &(VkImageBlit){.srcSubresource=sub,.srcOffsets={{0,0,0},{(int32_t)w,(int32_t)h,1}},
            .dstSubresource=sub,.dstOffsets={{0,0,0},{(int32_t)w,(int32_t)h,1}}},VK_FILTER_NEAREST);
}

/* NULL on success, otherwise why the path must not be used. `direct` draws into
 * memory this program allocated and the driver imported (TVK_PRESENT=direct),
 * with a guard page either side. It is ordinary memory, not an IOSurface: the
 * surface itself is covered by tvk-raw --import and by looking at the window. */
static const char *present_probe_size(uint32_t w,uint32_t h,unsigned rounds,int direct)
{
    static char why[200];
    const char *bad=NULL;
    VkImage src=VK_NULL_HANDLE,dst=VK_NULL_HANDLE;
    VkBuffer staging=VK_NULL_HANDLE;
    VkDeviceMemory srcMem=VK_NULL_HANDLE,dstMem=VK_NULL_HANDLE,stagingMem=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    uint8_t *region=NULL,*area=NULL;
    size_t want=0;
#define PROBE_FAIL(reason) do { bad=reason; goto out; } while (0)
#define PROBE(call) do { if ((call)!=VK_SUCCESS) PROBE_FAIL("a probe call failed: " #call); } while (0)
    PFN_vkGetPhysicalDeviceFormatProperties formats=(PFN_vkGetPhysicalDeviceFormatProperties)
        gipa(instance,"vkGetPhysicalDeviceFormatProperties");
    PFN_vkGetImageSubresourceLayout layout=(PFN_vkGetImageSubresourceLayout)
        vkGetDeviceProcAddr(dev,"vkGetImageSubresourceLayout");
    if (!formats || !layout) PROBE_FAIL("a probe function is missing");
    VkFormatProperties properties;
    formats(pd,VK_FORMAT_B8G8R8A8_UNORM,&properties);
    if (!(properties.linearTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT))
        PROBE_FAIL("the driver does not offer linear BGRA blits (TVK_PRESENT=quad not set?)");
    VkImageCreateInfo image={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=VK_FORMAT_R8G8B8A8_UNORM,.extent={w,h,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|
               VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    PROBE(vkCreateImage(dev,&image,NULL,&src));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev,src,&req);
    srcMem=allocate(req,0);
    PROBE(vkBindImageMemory(dev,src,srcMem,0));
    image.format=VK_FORMAT_B8G8R8A8_UNORM;
    image.tiling=VK_IMAGE_TILING_LINEAR;
    image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    PROBE(vkCreateImage(dev,&image,NULL,&dst));
    vkGetImageMemoryRequirements(dev,dst,&req);
    const VkMemoryPropertyFlags ram=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    uint32_t type=0;
    while (type<memory.memoryTypeCount && !((req.memoryTypeBits&(1u<<type)) &&
           (memory.memoryTypes[type].propertyFlags&ram)==ram)) type++;
    if (type==memory.memoryTypeCount)
        PROBE_FAIL("no cached system memory for the picture (kext without system DMA)");
    size_t bytes=req.size;
    if (direct) {
        want=(req.size+4095)&~(size_t)4095;
        region=malloc(want+3*4096);
        if (!region) PROBE_FAIL("out of memory");
        uint8_t *guard=(uint8_t *)(((uintptr_t)region+4095)&~(uintptr_t)4095);
        memset(guard,PROBE_UNTOUCHED,want+2*4096);
        area=guard+4096;
        PROBE(vkAllocateMemory(dev,&(VkMemoryAllocateInfo){.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext=&(VkImportMemoryHostPointerInfoEXT){
                .sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
                .handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                .pHostPointer=area},
            .allocationSize=want,.memoryTypeIndex=type},NULL,&dstMem));
    } else dstMem=allocate(req,ram);
    PROBE(vkBindImageMemory(dev,dst,dstMem,0));
    VkSubresourceLayout row;
    layout(dev,dst,&(VkImageSubresource){VK_IMAGE_ASPECT_COLOR_BIT,0,0},&row);
    if (row.offset || row.rowPitch<(VkDeviceSize)w*4 || row.rowPitch*h>bytes)
        PROBE_FAIL("impossible linear layout");
    PROBE(vkCreateBuffer(dev,&(VkBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=(VkDeviceSize)w*h*4,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT},NULL,&staging));
    vkGetBufferMemoryRequirements(dev,staging,&req);
    stagingMem=allocate(req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    PROBE(vkBindBufferMemory(dev,staging,stagingMem,0));
    uint8_t *in,*out;
    PROBE(vkMapMemory(dev,stagingMem,0,VK_WHOLE_SIZE,0,(void **)&in));
    if (direct) out=area;
    else PROBE(vkMapMemory(dev,dstMem,0,VK_WHOLE_SIZE,0,(void **)&out));
    PROBE(vkCreateFence(dev,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence));
    PFN_vkResetFences reset=(PFN_vkResetFences)vkGetDeviceProcAddr(dev,"vkResetFences");
    if (!reset) PROBE_FAIL("a probe function is missing");
    for (unsigned round=0;round<rounds;round++) {
        for (uint32_t y=0;y<h;y++) for (uint32_t x=0;x<w;x++)
            probe_source(in+((size_t)y*w+x)*4,x,y,round);
        /* Written and so cached by the CPU: a GPU write that does not reach
         * the cache shows as an untouched or stale byte below. */
        memset(out,PROBE_UNTOUCHED,bytes);
        VkCommandBuffer cmd=begin();
        present_barrier(cmd,src,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        present_upload(cmd,staging,src,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&(VkBufferImageCopy){
            .imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={w,h,1}});
        present_barrier(cmd,src,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        present_barrier(cmd,dst,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        present_quad_blit(cmd,src,dst,w,h);
        present_barrier(cmd,dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL);
        PROBE(vkEndCommandBuffer(cmd));
        PROBE(vkQueueSubmit(queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount=1,.pCommandBuffers=&cmd},fence));
        if (vkWaitForFences(dev,1,&fence,VK_TRUE,5000000000ull)!=VK_SUCCESS)
            return "the GPU did not finish the probe"; /* leak: it may still write, so no free */
        PROBE(reset(dev,1,&fence));
        vkFreeCommandBuffers(dev,pool,1,&cmd);
        if (!probe_matches(out,bytes,row.rowPitch,w,h,round,why,sizeof why)) PROBE_FAIL(why);
        if (direct) for (size_t i=0;i<4096;i++)
            if (area[-4096+(ptrdiff_t)i]!=PROBE_UNTOUCHED || area[want+i]!=PROBE_UNTOUCHED)
                PROBE_FAIL("a guard page round the imported memory changed");
    }
out:
    vkDestroyFence(dev,fence,NULL);
    vkDestroyBuffer(dev,staging,NULL);
    vkDestroyImage(dev,src,NULL);
    vkDestroyImage(dev,dst,NULL);
    vkFreeMemory(dev,stagingMem,NULL);
    vkFreeMemory(dev,srcMem,NULL);
    vkFreeMemory(dev,dstMem,NULL); /* releases an import before the memory goes */
    free(region);
    return bad;
#undef PROBE
#undef PROBE_FAIL
}

/* Call once, after the command pool exists. TVK_PRESENT=copy or unset never
 * probes. A lost device cannot fall back, so it stops with the way out. */
static void present_choose(void)
{
    present_load();
    const char *wanted=getenv("TVK_PRESENT");
    const int direct=wanted && !strcmp(wanted,"direct");
    if (!direct && (!wanted || strcmp(wanted,"quad"))) return;
    unsetenv("TVK_DIRECT_PROBED");
    const char *bad=present_probe_size(331,197,4,0);
    if (!bad) bad=present_probe_size(1280,800,2,0);
    const char *refused=NULL;
    if (!bad && direct) {
        refused=present_probe_size(331,197,4,1);
        if (!refused) refused=present_probe_size(1280,800,2,1);
    }
    PFN_vkDeviceWaitIdle idle=(PFN_vkDeviceWaitIdle)vkGetDeviceProcAddr(dev,"vkDeviceWaitIdle");
    REQUIRE(idle && idle(dev)==VK_SUCCESS,"GPU lost in the present probe; rerun with TVK_PRESENT=copy");
    present_quad=!bad;
    present_name=bad?"copy":"quad";
    if (direct && !bad && !refused) {
        REQUIRE(!setenv("TVK_DIRECT_PROBED","1",1),"environment");
        present_name="direct";
    } else if (direct && !bad) {
        /* The quad path passed by itself: fall back to it. */
        REQUIRE(!setenv("TVK_PRESENT","quad",1),"environment");
    }
    printf("{\"present\":\"%s\",\"probe\":\"%s\"}\n",present_name,bad?bad:refused?refused:"passed");
    fflush(stdout);
}

/* Sequential frames keep one coherent UBO and one depth image safe even
 * on the first driver. Use only public Vulkan calls through the ICD.
 * SPDX-License-Identifier: MIT */
#include "cube.h"
#ifdef LIVE_OFFLINE
#include "standins.h"
#else
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <mach/mach.h>
#endif
#include <fcntl.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_macos.h>
#define LIVE_WINDOW
#define EXTRA_INSTANCE(X) X(CreateMacOSSurfaceMVK) X(DestroySurfaceKHR) \
    X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR)
#define EXTRA_DEVICE(X) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) \
    X(AcquireNextImageKHR) X(QueuePresentKHR) X(DeviceWaitIdle) X(ResetFences) X(CmdCopyImage) \
    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(UpdateDescriptorSets) \
    X(CmdBindDescriptorSets) X(CmdBindIndexBuffer) X(CmdDrawIndexed)
static void fail(const char *,int,int);
#include "../vulkan-tests/setup.h"
#include "shaders.h"
#include "pipeline.inc"
#include "../big/present.inc"

static struct options opt;
static struct buffer vb,ib,ubo;
static VkDescriptorPool descriptors;
static VkDescriptorSetLayout bindings;
static VkDescriptorSet set;
static VkPipelineLayout layout;
static VkSurfaceKHR surface;
static VkFence fence;
static int timing[2];
static struct {
    unsigned frames,samples,detail_samples,resizes,dragged,fps_limit;
    double throttle;
    unsigned long long initial,final;
    double total,worst,record,submit,wait,copy,present,present_total,prepare,pace,commit,elapsed;
} stats;

static unsigned long long resident(void)
{
    mach_task_basic_info_data_t m;
    mach_msg_type_number_t n=MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&m,&n)) return 0;
    return m.resident_size;
}

static void report(const char *error,int code,int line)
{
    printf("{\"frames\":%u,\"average_ms\":%.6f,\"worst_ms\":%.6f,"
        "\"record_ms\":%.6f,\"submit_ms\":%.6f,\"gpu_wait_ms\":%.6f,"
        "\"copy_ms\":%.6f,\"present_ms\":%.6f,\"copy_samples\":%u,"
        "\"present_total_ms\":%.6f,\"prepare_ms\":%.6f,\"pace_ms\":%.6f,"
        "\"commit_ms\":%.6f,\"detail_samples\":%u,\"elapsed_ms\":%.6f,\"fps\":%.4f,"
        "\"fps_limit\":%u,\"throttle_ms\":%.6f,\"resizes\":%u,\"drag_frames\":%u,"
        "\"path\":\"%s\","
        "\"rss_start\":%llu,\"rss_end\":%llu,\"first_error\":",
        stats.frames,stats.frames?1000*stats.total/stats.frames:0,1000*stats.worst,
        1000*stats.record,1000*stats.submit,1000*stats.wait,1000*stats.copy,
        1000*stats.present,stats.samples,1000*stats.present_total,1000*stats.prepare,
        1000*stats.pace,1000*stats.commit,stats.detail_samples,1000*stats.elapsed,
        stats.elapsed ? stats.frames/stats.elapsed : 0,
        stats.fps_limit,1000*stats.throttle,stats.resizes,stats.dragged,present_name,
        stats.initial,stats.final?stats.final:resident());
    if (error) printf("{\"operation\":\"%s\",\"code\":%d,\"line\":%d}",error,code,line);
    else printf("null");
    printf("}\n");
}

static void fail(const char *op,int code,int line)
{
    report(op,code,line);
    exit(1);
}

static void resources(void)
{
    VK(CreateCommandPool,dev,&(VkCommandPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool);
    VK(CreateFence,dev,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence);
    struct scene s;
    geometry(&s);
    vb=buffer_new(sizeof s.vertices,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    ib=buffer_new(sizeof s.indices,VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    ubo=buffer_new(64,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    memcpy(vb.map,s.vertices,sizeof s.vertices);
    memcpy(ib.map,s.indices,sizeof s.indices);
    /* Vertex data never changes. Keep indices mapped because the current
     * Tesla submitter copies them into the push ring on each indexed draw. */
    vkUnmapMemory(dev,vb.mem);
    vb.map=NULL;
    VK(CreateDescriptorSetLayout,dev,&(VkDescriptorSetLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&(VkDescriptorSetLayoutBinding){
            .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1,
            .stageFlags=VK_SHADER_STAGE_VERTEX_BIT}},NULL,&bindings);
    VK(CreatePipelineLayout,dev,&(VkPipelineLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,
        .pSetLayouts=&bindings},NULL,&layout);
    VK(CreateDescriptorPool,dev,&(VkDescriptorPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=1,
        .pPoolSizes=&(VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1}},NULL,&descriptors);
    VK(AllocateDescriptorSets,dev,&(VkDescriptorSetAllocateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=descriptors,
        .descriptorSetCount=1,.pSetLayouts=&bindings},&set);
    vkUpdateDescriptorSets(dev,1,&(VkWriteDescriptorSet){
        .sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.descriptorCount=1,
        .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .pBufferInfo=&(VkDescriptorBufferInfo){ubo.b,0,64}},0,NULL);
}

struct target {
    VkSwapchainKHR swap;
    VkImage images[8], rt[2]; /* TVK_PRESENT=direct makes seven */
    uint32_t count;
    VkDeviceMemory mem[2];
    VkImageView views[2];
    VkFramebuffer fb;
    VkRenderPass pass;
    VkPipeline draw;
    VkExtent2D size;
};
static struct target t;

static void discard(void)
{
    if (!t.swap) return;
    VK(DeviceWaitIdle,dev);
    vkDestroyPipeline(dev,t.draw,NULL);
    vkDestroyFramebuffer(dev,t.fb,NULL);
    vkDestroyRenderPass(dev,t.pass,NULL);
    for (int i=0;i<2;i++) {
        vkDestroyImageView(dev,t.views[i],NULL);
        vkDestroyImage(dev,t.rt[i],NULL);
        vkFreeMemory(dev,t.mem[i],NULL);
    }
    vkDestroySwapchainKHR(dev,t.swap,NULL);
    t=(struct target){0};
}

static int resize(void)
{
    /* Release old images first. Two generations may exceed 15 MiB. */
    discard();
    VkSurfaceCapabilitiesKHR caps;
    VK(GetPhysicalDeviceSurfaceCapabilitiesKHR,pd,surface,&caps);
    t.size=caps.currentExtent;
    if (!t.size.width || !t.size.height) return 0;
    const VkFormat color=VK_FORMAT_R8G8B8A8_UNORM;
    /* The picture is always drawn RGBA8; only the window image differs. */
    const VkFormat shown=present_quad?VK_FORMAT_B8G8R8A8_UNORM:color;
    uint32_t n=0;
    VK(GetPhysicalDeviceSurfaceFormatsKHR,pd,surface,&n,NULL);
    VkSurfaceFormatKHR *formats=calloc(n,sizeof *formats);
    REQUIRE(formats,"surface formats");
    VK(GetPhysicalDeviceSurfaceFormatsKHR,pd,surface,&n,formats);
    int found=0;
    for (uint32_t i=0;i<n;i++)
        found|=formats[i].format==shown && formats[i].colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    free(formats);
    REQUIRE(found && (caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT),"RGBA8 transfer");
    VkResult r=vkCreateSwapchainKHR(dev,&(VkSwapchainCreateInfoKHR){
        .sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,.surface=surface,
        .minImageCount=caps.minImageCount,.imageFormat=shown,.imageExtent=t.size,
        .imageColorSpace=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,.imageArrayLayers=1,
        .imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT,.preTransform=caps.currentTransform,
        .compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,.presentMode=VK_PRESENT_MODE_IMMEDIATE_KHR,
        .clipped=VK_TRUE},NULL,&t.swap);
    if (r==VK_ERROR_OUT_OF_DATE_KHR) { t.swap=VK_NULL_HANDLE; return 0; }
    if (r!=VK_SUCCESS) fail("vkCreateSwapchainKHR",r,__LINE__);
    n=8; /* direct present makes seven, the others two or three */
    VK(GetSwapchainImagesKHR,dev,t.swap,&n,t.images);
    REQUIRE(n>=caps.minImageCount && n<=8,"swapchain image count");
    t.count=n;
    /* The driver may still have fallen back to copying when it made the images. */
    if (!strcmp(present_name,"direct") && n!=7) present_name="quad (direct refused)";
    for (uint32_t i=0;i<n;i++) {
        REQUIRE(t.images[i],"missing swapchain image");
        for (uint32_t j=0;j<i;j++) REQUIRE(t.images[i]!=t.images[j],"duplicate swapchain image");
    }

    VkAttachmentDescription desc[2];
    for (int i=0;i<2;i++) {
        VkFormat fmt=i?VK_FORMAT_D32_SFLOAT:color;
        VK(CreateImage,dev,&(VkImageCreateInfo){
            .sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
            .extent={t.size.width,t.size.height,1},.format=fmt,.mipLevels=1,.arrayLayers=1,
            .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
            .usage=i?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT},NULL,&t.rt[i]);
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev,t.rt[i],&req);
        t.mem[i]=allocate(req,0);
        VK(BindImageMemory,dev,t.rt[i],t.mem[i],0);
        VK(CreateImageView,dev,&(VkImageViewCreateInfo){
            .sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=t.rt[i],
            .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=fmt,
            .subresourceRange={i?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}
        },NULL,&t.views[i]);
        desc[i]=(VkAttachmentDescription){
            .format=fmt,.samples=VK_SAMPLE_COUNT_1_BIT,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp=i?VK_ATTACHMENT_STORE_OP_DONT_CARE:VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .finalLayout=i?VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    }
    VK(CreateRenderPass,dev,&(VkRenderPassCreateInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,.attachmentCount=2,.pAttachments=desc,
        .subpassCount=1,.pSubpasses=&(VkSubpassDescription){
            .colorAttachmentCount=1,.pColorAttachments=&(VkAttachmentReference){
                0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            .pDepthStencilAttachment=&(VkAttachmentReference){
                1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}},
        .dependencyCount=1,.pDependencies=&(VkSubpassDependency){
            .srcSubpass=0,.dstSubpass=VK_SUBPASS_EXTERNAL,
            .srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT,
            .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT}
    },NULL,&t.pass);
    VK(CreateFramebuffer,dev,&(VkFramebufferCreateInfo){
        .sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=t.pass,
        .attachmentCount=2,.pAttachments=t.views,.width=t.size.width,.height=t.size.height,.layers=1
    },NULL,&t.fb);
    t.draw=pipeline(t.pass,layout,t.size);
    return 1;
}

#include "loop.inc"

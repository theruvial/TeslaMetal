/* Each probe isolates one new path after test 11. Abort on the first error,
 * since a lost device must stay idle until reboot. See README.md. */
#define INDEX_CALLS(X) X(CmdDrawIndexed) X(CmdBindIndexBuffer)
#define SET_CALLS(X) \
    X(CreateDescriptorSetLayout) X(CreateDescriptorPool) X(AllocateDescriptorSets) \
    X(UpdateDescriptorSets) X(CmdBindDescriptorSets) X(DestroyDescriptorPool) \
    X(DestroyDescriptorSetLayout)
#define TEX_CALLS(X) X(CreateSampler) X(DestroySampler) X(CmdCopyBufferToImage)
static void fail(const char *,int,int);
#include "../vulkan-tests/setup.h"
DECLARE(CmdCopyImage)
INDEX_CALLS(DECLARE)
SET_CALLS(DECLARE)
TEX_CALLS(DECLARE)
#include "../vulkan-tests/shaders.h"
#include "words.h"
#include "reference.h"
#include <mach/mach.h>

static const char *names[COUNT]={"large","attributes","blend","repeat","pair",
                                 "uniform","indexed","tiled","image-copy","depth","texture"};
static const char *risk[COUNT]={"low","low","low","low","low",
                                "medium","medium","high","high","high","high"};
static enum probe test;
static unsigned width,height,frame;
static unsigned long long rss_start,rss_end;

static void fail(const char *op,int code,int line)
{
    printf("{\"test\":\"%s\",\"loss_risk\":\"%s\",\"ok\":false,\"frame\":%u,"
           "\"operation\":\"%s\",\"code\":%d,\"line\":%d}\n",names[test],risk[test],
           frame,op,code,line);
    exit(1);
}

static unsigned long long resident(void)
{
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count=MACH_TASK_BASIC_INFO_COUNT;
    REQUIRE(task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&info,&count)==KERN_SUCCESS,
            "task_info");
    return info.resident_size;
}

struct image { VkImage img; VkImageView view; VkDeviceMemory mem; };
static struct image make_image(unsigned w,unsigned h,VkImageUsageFlags usage,int tiled)
{
    struct image out;
    int z=!!(usage&VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    VkFormat fmt=z ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    VK(CreateImage,dev,&(VkImageCreateInfo){
        .sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=fmt,.extent={w,h,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=tiled ? VK_IMAGE_TILING_OPTIMAL : VK_IMAGE_TILING_LINEAR,
        .usage=usage
    },NULL,&out.img);
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev,out.img,&req);
    out.mem=allocate(req,0);
    VK(BindImageMemory,dev,out.img,out.mem,0);
    VK(CreateImageView,dev,&(VkImageViewCreateInfo){
        .sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=out.img,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=fmt,
        .subresourceRange={z ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}
    },NULL,&out.view);
    return out;
}

static void release_image(struct image i)
{
    vkDestroyImageView(dev,i.view,NULL);
    vkDestroyImage(dev,i.img,NULL);
    vkFreeMemory(dev,i.mem,NULL);
}

struct binding {
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    VkDescriptorSet set;
    struct image tex;
    VkSampler sampler;
    struct buffer src;
};

static struct binding descriptor(void)
{
    struct binding b={0};
    if (test!=TEXTURE && test!=UNIFORM) return b;
    VkDescriptorType type=test==TEXTURE ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER :
                                         VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    VK(CreateDescriptorSetLayout,dev,&(VkDescriptorSetLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=1,
        .pBindings=&(VkDescriptorSetLayoutBinding){
            .descriptorType=type,.descriptorCount=1,
            .stageFlags=test==TEXTURE ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT}
    },NULL,&b.layout);
    VK(CreateDescriptorPool,dev,&(VkDescriptorPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=1,
        .pPoolSizes=&(VkDescriptorPoolSize){type,1}
    },NULL,&b.pool);
    VK(AllocateDescriptorSets,dev,&(VkDescriptorSetAllocateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=b.pool,
        .descriptorSetCount=1,.pSetLayouts=&b.layout
    },&b.set);
    if (test==TEXTURE) {
        b.tex=make_image(2,2,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,1);
        b.src=buffer_new(16,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        memcpy(b.src.map,(uint8_t[]){255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255},16);
        VK(CreateSampler,dev,&(VkSamplerCreateInfo){
            .sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=VK_FILTER_NEAREST,
            .minFilter=VK_FILTER_NEAREST,.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
        },NULL,&b.sampler);
    } else {
        b.src=buffer_new(16,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        memcpy(b.src.map,(float[]){1,1,0,1},16);
    }
    vkUpdateDescriptorSets(dev,1,&(VkWriteDescriptorSet){
        .sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=b.set,
        .descriptorCount=1,.descriptorType=type,
        .pBufferInfo=&(VkDescriptorBufferInfo){b.src.b,0,16},
        .pImageInfo=&(VkDescriptorImageInfo){b.sampler,b.tex.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
    },0,NULL);
    return b;
}

static void transfer(VkCommandBuffer cmd,VkImage dst, VkImage src, VkBuffer upload)
{
    VkImageMemoryBarrier barrier={
        .sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.image=dst,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT
    };
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
    VkImageSubresourceLayers sub={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    if (src)
        vkCmdCopyImage(cmd,src,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst,barrier.newLayout,1,
            &(VkImageCopy){.srcSubresource=sub,.dstSubresource=sub,.extent={width,height,1}});
    else
        vkCmdCopyBufferToImage(cmd,upload,dst,barrier.newLayout,1,
            &(VkBufferImageCopy){.imageSubresource=sub,.imageExtent={2,2,1}});
    barrier.oldLayout=barrier.newLayout;
    barrier.srcAccessMask=barrier.dstAccessMask;
    barrier.newLayout=src ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.dstAccessMask=src ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         src ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
}

/* Render to RGBA, then copy to a separate, tightly packed host BO.
 * This exercises the Vulkan image path without assuming CPU tiling layout. */
static VkShaderModule shader(const uint32_t *code, size_t bytes)
{
    VkShaderModule m;
    VK(CreateShaderModule, dev, &(VkShaderModuleCreateInfo){
        .sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=bytes,.pCode=code
    }, NULL, &m);
    return m;
}

static VkPipeline pipeline(VkRenderPass pass, VkPipelineLayout layout)
{
    int simple=test==LARGE;
    VkShaderModule vs=simple ? shader(vertex,sizeof vertex) :
        test==UNIFORM ? shader(uniform_vs,sizeof uniform_vs) : shader(attribute_vs,sizeof attribute_vs);
    VkShaderModule fs=simple ? shader(fragment,sizeof fragment) :
        test==TEXTURE ? shader(texture_fs,sizeof texture_fs) : shader(color_fs,sizeof color_fs);
    VkPipelineShaderStageCreateInfo stages[] = {
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage=VK_SHADER_STAGE_VERTEX_BIT,.module=vs,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=fs,.pName="main"}
    };
    VkGraphicsPipelineCreateInfo info = {
        .sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2,.pStages=stages,.layout=layout,.renderPass=pass,
        .pVertexInputState=&(VkPipelineVertexInputStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount=1,
            .pVertexBindingDescriptions=&(VkVertexInputBindingDescription){0,32,VK_VERTEX_INPUT_RATE_VERTEX},
            .vertexAttributeDescriptionCount=(simple || test==UNIFORM) ? 1 : 2,
            .pVertexAttributeDescriptions=(VkVertexInputAttributeDescription[]){
                {0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32A32_SFLOAT,16}}},
        .pInputAssemblyState=&(VkPipelineInputAssemblyStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        .pViewportState=&(VkPipelineViewportStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount=1,.pViewports=&(VkViewport){0,0,width,height,0,1},
            .scissorCount=1,.pScissors=&(VkRect2D){{0,0},{width,height}}},
        .pRasterizationState=&(VkPipelineRasterizationStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1},
        .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT},
        .pDepthStencilState=&(VkPipelineDepthStencilStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable=test==DEPTH,.depthWriteEnable=test==DEPTH,.depthCompareOp=VK_COMPARE_OP_LESS},
        .pColorBlendState=&(VkPipelineColorBlendStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount=1,.pAttachments=&(VkPipelineColorBlendAttachmentState){
                .colorWriteMask=15,.blendEnable=test==BLEND,.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA,
                .dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                .srcAlphaBlendFactor=VK_BLEND_FACTOR_ZERO,.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE}}
    };
    VkPipeline result;
    VK(CreateGraphicsPipelines,dev,VK_NULL_HANDLE,1,&info,NULL,&result);
    vkDestroyShaderModule(dev,fs,NULL);
    vkDestroyShaderModule(dev,vs,NULL);
    return result;
}


static VkRenderPass render_pass(void)
{
    VkRenderPass pass;
    VkAttachmentDescription atts[]={
        {.format=VK_FORMAT_R8G8B8A8_UNORM,.samples=VK_SAMPLE_COUNT_1_BIT,
         .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format=VK_FORMAT_D32_SFLOAT,.samples=VK_SAMPLE_COUNT_1_BIT,
         .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}
    };
    VK(CreateRenderPass,dev,&(VkRenderPassCreateInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,.attachmentCount=test==DEPTH ? 2 : 1,
        .pAttachments=atts,.subpassCount=1,.pSubpasses=&(VkSubpassDescription){
            .colorAttachmentCount=1,.pColorAttachments=&(VkAttachmentReference){
                0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            .pDepthStencilAttachment=test==DEPTH ? &(VkAttachmentReference){
                1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL} : NULL},
        .dependencyCount=1,.pDependencies=&(VkSubpassDependency){
            .srcSubpass=0,.dstSubpass=VK_SUBPASS_EXTERNAL,
            .srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT,
            .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT}
    },NULL,&pass);
    return pass;
}

static struct buffer mesh(void)
{
    struct buffer vb=buffer_new(12*32,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    float (*v)[8]=vb.map;
    /* First rectangle on left, second farther and full screen. A failing
     * depth comparison paints over red. Texture uses only the second quad. */
    for (unsigned i=0;i<12;++i) {
        unsigned corner=((unsigned[]){0,1,2,2,1,3})[i%6];
        float u=corner%2, t=corner/2;
        float x=u*(i<6 ? 1 : 2)-1;
        memcpy(v[i],(float[]){x,t*2-1,i<6 ? .25f : .75f,1,
               i<6 ? 1 : 0,i<6 ? 0 : 1,0,test==BLEND ? 1.f/3 : 1},32);
        if (test==ATTR) memcpy(v[i]+4,(float[]){i>=3,i<3,1,1},16);
        if (test==TEXTURE) memcpy(v[i]+4,(float[]){u,t,0,1},16);
    }
    return vb;
}

struct target {
    struct image color,z,linear;
    VkFramebuffer fb;
    struct buffer dst;
    VkCommandBuffer cmd;
    VkFence fence;
};

static struct target target_new(VkRenderPass pass)
{
    struct target t={0};
    t.color=make_image(width,height,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       test==TILED || test==DEPTH || test==IMAGE_COPY);
    if (test==IMAGE_COPY)
        t.linear=make_image(width,height,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,0);
    if (test==DEPTH) t.z=make_image(width,height,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,1);
    VK(CreateFramebuffer,dev,&(VkFramebufferCreateInfo){
        .sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=pass,
        .attachmentCount=test==DEPTH ? 2 : 1,.pAttachments=(VkImageView[]){t.color.view,t.z.view},
        .width=width,.height=height,.layers=1
    },NULL,&t.fb);
    t.dst=buffer_new(width*height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    return t;
}

static void submit(struct target *t,VkRenderPass pass,VkPipelineLayout layout,VkPipeline pipe,
                   struct binding b,VkBuffer vb,VkBuffer ib)
{
    memset(t->dst.map,0x55,width*height*4);
    VkCommandBuffer cmd=t->cmd=begin();
    if (test==TEXTURE) transfer(cmd,b.tex.img,VK_NULL_HANDLE,b.src.b);
    float alt=frame%2;
    vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=pass,.framebuffer=t->fb,
        .renderArea={{0,0},{width,height}},.clearValueCount=test==DEPTH ? 2 : 1,
        .pClearValues=(VkClearValue[]){{.color.float32={alt,alt,1,1}},{.depthStencil={1,0}}}
    },VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe);
    vkCmdBindVertexBuffers(cmd,0,1,&vb,&(VkDeviceSize){0});
    if (b.set)
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&b.set,0,NULL);
    if (ib) {
        vkCmdBindIndexBuffer(cmd,ib,0,VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(cmd,6,1,0,0,0);
    } else {
        vkCmdDraw(cmd,test==DEPTH ? 12 : 6,1,test==TEXTURE ? 6 : 0,0);
    }
    vkCmdEndRenderPass(cmd);
    VkImage source=t->color.img;
    if (test==IMAGE_COPY) {
        transfer(cmd,t->linear.img,source,VK_NULL_HANDLE);
        source=t->linear.img;
    }
    vkCmdCopyImageToBuffer(cmd,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,t->dst.b,1,
        &(VkBufferImageCopy){.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
                             .imageExtent={width,height,1}});
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
        0,1,&(VkMemoryBarrier){
            .sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT
        },0,NULL,0,NULL);
    VK(EndCommandBuffer,cmd);
    VK(CreateFence,dev,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&t->fence);
    VK(QueueSubmit,queue,1,&(VkSubmitInfo){
        .sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd
    },t->fence);
}

static void finish(struct target *t)
{
    VK(WaitForFences,dev,1,&t->fence,VK_TRUE,5000000000ull);
    vkDestroyFence(dev,t->fence,NULL);
    vkFreeCommandBuffers(dev,pool,1,&t->cmd);
    unsigned first=0,bad=compare(test,frame,t->dst.map,&first);
    if (bad) {
        printf("{\"test\":\"%s\",\"loss_risk\":\"%s\",\"ok\":false,\"frame\":%u,"
               "\"mismatches\":%u,\"x\":%u,\"y\":%u,\"actual\":%u,\"expected\":%u}\n",
               names[test],risk[test],frame,bad,first%width,first/width,
               ((uint32_t*)t->dst.map)[first],expected(test,frame,first%width,first/width));
        exit(1);
    }
}

static void run(void)
{
    width=(test==LARGE || test==IMAGE_COPY) ? 640 : 256;
    height=(test==LARGE || test==IMAGE_COPY) ? 480 : 256;
    frame=0;
    if (test==IMAGE_COPY) { FROM_DEVICE(CmdCopyImage) }
    if (test==INDEXED) { INDEX_CALLS(FROM_DEVICE) }
    if (test==UNIFORM || test==TEXTURE) { SET_CALLS(FROM_DEVICE) }
    if (test==TEXTURE) { TEX_CALLS(FROM_DEVICE) }
    struct binding b=descriptor();
    VkPipelineLayout layout;
    VK(CreatePipelineLayout,dev,&(VkPipelineLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=b.set ? 1 : 0,
        .pSetLayouts=&b.layout
    },NULL,&layout);
    VkRenderPass pass=render_pass();
    VkPipeline pipe=pipeline(pass,layout);
    struct buffer vb=mesh(),ib={0};
    if (test==INDEXED) {
        /* Decoy first six vertices cover the full screen. Only indexing
         * the second six can leave the right half blue. */
        float tmp[6][8];
        memcpy(tmp,vb.map,sizeof tmp);
        memcpy(vb.map,(float*)vb.map+48,sizeof tmp);
        memcpy((float*)vb.map+48,tmp,sizeof tmp);
        ib=buffer_new(12,VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        memcpy(ib.map,(uint16_t[]){6,7,8,8,7,11},12);
    }
    struct target targets[2];
    unsigned slots=test==PAIR ? 2 : 1;
    for (unsigned i=0;i<slots;++i) targets[i]=target_new(pass);
    unsigned warmup=test==REPEAT ? 20 : 0, measured=test==REPEAT ? 200 : slots;
    for (unsigned base=0;base<warmup+measured;base+=slots) {
        if (base==warmup && warmup) rss_start=resident();
        for (unsigned i=0;i<slots;++i) {
            frame=base+i;
            submit(&targets[i],pass,layout,pipe,b,vb.b,ib.b);
        }
        for (unsigned i=0;i<slots;++i) {
            frame=base+i;
            finish(&targets[i]);
        }
    }
    if (warmup) rss_end=resident();
    for (unsigned i=0;i<slots;++i) {
        struct target t=targets[i];
        buffer_free(t.dst);
        vkDestroyFramebuffer(dev,t.fb,NULL);
        if (t.z.img) release_image(t.z);
        if (t.linear.img) release_image(t.linear);
        release_image(t.color);
    }
    if (ib.b) buffer_free(ib);
    buffer_free(vb);
    vkDestroyPipeline(dev,pipe,NULL);
    vkDestroyRenderPass(dev,pass,NULL);
    vkDestroyPipelineLayout(dev,layout,NULL);
    if (b.set) {
        vkDestroyDescriptorPool(dev,b.pool,NULL);
        vkDestroyDescriptorSetLayout(dev,b.layout,NULL);
        buffer_free(b.src);
        if (b.sampler) {
            vkDestroySampler(dev,b.sampler,NULL);
            release_image(b.tex);
        }
    }
    int growth=warmup && rss_end>rss_start;
    printf("{\"test\":\"%s\",\"loss_risk\":\"%s\",\"ok\":%s,\"pixels_per_frame\":%u,"
           "\"frames\":%u,\"warmup\":%u",names[test],risk[test],growth?"false":"true",
           width*height,measured,warmup);
    if (warmup) printf(",\"resident_start\":%llu,\"resident_end\":%llu",rss_start,rss_end);
    puts("}");
    fflush(stdout);
    if (growth) exit(1);
}

int main(int argc,char **argv)
{
    if (argc>2) return 2;
    /* No argument stops before new descriptor/command/tiling paths. */
    enum probe last=PAIR;
    if (argc==2) {
        for (test=LARGE;test<COUNT;++test) if (!strcmp(argv[1],names[test])) break;
        if (test==COUNT) return 2;
        last=test;
    }
    start();
    COPY(FROM_DEVICE)
    CLEAR(FROM_DEVICE)
    DRAW(FROM_DEVICE)
    VK(CreateCommandPool,dev,&(VkCommandPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
    },NULL,&pool);
    for (;test<=last;++test) run();
    vkDestroyCommandPool(dev,pool,NULL);
    vkDestroyDevice(dev,NULL);
    vkDestroyInstance(instance,NULL);
    return 0;
}

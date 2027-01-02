/* Off-screen speed at large sizes, and the cost of stacked see-through pictures (2026-12-27).
 * The driver finishes work inside submit, so submit plus wait is the time the chip needs.
 * usage: tvk-bench cube WxH SECONDS  |  tvk-bench layers WxH SECONDS N  |  tvk-bench present WxH SECONDS
 * "present": the two ways of getting a finished picture into normal RAM, without a window.
 * copy: copy engine to RGBA rows, then the CPU converts to BGRA. quad: the 3D unit writes BGRA
 * rows (only after its probe passes), then the CPU copies them.
 * "layers": render the cube once into a picture, then draw it N times over the full target, blended.
 * SPDX-License-Identifier: MIT */
#include "../live/cube.h"
#include <time.h>
#define EXTRA_DEVICE(X) X(DeviceWaitIdle) X(ResetFences) \
    X(CreateDescriptorPool) X(AllocateDescriptorSets) \
    X(CreateDescriptorSetLayout) X(UpdateDescriptorSets) \
    X(CmdBindDescriptorSets) X(CmdBindIndexBuffer) X(CmdDrawIndexed) X(CreateSampler) X(CmdCopyImage)
static void fail(const char *op,int code,int line);
#include "../vulkan-tests/setup.h"
static void fail(const char *op,int code,int line)
{
    printf("{\"error\":\"%s\",\"code\":%d,\"line\":%d}\n",op,code,line);
    exit(1);
}
#include "../live/shaders.h"
#include "../features/words.h"
#include "../driver/tvk_pixels.h"
#include "present.inc"
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec*1e-9; }
static VkShaderModule shader(const uint32_t *code,size_t n)
{
    VkShaderModule m;
    VK(CreateShaderModule,dev,&(VkShaderModuleCreateInfo){
        .sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=n,.pCode=code},NULL,&m);
    return m;
}
struct picture { VkImage img; VkDeviceMemory mem; VkImageView view; VkDeviceSize bytes; };
static struct picture picture(unsigned w,unsigned h,VkFormat f,VkImageUsageFlags use)
{
    struct picture p; VkMemoryRequirements r;
    VK(CreateImage,dev,&(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType=VK_IMAGE_TYPE_2D,.extent={w,h,1},.format=f,.mipLevels=1,.arrayLayers=1,
        .samples=1,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=use},NULL,&p.img);
    vkGetImageMemoryRequirements(dev,p.img,&r);
    p.mem=allocate(r,0); p.bytes=r.size;
    VK(BindImageMemory,dev,p.img,p.mem,0);
    VK(CreateImageView,dev,&(VkImageViewCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image=p.img,.viewType=VK_IMAGE_VIEW_TYPE_2D,.format=f,.subresourceRange={
        f==VK_FORMAT_D32_SFLOAT?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}},NULL,&p.view);
    return p;
}
static VkRenderPass renderpass(int depth,VkImageLayout end)
{
    VkAttachmentDescription d[2]={
        {.format=VK_FORMAT_R8G8B8A8_UNORM,.samples=1,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp=VK_ATTACHMENT_STORE_OP_STORE,.stencilLoadOp=2,.stencilStoreOp=1,.finalLayout=end},
        {.format=VK_FORMAT_D32_SFLOAT,.samples=1,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,.stencilLoadOp=2,.stencilStoreOp=1,
         .finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkRenderPass p;
    VK(CreateRenderPass,dev,&(VkRenderPassCreateInfo){.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1+depth,.pAttachments=d,.subpassCount=1,.pSubpasses=&(VkSubpassDescription){
        .colorAttachmentCount=1,.pColorAttachments=&(VkAttachmentReference){0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        .pDepthStencilAttachment=depth?&(VkAttachmentReference){1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}:NULL},
        .dependencyCount=1,.pDependencies=&(VkSubpassDependency){0,VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,0}},NULL,&p);
    return p;
}
static VkFramebuffer frames(VkRenderPass p,VkImageView *v,int n,unsigned w,unsigned h)
{
    VkFramebuffer f;
    VK(CreateFramebuffer,dev,&(VkFramebufferCreateInfo){.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass=p,.attachmentCount=n,.pAttachments=v,.width=w,.height=h,.layers=1},NULL,&f);
    return f;
}
static VkPipeline pipe_new(VkRenderPass p,VkPipelineLayout l,unsigned w,unsigned h,int layer)
{
    VkPipelineShaderStageCreateInfo s[2]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.pName="main",
         .module=layer?shader(attribute_vs,sizeof attribute_vs):shader(vertex,sizeof vertex)},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.pName="main",
         .module=layer?shader(texture_fs,sizeof texture_fs):shader(fragment,sizeof fragment)}};
    VkPipeline out;
    VK(CreateGraphicsPipelines,dev,VK_NULL_HANDLE,1,&(VkGraphicsPipelineCreateInfo){
        .sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.stageCount=2,.pStages=s,.layout=l,.renderPass=p,
        .pVertexInputState=&(VkPipelineVertexInputStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,.vertexBindingDescriptionCount=1,
            .pVertexBindingDescriptions=&(VkVertexInputBindingDescription){0,32,VK_VERTEX_INPUT_RATE_VERTEX},
            .vertexAttributeDescriptionCount=2,.pVertexAttributeDescriptions=(VkVertexInputAttributeDescription[]){
            {0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32A32_SFLOAT,16}}},
        .pInputAssemblyState=&(VkPipelineInputAssemblyStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        .pViewportState=&(VkPipelineViewportStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,
            .pViewports=&(VkViewport){0,0,w,h,0,1},.scissorCount=1,.pScissors=&(VkRect2D){{0,0},{w,h}}},
        .pRasterizationState=&(VkPipelineRasterizationStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1},
        .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=1},
        .pDepthStencilState=&(VkPipelineDepthStencilStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable=!layer,.depthWriteEnable=!layer,.depthCompareOp=VK_COMPARE_OP_LESS},
        /* Constant-alpha blending: every layer lets half of what is below through. */
        .pColorBlendState=&(VkPipelineColorBlendStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,
            .blendConstants={.5f,.5f,.5f,.5f},
            .pAttachments=&(VkPipelineColorBlendAttachmentState){.colorWriteMask=15,.blendEnable=layer,
            .srcColorBlendFactor=VK_BLEND_FACTOR_CONSTANT_ALPHA,.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA,
            .srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE,.dstAlphaBlendFactor=VK_BLEND_FACTOR_ZERO}}},NULL,&out);
    return out;
}
int main(int argc,char **argv)
{
    unsigned w,h,n=0; double secs;
    setvbuf(stdout,NULL,_IOLBF,0);
    REQUIRE(argc>=4 && sscanf(argv[2],"%ux%u",&w,&h)==2 && (secs=atof(argv[3]))>0,"usage");
    int layers=!strcmp(argv[1],"layers"),present=!strcmp(argv[1],"present");
    if (layers) { REQUIRE(argc==5,"usage"); n=atoi(argv[4]); }
    if (present) REQUIRE(!setenv("TVK_PRESENT","quad",1),"environment");
    start(); COPY(FROM_DEVICE) CLEAR(FROM_DEVICE) DRAW(FROM_DEVICE)
    VK(CreateCommandPool,dev,&(VkCommandPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool);
    VkFence fence; VK(CreateFence,dev,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence);
    struct scene sc; geometry(&sc);
    struct buffer vb=buffer_new(sizeof sc.vertices,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
        ib=buffer_new(sizeof sc.indices,VK_BUFFER_USAGE_INDEX_BUFFER_BIT),ubo=buffer_new(64,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
        quad=buffer_new(6*32,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vb.map,sc.vertices,sizeof sc.vertices); memcpy(ib.map,sc.indices,sizeof sc.indices);
    float *q=quad.map; const float c[6][2]={{0,0},{1,0},{1,1},{1,1},{0,1},{0,0}};
    for (int i=0;i<6;i++) { float v[8]={2*c[i][0]-1,2*c[i][1]-1,0,1,c[i][0],c[i][1],0,1}; memcpy(q+8*i,v,32); }
    /* One set layout per use: uniform for the cube, picture for the layers. */
    VkDescriptorSetLayout sl[2]; VkPipelineLayout pl[2]; VkDescriptorSet set[2]; VkDescriptorPool dp; VkSampler sam;
    VkDescriptorType ty[2]={VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    for (int i=0;i<2;i++) {
        VK(CreateDescriptorSetLayout,dev,&(VkDescriptorSetLayoutCreateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount=1,.pBindings=&(VkDescriptorSetLayoutBinding){.descriptorType=ty[i],.descriptorCount=1,
            .stageFlags=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT}},NULL,&sl[i]);
        VK(CreatePipelineLayout,dev,&(VkPipelineLayoutCreateInfo){.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount=1,.pSetLayouts=&sl[i]},NULL,&pl[i]);
    }
    VK(CreateDescriptorPool,dev,&(VkDescriptorPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=2,
        .poolSizeCount=2,.pPoolSizes=(VkDescriptorPoolSize[]){{ty[0],1},{ty[1],1}}},NULL,&dp);
    VK(AllocateDescriptorSets,dev,&(VkDescriptorSetAllocateInfo){.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=dp,.descriptorSetCount=2,.pSetLayouts=sl},set);
    vkUpdateDescriptorSets(dev,1,&(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set[0],
        .descriptorCount=1,.descriptorType=ty[0],.pBufferInfo=&(VkDescriptorBufferInfo){ubo.b,0,64}},0,NULL);
    const VkFormat F=VK_FORMAT_R8G8B8A8_UNORM;
    struct picture color=picture(w,h,F,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct picture depth=picture(w,h,VK_FORMAT_D32_SFLOAT,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),out={0};
    VkRenderPass rp=renderpass(1,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),rp2=0; VkFramebuffer fb2=0; VkPipeline p2=0;
    VkFramebuffer fb=frames(rp,(VkImageView[]){color.view,depth.view},2,w,h);
    VkPipeline p1=pipe_new(rp,pl[0],w,h,0);
    if (layers) {
        out=picture(w,h,F,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        rp2=renderpass(0,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); fb2=frames(rp2,&out.view,1,w,h); p2=pipe_new(rp2,pl[1],w,h,1);
        VK(CreateSampler,dev,&(VkSamplerCreateInfo){.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .addressModeU=2,.addressModeV=2,.addressModeW=2},NULL,&sam);
        vkUpdateDescriptorSets(dev,1,&(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set[1],
            .descriptorCount=1,.descriptorType=ty[1],.pImageInfo=&(VkDescriptorImageInfo){sam,color.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}},0,NULL);
    }
    if (present) {
        present_choose();
        struct scene_picture { VkImage img; VkDeviceMemory mem; uint8_t *map; VkDeviceSize pitch; } linear[2];
        const VkMemoryPropertyFlags ram=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        PFN_vkGetImageSubresourceLayout row=(PFN_vkGetImageSubresourceLayout)
            vkGetDeviceProcAddr(dev,"vkGetImageSubresourceLayout");
        REQUIRE(row,"vkGetImageSubresourceLayout");
        for (int i=0;i<1+present_quad;i++) {
            VK(CreateImage,dev,&(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .imageType=VK_IMAGE_TYPE_2D,.extent={w,h,1},.format=i?VK_FORMAT_B8G8R8A8_UNORM:F,.mipLevels=1,
                .arrayLayers=1,.samples=1,.tiling=VK_IMAGE_TILING_LINEAR,.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT},
                NULL,&linear[i].img);
            VkMemoryRequirements req; vkGetImageMemoryRequirements(dev,linear[i].img,&req);
            linear[i].mem=allocate(req,ram);
            VK(BindImageMemory,dev,linear[i].img,linear[i].mem,0);
            VK(MapMemory,dev,linear[i].mem,0,VK_WHOLE_SIZE,0,(void **)&linear[i].map);
            VkSubresourceLayout l; row(dev,linear[i].img,&(VkImageSubresource){VK_IMAGE_ASPECT_COLOR_BIT,0,0},&l);
            linear[i].pitch=l.rowPitch;
        }
        uint8_t *screen=malloc((size_t)w*h*4);
        REQUIRE(screen,"host memory");
        double sum[5]={0}; unsigned count=0; double start_=now();
        while (now()-start_<secs) {
            /* 0 render, 1 copy engine, 3 3D quad; 2 and 4 are the CPU parts. */
            for (int step=0;step<(present_quad?5:3);step++) {
                double a=now();
                /* Nothing reads these copies, so without the barrier the compiler drops them
                 * (both CPU times read 0 once). */
                if (step==2 || step==4) {
                    (step==2?tvk_copy_opaque:tvk_copy_bgra)(screen,(size_t)w*4,(size_t)w*h*4,
                        linear[step==4].map,linear[step==4].pitch,w,h);
                    __asm__ volatile("" : : "r"(screen) : "memory");
                }
                else {
                    VkCommandBuffer cmd=begin();
                    if (!step) {
                        camera(ubo.map,w,h,(float)(now()-start_));
                        vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                            .renderPass=rp,.framebuffer=fb,.renderArea={{0,0},{w,h}},.clearValueCount=2,
                            .pClearValues=(VkClearValue[]){{.color.float32={.035f,.055f,.11f,1}},{.depthStencil={1,0}}}},
                            VK_SUBPASS_CONTENTS_INLINE);
                        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p1);
                        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl[0],0,1,&set[0],0,NULL);
                        vkCmdBindVertexBuffers(cmd,0,1,&vb.b,&(VkDeviceSize){0});
                        vkCmdBindIndexBuffer(cmd,ib.b,0,VK_INDEX_TYPE_UINT16);
                        vkCmdDrawIndexed(cmd,36,1,0,0,0);
                        vkCmdEndRenderPass(cmd);
                    } else {
                        VkImage to=linear[step==3].img;
                        present_barrier(cmd,color.img,step==1?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                        present_barrier(cmd,to,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                        VkImageSubresourceLayers sub={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                        if (step==3) present_quad_blit(cmd,color.img,to,w,h);
                        else vkCmdCopyImage(cmd,color.img,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,to,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&(VkImageCopy){.srcSubresource=sub,
                            .dstSubresource=sub,.extent={w,h,1}});
                    }
                    VK(EndCommandBuffer,cmd);
                    a=now();
                    VK(QueueSubmit,queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,
                        .commandBufferCount=1,.pCommandBuffers=&cmd},fence);
                    VK(WaitForFences,dev,1,&fence,VK_TRUE,5000000000ull); VK(ResetFences,dev,1,&fence);
                    sum[step]+=now()-a;
                    vkFreeCommandBuffers(dev,pool,1,&cmd);
                    continue;
                }
                sum[step]+=now()-a;
            }
            count++;
        }
        /* The last pictures of the two ways are of different moments; the probe,
         * not this, is what says the quad path writes the right bytes. */
        printf("{\"mode\":\"present\",\"size\":\"%ux%u\",\"loops\":%u,\"path\":\"%s\",\"render_ms\":%.2f,"
            "\"copy_engine_ms\":%.2f,\"cpu_convert_ms\":%.2f,\"quad_ms\":%.2f,\"cpu_rows_ms\":%.2f}\n",
            w,h,count,present_quad?"both":"copy only",1000*sum[0]/count,1000*sum[1]/count,1000*sum[2]/count,
            present_quad?1000*sum[3]/count:0,present_quad?1000*sum[4]/count:0);
        return 0;
    }
    double t0=now(),busy=0,worst=0; unsigned f=0,cubes=0;
    while (now()-t0<secs) {
        VkCommandBuffer cmd=begin();
        if (!layers || !f) {
            camera(ubo.map,w,h,(float)(now()-t0)); cubes++;
            vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=rp,
                .framebuffer=fb,.renderArea={{0,0},{w,h}},.clearValueCount=2,.pClearValues=(VkClearValue[]){
                {.color.float32={.035f,.055f,.11f,1}},{.depthStencil={1,0}}}},VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p1);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl[0],0,1,&set[0],0,NULL);
            vkCmdBindVertexBuffers(cmd,0,1,&vb.b,&(VkDeviceSize){0});
            vkCmdBindIndexBuffer(cmd,ib.b,0,VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(cmd,36,1,0,0,0);
            vkCmdEndRenderPass(cmd);
        }
        if (layers) {
            vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=rp2,
                .framebuffer=fb2,.renderArea={{0,0},{w,h}},.clearValueCount=1,.pClearValues=&(VkClearValue){0}},VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p2);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl[1],0,1,&set[1],0,NULL);
            vkCmdBindVertexBuffers(cmd,0,1,&quad.b,&(VkDeviceSize){0});
            for (unsigned i=0;i<n;i++) vkCmdDraw(cmd,6,1,0,0);
            vkCmdEndRenderPass(cmd);
        }
        VK(EndCommandBuffer,cmd);
        double a=now();
        VK(QueueSubmit,queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd},fence);
        VK(WaitForFences,dev,1,&fence,VK_TRUE,5000000000ull); VK(ResetFences,dev,1,&fence);
        double b=now()-a; busy+=b; if (b>worst) worst=b; f++;
        vkFreeCommandBuffers(dev,pool,1,&cmd);
    }
    double el=now()-t0;
    /* Prove something was drawn: read one picture back and count distinct colours. */
    unsigned colours=0,centre=0; struct picture *r=layers?&out:&color;
    if ((unsigned long long)w*h*4<=20u<<20) {
        struct buffer rb=buffer_new((size_t)w*h*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkCommandBuffer cmd=begin();
        vkCmdCopyImageToBuffer(cmd,r->img,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb.b,1,&(VkBufferImageCopy){
            .imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={w,h,1}});
        VK(EndCommandBuffer,cmd);
        VK(QueueSubmit,queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd},fence);
        VK(WaitForFences,dev,1,&fence,VK_TRUE,5000000000ull);
        uint32_t *p=rb.map,seen[16]; centre=p[(size_t)h/2*w+w/2];
        for (size_t i=0;i<(size_t)w*h && colours<16;i++) { unsigned j=0; while (j<colours && seen[j]!=p[i]) j++; if (j==colours) seen[colours++]=p[i]; }
    }
    printf("{\"mode\":\"%s\",\"size\":\"%ux%u\",\"layers\":%u,\"frames\":%u,\"fps\":%.1f,\"chip_ms\":%.2f,\"worst_ms\":%.2f,"
        "\"mpix_s\":%.0f,\"image_mib\":%.1f,\"colours\":%u,\"centre\":\"%08x\"}\n",argv[1],w,h,n,f,f/el,1000*busy/f,1000*worst,
        (double)w*h*(layers?n:1)*f/busy/1e6,(color.bytes+depth.bytes+out.bytes)/1048576.0,colours,centre);
    /* The numbers mean nothing if nothing was drawn. Pictures over 20 MiB are not read back (review 2027-01-01). */
    REQUIRE(f,"no frame finished");
    REQUIRE((unsigned long long)w*h*4>(20u<<20) || colours>1,"the picture read back has one colour");
    return 0;
}

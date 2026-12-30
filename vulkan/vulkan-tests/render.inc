/* Render to linear RGBA, then copy to a separate, tightly packed host BO.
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
    VkShaderModule vs=shader(vertex,sizeof vertex), fs=shader(fragment,sizeof fragment);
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
            .pVertexBindingDescriptions=&(VkVertexInputBindingDescription){0,16,VK_VERTEX_INPUT_RATE_VERTEX},
            .vertexAttributeDescriptionCount=1,
            .pVertexAttributeDescriptions=&(VkVertexInputAttributeDescription){0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0}},
        .pInputAssemblyState=&(VkPipelineInputAssemblyStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        .pViewportState=&(VkPipelineViewportStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount=1,.pViewports=&(VkViewport){0,0,SIDE,SIDE,0,1},
            .scissorCount=1,.pScissors=&(VkRect2D){{0,0},{SIDE,SIDE}}},
        .pRasterizationState=&(VkPipelineRasterizationStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1},
        .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT},
        .pColorBlendState=&(VkPipelineColorBlendStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount=1,.pAttachments=&(VkPipelineColorBlendAttachmentState){.colorWriteMask=15}}
    };
    VkPipeline result;
    VK(CreateGraphicsPipelines,dev,VK_NULL_HANDLE,1,&info,NULL,&result);
    vkDestroyShaderModule(dev,fs,NULL);
    vkDestroyShaderModule(dev,vs,NULL);
    return result;
}

static void render(int draw)
{
    CLEAR(FROM_DEVICE)
    const VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;
    VkImage image;
    VK(CreateImage,dev,&(VkImageCreateInfo){
        .sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=format,.extent={SIDE,SIDE,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_LINEAR,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT
    },NULL,&image);
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev,image,&req);
    VkDeviceMemory mem=allocate(req,0);
    VK(BindImageMemory,dev,image,mem,0);
    VkImageView view;
    VK(CreateImageView,dev,&(VkImageViewCreateInfo){
        .sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=format,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}
    },NULL,&view);
    VkRenderPass pass;
    VK(CreateRenderPass,dev,&(VkRenderPassCreateInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&(VkAttachmentDescription){
            .format=format,.samples=VK_SAMPLE_COUNT_1_BIT,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp=VK_ATTACHMENT_STORE_OP_STORE,.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        .subpassCount=1,.pSubpasses=&(VkSubpassDescription){
            .colorAttachmentCount=1,.pColorAttachments=&(VkAttachmentReference){
                0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}},
        .dependencyCount=1,.pDependencies=&(VkSubpassDependency){
            .srcSubpass=0,.dstSubpass=VK_SUBPASS_EXTERNAL,
            .srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT,
            .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT}
    },NULL,&pass);
    VkFramebuffer fb;
    VK(CreateFramebuffer,dev,&(VkFramebufferCreateInfo){
        .sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=pass,
        .attachmentCount=1,.pAttachments=&view,.width=SIDE,.height=SIDE,.layers=1
    },NULL,&fb);
    struct buffer dst=buffer_new(PIXELS*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT), vb={0};
    memset(dst.map,0x55,PIXELS*4);
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipe=VK_NULL_HANDLE;
    if (draw) {
        DRAW(FROM_DEVICE)
        VK(CreatePipelineLayout,dev,&(VkPipelineLayoutCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO},NULL,&layout);
        pipe=pipeline(pass,layout);
        const float verts[]={-.75f,-.75f,0,1, .75f,-.75f,0,1, 0,.75f,0,1};
        vb=buffer_new(sizeof verts,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | (compute_draw?VK_BUFFER_USAGE_STORAGE_BUFFER_BIT:0));
        if(compute_draw) memset(vb.map,0,sizeof verts);
        else memcpy(vb.map,verts,sizeof verts);
    }
    VkCommandBuffer cmd=begin();
    if(compute_draw) launch(cmd,vb.b);
    vkCmdBeginRenderPass(cmd,&(VkRenderPassBeginInfo){
        .sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=pass,.framebuffer=fb,
        .renderArea={{0,0},{SIDE,SIDE}},.clearValueCount=1,
        .pClearValues=&(VkClearValue){.color.float32={0,0,1,1}}},VK_SUBPASS_CONTENTS_INLINE);
    if (draw) {
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe);
        vkCmdBindVertexBuffers(cmd,0,1,&vb.b,&(VkDeviceSize){0});
        vkCmdDraw(cmd,3,1,0,0);
    }
    vkCmdEndRenderPass(cmd);
    vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst.b,1,
        &(VkBufferImageCopy){.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
                             .imageExtent={SIDE,SIDE,1}});
    finish(cmd);
    verify(dst.map,PIXELS);
    if (draw) {
        if(!compute_draw){
        FILE *f=fopen("build/triangle.rgba","wbx");
        REQUIRE(f && fwrite(dst.map,4,PIXELS,f)==PIXELS && !fclose(f),"save verified frame");
        }
        buffer_free(vb);
        vkDestroyPipeline(dev,pipe,NULL);
        vkDestroyPipelineLayout(dev,layout,NULL);
    }
    buffer_free(dst);
    vkDestroyFramebuffer(dev,fb,NULL);
    vkDestroyRenderPass(dev,pass,NULL);
    vkDestroyImageView(dev,view,NULL);
    vkDestroyImage(dev,image,NULL);
    vkFreeMemory(dev,mem,NULL);
}

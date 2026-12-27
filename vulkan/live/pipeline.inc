/* Based on the test 11 pipeline in vulkan-tests/render.inc (MIT). */
static VkShaderModule shader(const uint32_t *code, size_t bytes)
{
    VkShaderModule m;
    VK(CreateShaderModule, dev, &(VkShaderModuleCreateInfo){
        .sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=bytes,.pCode=code
    }, NULL, &m);
    return m;
}

static VkPipeline pipeline(VkRenderPass pass, VkPipelineLayout layout,VkExtent2D size)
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
            .pVertexBindingDescriptions=&(VkVertexInputBindingDescription){0,sizeof(struct point),VK_VERTEX_INPUT_RATE_VERTEX},
            .vertexAttributeDescriptionCount=2,
            .pVertexAttributeDescriptions=(VkVertexInputAttributeDescription[]){
                {0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32A32_SFLOAT,16}}},
        .pInputAssemblyState=&(VkPipelineInputAssemblyStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        .pViewportState=&(VkPipelineViewportStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount=1,.pViewports=&(VkViewport){0,0,size.width,size.height,0,1},
            .scissorCount=1,.pScissors=&(VkRect2D){{0,0},{size.width,size.height}}},
        .pRasterizationState=&(VkPipelineRasterizationStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1},
        .pMultisampleState=&(VkPipelineMultisampleStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT},
        .pDepthStencilState=&(VkPipelineDepthStencilStateCreateInfo){
            .sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable=VK_TRUE,.depthWriteEnable=VK_TRUE,.depthCompareOp=VK_COMPARE_OP_LESS},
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



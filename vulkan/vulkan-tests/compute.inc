/* Opt-in only. Keep the pipeline and descriptors alive through finish(). */
#include "compute.h"
#define CP(X) X(CreateComputePipelines) X(CreateDescriptorSetLayout) X(CreateDescriptorPool) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CmdBindDescriptorSets) X(CmdDispatch) \
    X(DestroyDescriptorPool) X(DestroyDescriptorSetLayout) X(CreateSampler) X(DestroySampler) X(CmdCopyBufferToImage)
CP(DECLARE)
static VkPipeline cp;
static VkPipelineLayout pl;
static VkDescriptorPool dp;
static VkDescriptorSetLayout dl;
static VkImage im;
static VkDeviceMemory mem;
static VkImageView view;
static VkSampler sm;
static struct buffer upload;
static unsigned probe;
static const char *names[]={"constant","ids","shared","sample","image","draw"};
static void dependency(VkCommandBuffer cmd)
{
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0,1,&(VkMemoryBarrier){.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT},0,NULL,0,NULL);
}
static void launch(VkCommandBuffer cmd, VkBuffer out)
{
    const uint32_t *sources[]={cp_constant,cp_ids,cp_shared,cp_sample,cp_image,cp_draw};
    const size_t sizes[]={sizeof cp_constant,sizeof cp_ids,sizeof cp_shared,sizeof cp_sample,sizeof cp_image,sizeof cp_draw};
    VkShaderModule m=shader(sources[probe],sizes[probe]);
    unsigned n=(probe==3 || probe==4)?2:1;
    VkDescriptorType kind=probe==3?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    VkDescriptorSetLayoutBinding bindings[]={
        {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL},
        {1,kind,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL}};
    VK(CreateDescriptorSetLayout,dev,&(VkDescriptorSetLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=n,.pBindings=bindings},NULL,&dl);
    VK(CreatePipelineLayout,dev,&(VkPipelineLayoutCreateInfo){
        .sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=1,.pSetLayouts=&dl},NULL,&pl);
    VK(CreateComputePipelines,dev,VK_NULL_HANDLE,1,&(VkComputePipelineCreateInfo){
        .sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.layout=pl,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=m,.pName="main"}},NULL,&cp);
    vkDestroyShaderModule(dev,m,NULL);
    VK(CreateDescriptorPool,dev,&(VkDescriptorPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=1,.poolSizeCount=n,
        .pPoolSizes=(VkDescriptorPoolSize[]){{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1},{kind,1}}},NULL,&dp);
    VkDescriptorSet set;
    VK(AllocateDescriptorSets,dev,&(VkDescriptorSetAllocateInfo){
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=dp,
        .descriptorSetCount=1,.pSetLayouts=&dl},&set);
    VkBufferImageCopy region={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={2,2,1}};
    if(n==2){
        VkFormat fmt=VK_FORMAT_R8G8B8A8_UNORM;
        VK(CreateImage,dev,&(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType=VK_IMAGE_TYPE_2D,.format=fmt,.extent={2,2,1},.mipLevels=1,.arrayLayers=1,
            .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
            .usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|(probe==3?VK_IMAGE_USAGE_SAMPLED_BIT:
                VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)},NULL,&im);
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev,im,&req);
        mem=allocate(req,0);
        VK(BindImageMemory,dev,im,mem,0);
        VkImageSubresourceRange range={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        VK(CreateImageView,dev,&(VkImageViewCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image=im,.viewType=VK_IMAGE_VIEW_TYPE_2D,.format=fmt,.subresourceRange=range},NULL,&view);
        if(probe==3) VK(CreateSampler,dev,&(VkSamplerCreateInfo){.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO},NULL,&sm);
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,0,NULL,0,NULL,1,&(VkImageMemoryBarrier){.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .image=im,.subresourceRange=range,.newLayout=VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT});
        upload=buffer_new(16,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        memcpy(upload.map,(uint32_t[]){1,2,3,0xff00ff00},16);
        vkCmdCopyBufferToImage(cmd,upload.b,im,VK_IMAGE_LAYOUT_GENERAL,1,&region);
        dependency(cmd);
    }
    VkWriteDescriptorSet writes[]={
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&(VkDescriptorBufferInfo){out,0,VK_WHOLE_SIZE}},
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=1,.descriptorCount=1,
         .descriptorType=kind,.pImageInfo=&(VkDescriptorImageInfo){sm,view,VK_IMAGE_LAYOUT_GENERAL}}};
    vkUpdateDescriptorSets(dev,n,writes,0,NULL);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,cp);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pl,0,1,&set,0,NULL);
    vkCmdDispatch(cmd,probe==1?3:1,1,1);
    dependency(cmd);
    if(probe==4) vkCmdCopyImageToBuffer(cmd,im,VK_IMAGE_LAYOUT_GENERAL,out,1,&region);
}
static void compute(void)
{
    COPY(FROM_DEVICE)
    CLEAR(FROM_DEVICE)
    DRAW(FROM_DEVICE)
    CP(FROM_DEVICE)
    VK(CreateCommandPool,dev,&(VkCommandPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool);
    if(probe==5) render(1);
    else {
        struct buffer buf=buffer_new(512,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        memset(buf.map,0x55,512);
        VkCommandBuffer cmd=begin();
        launch(cmd,buf.b);
        finish(cmd);
        for(unsigned i=0;i<128;i++){
            uint32_t want=0x55555555;
            if(probe==0 && !i) want=0xc0ffee;
            if(probe==1 && i<24) want=i/8*100+i%8;
            if(probe==2 && i<64) want=64-i;
            if(probe==3 && !i) want=0xff00ff00;
            if(probe==4 && i<4) want=i==3?0xffff00ff:i+1;
            uint32_t got=((uint32_t*)buf.map)[i];
            if(got!=want){
                fprintf(stderr,"word %u got %08x expected %08x\n",i,got,want);
                fail(names[probe],-1,__LINE__);
            }
        }
        buffer_free(buf);
    }
    vkDestroyPipeline(dev,cp,NULL);
    vkDestroyPipelineLayout(dev,pl,NULL);
    vkDestroyDescriptorPool(dev,dp,NULL);
    vkDestroyDescriptorSetLayout(dev,dl,NULL);
    if(im){
        buffer_free(upload);
        if(sm) vkDestroySampler(dev,sm,NULL);
        vkDestroyImageView(dev,view,NULL);
        vkDestroyImage(dev,im,NULL);
        vkFreeMemory(dev,mem,NULL);
    }
    vkDestroyCommandPool(dev,pool,NULL);
    vkDestroyDevice(dev,NULL);
    vkDestroyInstance(instance,NULL);
    printf("PASS compute %s\n",names[probe]);
}

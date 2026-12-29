// SPDX-License-Identifier: MIT
// Check the public Vulkan header even if a foreign blob has a valid checksum.
static int sameCacheDevice(const VkPipelineCacheHeaderVersionOne *expected,const void *bytes,size_t n){
    VkPipelineCacheHeaderVersionOne h;
    if(n<=sizeof h)return 0;
    memcpy(&h,bytes,sizeof h);
    return h.headerSize>=sizeof h&&h.headerSize<n&&h.headerVersion==VK_PIPELINE_CACHE_HEADER_VERSION_ONE&&
        h.vendorID==expected->vendorID&&h.deviceID==expected->deviceID&&
        !memcmp(h.pipelineCacheUUID,expected->pipelineCacheUUID,VK_UUID_SIZE);
}

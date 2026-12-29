// SPDX-License-Identifier: MIT
// One hardware channel. The caller serializes admission and releases each
// ticket only after the command's callbacks have returned.
#pragma once
enum { TVFlightLimit=3 };
typedef struct { unsigned count,limit; } TVQuota;
typedef struct {
    uint64_t issued,head;
    unsigned count;
    int presenting;
} TVFlights;

static int tvAdmit(TVFlights *f,TVQuota *q,int present,uint64_t *ticket){
    if(f->presenting||(present&&f->count)||f->count>=TVFlightLimit||q->count>=q->limit)return 0;
    *ticket=f->issued++;
    f->count++;
    q->count++;
    f->presenting=present;
    return 1;
}
static int tvRetire(TVFlights *f,TVQuota *q,uint64_t ticket){
    if(!f->count||!q->count||ticket!=f->head)return 0;
    f->head++;
    f->count--;
    q->count--;
    f->presenting=0;
    return 1;
}

// A waiter can detect loss concurrently with a later submit. Never reuse a
// signaled fence, and never wait on one whose submission failed.
static int tvLost;
static VkResult tvResult(VkResult r){
    if(r==VK_ERROR_DEVICE_LOST)__atomic_store_n(&tvLost,1,__ATOMIC_RELEASE);
    return __atomic_load_n(&tvLost,__ATOMIC_ACQUIRE)?VK_ERROR_DEVICE_LOST:r;
}
static VkResult tvSubmit(VkCommandBuffer cb,VkFence *out){
    *out=NULL;
    if(tvResult(VK_SUCCESS))return VK_ERROR_DEVICE_LOST;
    VkFence fence=NULL;
    VkResult r=vkCreateFence(gpu,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence);
    if(r)return tvResult(r);
    r=vkQueueSubmit(queue,1,&(VkSubmitInfo){.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount=1,.pCommandBuffers=&cb},fence);
    if(r)vkDestroyFence(gpu,fence,NULL);
    else *out=fence;
    return tvResult(r);
}
static VkResult tvFinish(VkFence *slot){
    VkFence fence=*slot;
    if(!fence)return tvResult(VK_SUCCESS);
    VkResult r;
    // A host allocation failure is not evidence that the GPU is finished.
    do {
        r=vkWaitForFences(gpu,1,&fence,VK_TRUE,UINT64_MAX);
        if(r!=VK_SUCCESS&&r!=VK_ERROR_DEVICE_LOST)r=vkGetFenceStatus(gpu,fence);
    } while(r!=VK_SUCCESS&&r!=VK_ERROR_DEVICE_LOST);
    vkDestroyFence(gpu,fence,NULL);
    *slot=NULL;
    return tvResult(r);
}

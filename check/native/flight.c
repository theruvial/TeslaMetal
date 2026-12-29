// SPDX-License-Identifier: MIT
// Run the layer's actual admission and fence code against a controlled channel.
#include <assert.h>
#include <stdio.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

static VkDevice gpu;
static VkQueue queue;
static unsigned created,submitted,destroyed,waited;
static VkResult creation,submission,completion;
static VkFence pending[16];
static VkResult vkCreateFence(VkDevice d,const VkFenceCreateInfo *info,
                              const VkAllocationCallbacks *a,VkFence *out){
    assert(d==gpu&&!a&&info->sType==VK_STRUCTURE_TYPE_FENCE_CREATE_INFO&&!info->flags);
    if(creation)return creation;
    *out=(VkFence)(uintptr_t)++created;
    return VK_SUCCESS;
}
static VkResult vkQueueSubmit(VkQueue q,uint32_t n,const VkSubmitInfo *info,VkFence fence){
    assert(q==queue&&n==1&&info->commandBufferCount==1&&*info->pCommandBuffers&&fence);
    if(submission)return submission;
    pending[submitted++]=fence;
    return VK_SUCCESS;
}
static VkResult vkWaitForFences(VkDevice d,uint32_t n,const VkFence *f,VkBool32 all,uint64_t timeout){
    assert(d==gpu&&n==1&&all&&timeout==UINT64_MAX&&waited<submitted);
    assert(*f==pending[waited++]);
    return completion;
}
static VkResult vkGetFenceStatus(VkDevice d,VkFence f){
    assert(d==gpu&&f==pending[waited-1]&&completion==VK_TIMEOUT);
    return VK_SUCCESS;
}
static void vkDestroyFence(VkDevice d,VkFence f,const VkAllocationCallbacks *a){
    assert(d==gpu&&f&&!a);
    destroyed++;
}
#include "Flight.h"

static void test_slots_stay_occupied_until_ordered_retirement(void){
    TVFlights flights={0};
    TVQuota a={0,3},b={0,1};
    uint64_t t[4];
    VkFence f[3];
    assert(tvAdmit(&flights,&b,0,t));
    assert(!tvAdmit(&flights,&b,0,t+1));
    assert(tvAdmit(&flights,&a,0,t+1));
    assert(tvAdmit(&flights,&a,0,t+2));
    for(int i=0;i<3;i++)assert(!tvSubmit((VkCommandBuffer)&t[i],&f[i]));
    assert(submitted==3&&!waited&&!destroyed);
    assert(!tvRetire(&flights,&a,t[1]));
    assert(!tvAdmit(&flights,&a,0,t+3));
    assert(!tvFinish(f)&&!f[0]);
    // Callback still holds its slot, even after fence destruction.
    assert(!tvAdmit(&flights,&a,0,t+3));
    assert(tvRetire(&flights,&b,t[0]));
    assert(tvAdmit(&flights,&b,0,t+3));
    for(int i=1;i<3;i++){
        assert(!tvFinish(f+i)&&!f[i]);
        assert(tvRetire(&flights,&a,t[i]));
    }
    assert(!tvAdmit(&flights,&a,1,t));
    assert(tvRetire(&flights,&b,t[3]));
    assert(tvAdmit(&flights,&a,1,t));
    assert(!tvAdmit(&flights,&b,0,t+1));
    assert(tvRetire(&flights,&a,t[0]));
}
static void test_failed_submits_never_wait_and_loss_is_sticky(void){
    VkFence a,b;
    VkCommandBuffer cb=(VkCommandBuffer)&a;
    creation=VK_ERROR_OUT_OF_HOST_MEMORY;
    assert(tvSubmit(cb,&a)==creation&&!a);
    creation=VK_SUCCESS;
    submission=VK_ERROR_OUT_OF_DEVICE_MEMORY;
    assert(tvSubmit(cb,&a)==submission&&!a&&created==destroyed);
    submission=VK_SUCCESS;
    completion=VK_TIMEOUT;
    assert(!tvSubmit(cb,&a)&&!tvFinish(&a));
    assert(!tvSubmit(cb,&a)&&!tvSubmit(cb,&b));
    completion=VK_ERROR_DEVICE_LOST;
    assert(tvFinish(&a)==VK_ERROR_DEVICE_LOST&&!a);
    completion=VK_SUCCESS;
    assert(tvFinish(&b)==VK_ERROR_DEVICE_LOST&&!b);
    unsigned before=created;
    assert(tvSubmit(cb,&a)==VK_ERROR_DEVICE_LOST&&!a&&created==before);
    assert(created==destroyed&&waited==submitted);
    tvLost=0; // independent fake device
    submission=VK_ERROR_DEVICE_LOST;
    assert(tvSubmit(cb,&b)==VK_ERROR_DEVICE_LOST&&!b&&created==destroyed);
    submission=VK_SUCCESS;
    assert(tvSubmit(cb,&b)==VK_ERROR_DEVICE_LOST&&!b);
}
int main(void){
    test_slots_stay_occupied_until_ordered_retirement();
    test_failed_submits_never_wait_and_loss_is_sticky();
    puts("FIFO, back-pressure, exclusive present, fence lifetime and device loss passed");
}

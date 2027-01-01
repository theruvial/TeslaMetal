/* One deliberate bad access, to check that the kext fails only this program and gets the chip running again.
 *
 * Why at this level (2026-12-31): the Metal layer refuses a dispatch that leaves its buffer, and the driver bounds
 * every storage buffer access in the shader, so a Metal version of this test never faulted. Plain Vulkan passes the
 * address on unchecked. FAR is above the 512 MiB the driver ever maps and keeps the sum below 4 GiB.
 *
 * Run "good" before, and "good" again in a new process after each bad one. The kernel log has the verdict:
 * "reset N failed batch". SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
static _Noreturn void fail(const char *what, int rc, int line)
{
    printf("FAILED %s rc %d line %d\n", what, rc, line);
    exit(1);
}
#include "setup.h"
#include "compute.h"
#define MORE(X) X(CreateComputePipelines) X(CreateDescriptorSetLayout) X(CreateDescriptorPool) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CmdBindDescriptorSets) X(CmdDispatch)
MORE(DECLARE)
#define FAR 0xc0000000ull

static VkResult run(VkCommandBuffer cmd)
{
    VK(EndCommandBuffer, cmd);
    VkFence fence;
    VK(CreateFence, dev, &(VkFenceCreateInfo){.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}, NULL, &fence);
    VkResult rc = vkQueueSubmit(queue, 1, &(VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &cmd}, fence);
    if (!rc) rc = vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull);
    printf("  result %d\n", rc);
    fflush(stdout);
    return rc;
}

static VkResult copy(struct buffer from, uint64_t a, struct buffer to, uint64_t b)
{
    VkCommandBuffer cmd = begin();
    vkCmdCopyBuffer(cmd, from.b, to.b, 1, &(VkBufferCopy){a, b, 256});
    return run(cmd);
}

/* cp_constant stores 0xc0ffee to the first word of its buffer. */
static VkResult store(struct buffer to, uint64_t at)
{
    VkShaderModule m;
    VkDescriptorSetLayout dl;
    VkPipelineLayout pl;
    VkPipeline cp;
    VkDescriptorPool dp;
    VkDescriptorSet set;
    VK(CreateShaderModule, dev, &(VkShaderModuleCreateInfo){.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof cp_constant, .pCode = cp_constant}, NULL, &m);
    VK(CreateDescriptorSetLayout, dev, &(VkDescriptorSetLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &(VkDescriptorSetLayoutBinding){0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
            VK_SHADER_STAGE_COMPUTE_BIT, NULL}}, NULL, &dl);
    VK(CreatePipelineLayout, dev, &(VkPipelineLayoutCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl}, NULL, &pl);
    VK(CreateComputePipelines, dev, VK_NULL_HANDLE, 1, &(VkComputePipelineCreateInfo){
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}}, NULL, &cp);
    VK(CreateDescriptorPool, dev, &(VkDescriptorPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &(VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}, NULL, &dp);
    VK(AllocateDescriptorSets, dev, &(VkDescriptorSetAllocateInfo){
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp,
        .descriptorSetCount = 1, .pSetLayouts = &dl}, &set);
    vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &(VkDescriptorBufferInfo){to.b, at, 256}}, 0, NULL);
    VkCommandBuffer cmd = begin();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    return run(cmd); /* the process ends soon, nothing is freed */
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "good";
    if (strcmp(mode, "good") && strcmp(mode, "write") && strcmp(mode, "read") && strcmp(mode, "shader")) {
        puts("usage: tvk-metal-vkfault good|write|read|shader");
        return 2;
    }
    start();
    COPY(FROM_DEVICE)
    DRAW(FROM_DEVICE)
    MORE(FROM_DEVICE)
    VK(CreateCommandPool, dev, &(VkCommandPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}, NULL, &pool);
    VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
        VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    struct buffer a = buffer_new(4096, use), b = buffer_new(4096, use);
    memset(a.map, 0x5a, 4096);
    memset(b.map, 0, 4096);
    puts("control: copy and shader");
    if (copy(a, 0, b, 0) || memcmp(a.map, b.map, 256) || store(b, 0) || *(uint32_t *)b.map != 0xc0ffee)
        fail("control", -1, __LINE__);
    if (!strcmp(mode, "good")) {
        puts("PASSED");
        return 0;
    }
    printf("one bad %s\n", mode);
    fflush(stdout);
    VkResult rc = !strcmp(mode, "write") ? copy(a, 0, b, FAR) : !strcmp(mode, "read") ? copy(a, FAR, b, 0) :
        store(b, FAR);
    puts(rc ? "PASSED the bad access was reported as an error" : "FAILED no error reported");
    return !rc;
}

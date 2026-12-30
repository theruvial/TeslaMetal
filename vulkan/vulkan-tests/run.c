/* Direct ICD tests. See setup.h for shared loader and buffer helpers. */
static void fail(const char *operation, int code, int line);
#include "setup.h"
#include "reference.h"
#include "shaders.h"

static unsigned step = 8;

static void fail(const char *operation, int code, int line)
{
    /* Only literal function names or static labels enter this JSON. A GPU
     * timeout leaves ownership with the driver until process teardown. */
    printf("{\"step\":%u,\"ok\":false,\"operation\":\"%s\",\"code\":%d,\"line\":%d}\n",
           step, operation, code, line);
    exit(1);
}
static void finish(VkCommandBuffer cmd)
{
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &(VkMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT
        }, 0, NULL, 0, NULL);
    VK(EndCommandBuffer, cmd);
    VkFence fence;
    VK(CreateFence, dev, &(VkFenceCreateInfo){ .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO },
       NULL, &fence);
    VK(QueueSubmit, queue, 1, &(VkSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd
    }, fence);
    VK(WaitForFences, dev, 1, &fence, VK_TRUE, 5000000000ull);
    vkDestroyFence(dev, fence, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
}

static void verify(const uint32_t *data, unsigned count)
{
    unsigned bad = 0, first = 0;
    uint32_t actual = 0, want = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t expected = step == 9 ? copy_pattern(i) : expected_pixel(i, step == 11);
        uint32_t value = data[i];
        if (expected != value && bad++ == 0) {
            first = i;
            actual = value;
            want = expected;
        }
    }
    if (bad) {
        printf("{\"step\":%u,\"ok\":false,\"failed\":%u,\"firstWord\":%u,"
               "\"actual\":%u,\"expected\":%u}\n", step, bad, first, actual, want);
        exit(1);
    }
}

enum { COPY_WORDS = 1024 };
static void copy(void)
{
    COPY(FROM_DEVICE)
    VK(CreateCommandPool, dev, &(VkCommandPoolCreateInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
    }, NULL, &pool);
    struct buffer src = buffer_new(4 * COPY_WORDS, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    struct buffer dst = buffer_new(4 * COPY_WORDS, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (unsigned i = 0; i < COPY_WORDS; ++i) {
        ((uint32_t *)src.map)[i] = copy_pattern(i);
        ((uint32_t *)dst.map)[i] = ~copy_pattern(i);
    }
    VkCommandBuffer cmd = begin();
    vkCmdCopyBuffer(cmd, src.b, dst.b, 1, &(VkBufferCopy){ .size = 4 * COPY_WORDS });
    finish(cmd);
    verify(dst.map, COPY_WORDS);
    buffer_free(dst);
    buffer_free(src);
}

static void launch(VkCommandBuffer,VkBuffer);
static int compute_draw;
#include "render.inc"
#include "compute.inc"

int main(int argc, char **argv)
{
    if(argc==2 && !strncmp(argv[1],"cp-",3)){
        for(probe=0;probe<6;probe++) if(!strcmp(argv[1]+3,names[probe])){
#ifdef __APPLE__
            extern unsigned alarm(unsigned);
            alarm(20);
#endif
            compute_draw=probe==5;
            step=compute_draw?11:12+probe;
            start();
            compute();
            return 0;
        }
        return 2;
    }
    int last = 11;
    if (argc > 2) return 2;
    if (argc == 2) {
        char *end;
        long value = strtol(argv[1], &end, 10);
        if (*end || value < 8 || value > 11) return 2;
        last = (int)value;
    }
    for (; step <= (unsigned)last; ++step) {
        switch (step) {
        case 8:
            start();
            REQUIRE(memory.memoryHeapCount == 1 || memory.memoryHeapCount == 2, "heap count");
            if (memory.memoryHeapCount == 2) {
                VkMemoryHeap heap = memory.memoryHeaps[1];
                REQUIRE(heap.size && heap.size <= (256ull << 20) && !heap.flags, "system heap");
                unsigned cached = 0;
                for (unsigned i = 0; i < memory.memoryTypeCount; ++i) {
                    VkMemoryType type = memory.memoryTypes[i];
                    if (type.heapIndex == 1 && type.propertyFlags ==
                        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                         VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) ++cached;
                }
                REQUIRE(cached == 1, "system memory type");
            }
            break;
        case 9: copy(); break;
        default: render(step == 11); break;
        }
        if (step == (unsigned)last) {
            if (pool) vkDestroyCommandPool(dev,pool,NULL);
            vkDestroyDevice(dev,NULL);
            vkDestroyInstance(instance,NULL);
        }
        printf("{\"step\":%u,\"ok\":true,\"words\":%u,\"system_bytes\":%llu}\n",
               step,step == 8 ? 0u : step == 9 ? COPY_WORDS : PIXELS,
               memory.memoryHeapCount == 2 ? (unsigned long long)memory.memoryHeaps[1].size : 0ull);
        fflush(stdout);
    }
    return 0;
}

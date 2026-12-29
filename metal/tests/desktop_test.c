// SPDX-License-Identifier: MIT
// A narrow window must never upload or overwrite its owner's row padding.
#include "../Desktop.h"
#include "../Sampler.h"
#include <assert.h>
#include <vulkan/vulkan_core.h>
#include "../CacheIdentity.h"
#include <math.h>

static void test_surface_stride_cannot_escape_allocation(void){
    assert(tvPackedLayout(3,2,4,64,128));
    assert(tvPackedLayout(3,2,8,24,48));
    assert(!tvPackedLayout(3,2,8,23,64));
    assert(tvPackedLayout(5,2,1,5,10));
    assert(!tvPackedLayout(3,2,4,11,128));
    assert(!tvPackedLayout(3,2,4,64,127));
    assert(!tvPackedLayout(SIZE_MAX,2,4,64,128));
    assert(!tvPackedLayout(1,2,4,SIZE_MAX,SIZE_MAX));
    assert(!tvPackedLayout(0,2,4,0,0));
    assert(!tvPackedLayout(3,0,4,12,0));
}
static void test_partial_region_leaves_padding_and_neighbors_alone(void){
    unsigned char dst[192],src[24],out[24]={0};
    memset(dst,0xcc,sizeof dst);
    for(int i=0;i<24;i++)src[i]=(unsigned char)i;
    tvRows(dst+68,64,src,12,12,2);
    for(int i=0;i<192;i++)
        assert(dst[i]==((i>=68 && i%64>=4 && i%64<16)?src[(i/64-1)*12+i%64-4]:0xcc));
    tvRows(out,12,dst+68,64,12,2);
    assert(!memcmp(out,src,sizeof out));
}
static void test_viewport_checks_both_edges_and_finite_coordinates(void){
    assert(tvViewport(-1,0,8,8,1,0,-8,8,8,8));
    assert(!tvViewport(-9,0,8,8,0,1,-8,8,8,8));
    assert(!tvViewport(0,1,8,8,0,1,-8,8,8,8));
    assert(!tvViewport(NAN,0,8,8,0,1,-8,8,8,8));
    assert(!tvViewport(0,0,8,8,0,INFINITY,-8,8,8,8));
}
static void test_sampler_ids_and_nearest_lod_ties(void){
    // Same numbers as tesla_heap_index in the translator.
    assert(imageSlot(0,1)==0&&imageSlot(14,1)==14&&imageSlot(15,1)==16);
    assert(imageSlot(0,0)==14&&imageSlot(14,0)==0&&imageSlot(15,0)==16);
    assert(samplerSlot(0,1)==1&&samplerSlot(14,1)==15&&samplerSlot(15,1)==16);
    assert(samplerSlot(0,0)==15&&samplerSlot(14,0)==1&&samplerSlot(15,0)==16);
    assert(samplerLevels(2,1.5f,3.52f,2)==(16u|(1u<<21)|(1u<<22)|(11u<<26)));
}
static void test_truncated_and_foreign_cache_headers_are_ignored(void){
    struct {VkPipelineCacheHeaderVersionOne h; unsigned payload;} entry={
        {sizeof entry.h,VK_PIPELINE_CACHE_HEADER_VERSION_ONE,0x10de,0x08a0,{1}},123};
    VkPipelineCacheHeaderVersionOne device=entry.h;
    assert(sameCacheDevice(&device,&entry,sizeof entry));
    assert(!sameCacheDevice(&device,&entry,sizeof entry.h-1));
    entry.h.deviceID++;
    assert(!sameCacheDevice(&device,&entry,sizeof entry));
    entry.h=device;entry.h.pipelineCacheUUID[0]++;
    assert(!sameCacheDevice(&device,&entry,sizeof entry));
    entry.h=device;entry.h.headerSize=0xffffffff;
    assert(!sameCacheDevice(&device,&entry,sizeof entry));
}
int main(void){
    test_truncated_and_foreign_cache_headers_are_ignored();
    test_sampler_ids_and_nearest_lod_ties();
    test_viewport_checks_both_edges_and_finite_coordinates();
    test_surface_stride_cannot_escape_allocation();
    test_partial_region_leaves_padding_and_neighbors_alone();
}

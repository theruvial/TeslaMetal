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
static void test_import_requires_whole_aligned_pages_and_valid_pitch(void){
    assert(tvImportSize(4096,5120,800,4,4096000)==4096000);
    assert(tvImportSize(4096,64,1,4,4096)==4096);
    assert(!tvImportSize(4097,64,1,4,4096));
    assert(!tvImportSize(4096,64,1,4,4095));
    assert(!tvImportSize(4096,65,1,4,4096));
    assert(!tvImportSize(4096,65536,1,4,65536));
    assert(tvImportSize(4096,4096,2048,4,9u<<20)==8u<<20);
    assert(!tvImportSize(4096,4096,2049,4,9u<<20));
    unsigned char a[]={1,2,3,4,5,6},b[8]={0};
    tvRows(b+1,2,a,2,2,3);
    assert(!b[0]&&!b[7]&&!memcmp(a,b+1,6));
}
static void test_reduction_averages_channels_and_clips_partial_blocks(void){
    assert(tvReduction(6016,6016,1)==4);
    assert(tvReduction(3008,3008,2)==4);
    assert(tvReduction(4096,4096,1)==2&&tvReduction(2048,2048,2)==2);
    assert(tvReduction(2560,2560,1)==2&&tvReduction(1280,1280,2)==1);
    assert(tvReduction(6016,6016,4)==8);
    for(unsigned c=1;c<=4;c*=2){
        unsigned char src[48],dst[17]={0};
        memset(src,255,sizeof src);
        for(unsigned y=0;y<3;y++)for(unsigned x=0;x<3;x++)for(unsigned k=0;k<c;k++)
            src[y*16+x*c+k]=y*10+x+k;
        tvAverage(dst,src,16,3,3,c,2,0,1);
        tvAverage(dst+2*c,src,16,3,3,c,2,1,1);
        for(unsigned k=0;k<c;k++)
            assert(dst[k]==6+k&&dst[c+k]==7+k&&dst[2*c+k]==21+k&&dst[3*c+k]==22+k);
        assert(!dst[4*c]);
    }
    uint32_t words[6]={0,0,0,0,0,(1u<<16)|87};
    assert(!tvNeedsFullImage(words,sizeof words));
    words[5]=(1u<<16)|95;assert(tvNeedsFullImage(words,sizeof words));
    words[5]=(1u<<16)|103;assert(tvNeedsFullImage(words,sizeof words));
    words[5]=0;assert(tvNeedsFullImage(words,sizeof words));
}
int main(void){
    test_import_requires_whole_aligned_pages_and_valid_pitch();
    test_reduction_averages_channels_and_clips_partial_blocks();
    test_truncated_and_foreign_cache_headers_are_ignored();
    test_sampler_ids_and_nearest_lod_ties();
    test_viewport_checks_both_edges_and_finite_coordinates();
    test_surface_stride_cannot_escape_allocation();
    test_partial_region_leaves_padding_and_neighbors_alone();
}

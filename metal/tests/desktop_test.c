// SPDX-License-Identifier: MIT
// A narrow window must never upload or overwrite its owner's row padding.
#include "../Desktop.h"
#include "../Sampler.h"
#include <assert.h>
#include <vulkan/vulkan_core.h>
#include "../CacheIdentity.h"
#include "../DescriptorReuse.h"
#include "../InlineBytes.h"
#include "../Slab.h"
#include <math.h>

static void test_small_buffer_slabs_are_given_back_and_never_share_a_place(void){
    static SlabBook b;
    static unsigned char taken[SLABS*SLAB_PLACES+1];
    assert(!slabTake(&b)&&slabAdd(&b,2)==1&&slabAdd(&b,2)==2&&!slabAdd(&b,2));
    for(unsigned i=1;i<=128;i++)assert(slabTake(&b)==i);
    assert(!slabTake(&b));
    for(unsigned i=1;i<=64;i++)assert(!slabGive(&b,i)); // one empty slab stays
    for(unsigned i=65;i<128;i++)assert(!slabGive(&b,i));
    assert(slabGive(&b,128)==2&&slabTake(&b)==1&&!slabGive(&b,1)); // the higher one goes
    assert(slabAdd(&b,2)==2);
    memset(&b,0,sizeof b);
    unsigned live=0,slabsNow=0,most=0,rng=1;
    for(unsigned step=0;step<200000;step++){
        rng=rng*1664525u+1013904223u;
        unsigned grow=step/20000%2==0;
        if((rng>>8)%8<(grow?6u:2u)){
            unsigned p=slabTake(&b);
            if(!p&&slabAdd(&b,SLABS)){slabsNow++;p=slabTake(&b);}
            assert(p&&!taken[p]);taken[p]=1;live++;
        }else if(live){
            unsigned p=(rng>>12)%(SLABS*SLAB_PLACES)+1;
            while(!taken[p])p=p%(SLABS*SLAB_PLACES)+1;
            taken[p]=0;live--;
            unsigned gone=slabGive(&b,p);
            if(gone){
                slabsNow--;
                for(unsigned i=1;i<=SLAB_PLACES;i++)assert(!taken[(gone-1)*SLAB_PLACES+i]);
            }
        }
        if(slabsNow>most)most=slabsNow;
    }
    for(unsigned p=1;p<=SLABS*SLAB_PLACES;p++)if(taken[p]&&slabGive(&b,p))slabsNow--;
    assert(most>50&&slabsNow==1);
}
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
    // Apple's OpenGL turns the picture over with a negative height (2026-12-30).
    assert(tvViewport(0,8,8,-8,0,1,-8,8,8,8));
    assert(!tvViewport(0,9,8,-8,0,1,-8,8,8,8));
    assert(!tvViewport(0,-1,8,-8,0,1,-8,8,8,8));
    assert(!tvViewport(0,0,8,0,0,1,-8,8,8,8));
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
    size_t lead=9;
    assert(tvReadSpan(0,5120,1280,800,4,4096000,&lead)==4096000&&!lead);
    assert(tvReadSpan(4160,2048,2048,540,1,2<<20,&lead)==1110016&&lead==64); // a second plane inside a page
    assert(!tvReadSpan(4160,2048,2048,540,1,4160+2048*540-1,&lead));        // past the end
    assert(!tvReadSpan(0,5120,1280,800,4,4095999,&lead));
    assert(!tvReadSpan(64,4096,1024,64,4,64+4096*64,&lead));                // its last page is not all ours
    assert(!tvReadSpan(2,5120,1280,800,4,8<<20,&lead));                     // not on a pixel
    assert(!tvReadSpan(0,5122,1280,800,4,8<<20,&lead));
    assert(!tvReadSpan(0,5120,1281,800,4,8<<20,&lead));
    assert(!tvReadSpan(0,1024,256,255,4,1<<20,&lead)&&tvReadSpan(0,1024,256,256,4,1<<20,&lead)); // small ones stay
    assert(tvReadSpan(0,7680,1920,1080,4,9<<20,&lead)&&!tvReadSpan(0,8192,1920,1080,4,9<<20,&lead));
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
static void test_descriptor_reuse_requires_identical_layout_and_all_slots(void){
    TVDescriptorSnapshot prior={0};
    VkDescriptorImageInfo images[15]={0},samplers[16]={0};
    VkPipelineLayout layout=(VkPipelineLayout)(uintptr_t)1;
    assert(!tvSameDescriptors(&prior,layout,images,samplers));
    tvRememberDescriptors(&prior,layout,images,samplers);
    assert(tvSameDescriptors(&prior,layout,images,samplers));
    assert(!tvSameDescriptors(&prior,(VkPipelineLayout)(uintptr_t)2,images,samplers));
    images[14].imageView=(VkImageView)(uintptr_t)3;
    assert(!tvSameDescriptors(&prior,layout,images,samplers));
    tvRememberDescriptors(&prior,layout,images,samplers);
    samplers[15].sampler=(VkSampler)(uintptr_t)4;
    assert(!tvSameDescriptors(&prior,layout,images,samplers));
    tvRememberDescriptors(&prior,layout,images,samplers);
    assert(tvSameDescriptors(&prior,layout,images,samplers));
    images[0].imageLayout=VK_IMAGE_LAYOUT_GENERAL;
    assert(!tvSameDescriptors(&prior,layout,images,samplers));
}

#include "../Grid.h"
static void test_ragged_dispatch_covers_every_thread_once(void){
    TVBox b[8];
    uint64_t t[]={11,7,3};
    uint32_t l[]={4,3,2};
    unsigned char hits[3][7][11]={0};
    int n=tvSplitGrid(t,l,b);
    assert(n==8);
    for(int i=0;i<n;i++){
        TVBox a=b[i];
        for(unsigned z=0;z<a.groups[2]*a.size[2];z++)
        for(unsigned y=0;y<a.groups[1]*a.size[1];y++)
        for(unsigned x=0;x<a.groups[0]*a.size[0];x++){
            unsigned X=x+4*a.base[0],Y=y+3*a.base[1],Z=z+2*a.base[2];
            assert(X<11&&Y<7&&Z<3&&!hits[Z][Y][X]++);
        }
    }
    for(unsigned i=0;i<sizeof hits;i++)assert(((unsigned char *)hits)[i]==1);
    t[0]=0;assert(tvSplitGrid(t,l,b)==0);
    t[0]=UINT64_MAX;assert(tvSplitGrid(t,l,b)<0);
    t[0]=4;l[0]=0;assert(tvSplitGrid(t,l,b)<0);
}
static void test_a_pixel_sampler_or_missing_slot_keeps_the_general_program(void){
    unsigned both=1u|(1u<<30);
    assert(tvNormalizedDraw(both,both,0));
    assert(!tvNormalizedDraw(both,both,1u<<30));
    assert(!tvNormalizedDraw(both,1,0));
    assert(!tvNormalizedDraw(0,0,0));
    assert(tvNormalizedDraw(both,both,2));
}
static void test_inline_bytes_share_a_chunk_on_aligned_offsets_and_never_run_past_it(void){
    assert(tvInlineAt(0,4096,TV_INLINE_CHUNK)==0);
    assert(tvInlineAt(1,16,TV_INLINE_CHUNK)==256);
    assert(tvInlineAt(256,16,TV_INLINE_CHUNK)==256);
    assert(tvInlineAt(TV_INLINE_CHUNK-256,256,TV_INLINE_CHUNK)==TV_INLINE_CHUNK-256);
    assert(tvInlineAt(TV_INLINE_CHUNK-256,257,TV_INLINE_CHUNK)==(size_t)-1);
    assert(tvInlineAt(TV_INLINE_CHUNK-1,1,TV_INLINE_CHUNK)==(size_t)-1);
}
static void test_a_chunk_is_reused_only_after_success_and_only_so_many_are_kept(void){
    assert(tvChunkReusable(0,TV_INLINE_CHUNK,0));
    assert(!tvChunkReusable(1,TV_INLINE_CHUNK,0));
    assert(!tvChunkReusable(0,TV_INLINE_CHUNK+1,0));
    assert(!tvChunkReusable(0,TV_INLINE_CHUNK,TV_INLINE_SPARE));
}
int main(void){
    test_a_chunk_is_reused_only_after_success_and_only_so_many_are_kept();
    test_inline_bytes_share_a_chunk_on_aligned_offsets_and_never_run_past_it();
    test_a_pixel_sampler_or_missing_slot_keeps_the_general_program();
    test_descriptor_reuse_requires_identical_layout_and_all_slots();
    test_ragged_dispatch_covers_every_thread_once();
    test_import_requires_whole_aligned_pages_and_valid_pitch();
    test_reduction_averages_channels_and_clips_partial_blocks();
    test_truncated_and_foreign_cache_headers_are_ignored();
    test_sampler_ids_and_nearest_lod_ties();
    test_viewport_checks_both_edges_and_finite_coordinates();
    test_small_buffer_slabs_are_given_back_and_never_share_a_place();
    test_surface_stride_cannot_escape_allocation();
    test_partial_region_leaves_padding_and_neighbors_alone();
}

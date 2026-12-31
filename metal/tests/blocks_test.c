// Block arithmetic for compressed pictures: a wrong row count reads past the caller's memory.
#include <assert.h>
#include <stdio.h>
#include "../Blocks.h"

static void a_partial_block_counts_as_a_whole_one(void){
    assert(tvBlocks(1,4)==1&&tvBlocks(4,4)==1&&tvBlocks(5,4)==2&&tvBlocks(8192,4)==2048);
    assert(tvBlocks(7,1)==7);
}
static void a_region_may_stop_short_of_a_block_only_at_the_mip_edge(void){
    assert(tvBlockSpan(0,8,16,4));
    assert(tvBlockSpan(8,8,16,4));
    assert(tvBlockSpan(0,2,2,4));    // 2x2 mip level: one whole block stored
    assert(tvBlockSpan(8,2,10,4));   // tail of a 10 wide level
    assert(!tvBlockSpan(2,4,16,4));  // starts inside a block
    assert(!tvBlockSpan(0,6,16,4));  // ends inside a block
    assert(tvBlockSpan(3,5,16,1));   // plain formats take any region
}
static void the_last_row_needs_only_its_own_blocks(void){
    // 10x10 BC1: 3 block rows of 3 blocks, 8 bytes each, caller stride 32
    assert(tvBufferBytes(10,10,4,8,32)==32*2+24);
    assert(tvBufferBytes(4,3,1,4,32)==32*2+16); // plain RGBA8
}
int main(void){
    a_partial_block_counts_as_a_whole_one();
    a_region_may_stop_short_of_a_block_only_at_the_mip_edge();
    the_last_row_needs_only_its_own_blocks();
    puts("Block arithmetic passed.");
    return 0;
}

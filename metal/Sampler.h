// SPDX-License-Identifier: MIT
// Match metal2vulkan's SamplerWord. Nearest ties round down on its 1/64 grid.
static int tvNormalizedDraw(unsigned required,unsigned valid,unsigned pixels){
    return required&&(valid&required)==required&&!(pixels&required);
}
static unsigned samplerLevel(float level){
    return !(level>0)?0:level>=15?15:((unsigned)(level*64)+31)/64;
}
static unsigned samplerLevels(unsigned mip,float low,float high,unsigned anisotropy){
    return (mip<<3)|((anisotropy>1)<<21)|(samplerLevel(low)<<22)|((15-samplerLevel(high))<<26);
}
// Array elements for the nth texture and nth sampler a stage names. The shader
// holds the same numbers as constants (`tesla_heap_index`, metal2vulkan
// lower/emit.rs): fragment from the start, vertex from the end. Change both
// together. 16 or more means full. Sampler 0 is never used: an all-zero ID is nil.
static unsigned imageSlot(unsigned n,int fragment){return n>14?16:fragment?n:14-n;}
static unsigned samplerSlot(unsigned n,int fragment){return n>14?16:fragment?1+n:15-n;}

// SPDX-License-Identifier: MIT
// Keep external row padding out of GPU transfers and guard size arithmetic.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

static inline int tvPackedLayout(size_t w,size_t h,size_t texel,size_t stride,size_t bytes){
    return w && h && w<=8192 && h<=8192 && texel && texel<=16 && stride>=texel*w &&
        stride<=UINT32_MAX && h<=bytes/stride;
}
static inline void tvRows(void *dst,size_t dstPitch,const void *src,size_t srcPitch,
                          size_t rowBytes,size_t height){
    if(rowBytes&&dstPitch==rowBytes&&srcPitch==rowBytes&&height<=SIZE_MAX/rowBytes){
        memcpy(dst,src,rowBytes*height);
        return;
    }
    for(size_t y=0;y<height;y++)
        memcpy((char *)dst+y*dstPitch,(const char *)src+y*srcPitch,rowBytes);
}

// Metal uses a top-left origin. Vulkan receives the lower edge and negative height.
static inline int tvViewport(double x,double y,double w,double h,double nearZ,double farZ,
                             double low,double high,double maxW,double maxH){
    // A negative height turns the picture over. Apple's OpenGL sets (0, 720, 1280, -720), 2026-12-30.
    double top=h<0?y+h:y,tall=h<0?-h:h;
    return w>0 && tall>0 && w<=maxW && tall<=maxH && x>=low && top>=low &&
        x+w<=high && top+tall<=high && nearZ>=0 && nearZ<=1 && farZ>=0 && farZ<=1 &&
        (float)w>0 && (float)tall>0;
}

// Import whole caller-owned pages only. Keep oversized pitches on the row path.
static inline size_t tvImportSize(uintptr_t base,size_t stride,size_t h,size_t texel,size_t available){
    if(!base||(base&4095)||!texel||!stride||stride>65535||stride%texel||!h||h>(8u<<20)/stride)return 0;
    size_t bytes=(stride*h+4095)&~(size_t)4095;
    return bytes<=available?bytes:0;
}
// The whole pages that hold a picture the chip only reads. `start` is where it begins in a mapping whose base lies on a
// page and that has `total` bytes. 0: leave it to the processor. *lead is the picture's place in the first page.
// Small pictures stay with the processor: wiring pages and one more submit cost more than copying them.
static inline size_t tvReadSpan(size_t start,size_t stride,size_t w,size_t h,size_t texel,size_t total,size_t *lead){
    if(!texel||!w||!h||stride%texel||stride>65535||w>stride/texel||start%texel||start>=total||h>(8u<<20)/stride)return 0;
    if(stride*h<(256u<<10)||stride*h>total-start)return 0;
    *lead=start&4095;
    size_t bytes=(*lead+stride*h+4095)&~(size_t)4095;
    return bytes<=(8u<<20)&&bytes<=total-(start-*lead)?bytes:0;
}

// Keep the final partial block on odd dimensions. Inputs are bounded by
// tvPackedLayout. One output strip is written straight into upload memory.
static inline unsigned tvReduction(size_t w,size_t h,size_t channels){
    unsigned scale=1;
    while(w*h*channels>(4u<<20)){
        w=(w+1)/2;h=(h+1)/2;scale*=2;
    }
    return scale;
}
static inline void tvAverage(uint8_t *dst,const uint8_t *src,size_t stride,unsigned w,unsigned h,
                             unsigned channels,unsigned scale,unsigned first,unsigned rows){
    for(unsigned y=first*scale;rows--;y+=scale){
        unsigned endY=y+scale<h?y+scale:h;
        for(unsigned x=0;x<w;x+=scale){
            unsigned endX=x+scale<w?x+scale:w;
            unsigned sum[4]={0},n=(endX-x)*(endY-y);
            for(unsigned j=y;j<endY;j++){
                const uint8_t *p=src+j*stride+x*channels;
                for(unsigned i=x;i<endX;i++)
                    for(unsigned k=0;k<channels;k++)sum[k]+=*p++;
            }
            for(unsigned k=0;k<channels;k++)*dst++=(sum[k]+n/2)/n;
        }
    }
}
// The bridge uses a shared image array. A dynamic fetch or size query
// cannot reliably be attributed to a single Metal binding. Check per stage.
static inline int tvNeedsFullImage(const uint32_t *words,size_t bytes){
    if(!words||bytes<20||bytes%4)return 1;
    for(size_t i=5;i<bytes/4;){
        unsigned op=words[i]&65535,n=words[i]>>16;
        if(!n||n>bytes/4-i)return 1;
        // OpImageFetch, Read, Write, QuerySize[Lod], SparseFetch, SparseRead.
        if(op==95||op==98||op==99||op==103||op==104||op==313||op==320)return 1;
        i+=n;
    }
    return 0;
}

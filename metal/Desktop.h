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
    for(size_t y=0;y<height;y++)
        memcpy((char *)dst+y*dstPitch,(const char *)src+y*srcPitch,rowBytes);
}

// Metal uses a top-left origin. Vulkan receives the lower edge and negative height.
static inline int tvViewport(double x,double y,double w,double h,double nearZ,double farZ,
                             double low,double high,double maxW,double maxH){
    return w>0 && h>0 && w<=maxW && h<=maxH && x>=low && y>=low &&
        x+w<=high && y+h<=high && nearZ>=0 && nearZ<=1 && farZ>=0 && farZ<=1 &&
        (float)w>0 && (float)h>0;
}

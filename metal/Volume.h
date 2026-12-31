// SPDX-License-Identifier: MIT
// 3D textures (2026-12-31): a buffer holds one picture per slice, `image` bytes apart, and the last one may be
// shorter. Copies go slice by slice, so any spacing the caller chose works.
#pragma once
#include <stddef.h>
#include <stdbool.h>
// one: the bytes a single slice reads or writes. block: bytes per texel or compressed block.
static inline bool tvVolumeFits(size_t size,size_t offset,size_t one,size_t image,size_t slices,size_t block){
    if(!slices||offset>size||one>size-offset)return false;
    if(slices==1)return true;
    return image>=one&&!(image%block)&&slices-1<=(size-offset-one)/image;
}

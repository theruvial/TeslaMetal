// SPDX-License-Identifier: MIT
// Compressed pictures are stored as blocks of 4x4 texels (2026-12-31). Every byte count
// is in whole blocks; a plain format is a block of side 1.
#include <stddef.h>
#include <stdbool.h>
static inline size_t tvBlocks(size_t texels,unsigned side){return (texels+side-1)/side;}
// One axis of a copy: starts on a block, and ends on one or at the mip level's edge.
static inline bool tvBlockSpan(size_t first,size_t count,size_t extent,unsigned side){
    return !(first%side)&&(!(count%side)||first+count==extent);
}
// Bytes a caller's buffer must hold: full strides, then the last row without padding.
static inline size_t tvBufferBytes(size_t w,size_t h,unsigned side,size_t block,size_t stride){
    return stride*(tvBlocks(h,side)-1)+tvBlocks(w,side)*block;
}

// SPDX-License-Identifier: MIT
// Where bytes given by value (setVertexBytes and friends) and shader tables go in a shared chunk.
// Each used to be its own kernel allocation, on the thread that draws the desktop.
// 256 keeps the offset exact for uniform descriptors and the chip's constant buffers.
#pragma once
#include <stddef.h>
enum { TV_INLINE_CHUNK=65536, TV_INLINE_ALIGN=256, TV_INLINE_SPARE=16 };
// May a finished command's chunk serve another? Not after a failure, when the chip may not be done with it.
static inline int tvChunkReusable(int failed,size_t size,size_t spare){
    return !failed&&size==TV_INLINE_CHUNK&&spare<TV_INLINE_SPARE;
}
// Offset for n bytes after `used` in a chunk of `size`, or SIZE_MAX if they do not fit.
static inline size_t tvInlineAt(size_t used,size_t n,size_t size){
    size_t at=(used+TV_INLINE_ALIGN-1)&~(size_t)(TV_INLINE_ALIGN-1);
    return at<=size&&n<=size-at?at:(size_t)-1;
}

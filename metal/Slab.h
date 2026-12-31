// SPDX-License-Identifier: MIT
// Which places in the shared slabs of small buffers are taken. No Metal and no lock in here, the caller holds one.
// A slab that empties is handed back as long as another empty one is left: an ordinary program may hold only
// 256 kernel buffers and a third of the chip's memory (chip sharing, 2026-12-30).
#pragma once
#include <stdint.h>
#include <string.h>
enum { SLAB_PLACES=64, SLABS=256 };
typedef struct { uint64_t open[SLABS]; uint8_t made[SLABS]; } SlabBook;
// Places count from 1, 0 is none. The lowest slab with room comes first, so the high ones can empty.
static unsigned slabTake(SlabBook *b){
    for(unsigned i=0;i<SLABS;i++)if(b->made[i]&&b->open[i]){
        unsigned bit=(unsigned)__builtin_ctzll(b->open[i]);
        b->open[i]&=b->open[i]-1;
        return i*SLAB_PLACES+bit+1;
    }
    return 0;
}
// The number of the new slab counted from 1, or 0 at the limit.
static unsigned slabAdd(SlabBook *b,unsigned limit){
    for(unsigned i=0;i<limit&&i<SLABS;i++)if(!b->made[i]){b->made[i]=1;b->open[i]=UINT64_MAX;return i+1;}
    return 0;
}
// The slab to let go, counted from 1, or 0 to keep them all.
static unsigned slabGive(SlabBook *b,unsigned place){
    unsigned at=(place-1)/SLAB_PLACES;
    b->open[at]|=1ull<<(place-1)%SLAB_PLACES;
    if(b->open[at]!=UINT64_MAX)return 0;
    for(unsigned i=0;i<SLABS;i++)if(i!=at&&b->made[i]&&b->open[i]==UINT64_MAX){
        // Keep the lower one, it is the next to be used.
        if(i>at)at=i;
        b->made[at]=0;b->open[at]=0;
        return at+1;
    }
    return 0;
}

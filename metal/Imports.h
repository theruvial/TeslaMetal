// SPDX-License-Identifier: MIT
// Which registrations of a program's memory with the chip are kept (2027-01-01). WindowServer wraps every video picture
// in a new texture, so each one wired and unwired the same 1.4 MB again: 1.8 of the 3.6 ms a picture took. The pictures
// come back in a ring of 24 to 29, and a smaller cache that drops the oldest first never finds one again.
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { TVSlots=40,        // the kernel refuses more than this over all programs
       TVSlotsSafe=8,     // what every kernel version allows
       TVKeptSlots=30 };  // pictures of other programs, the rest stays for the desktop's own
#define TV_IMPORT_BYTES ((size_t)64<<20)
#define TV_KEPT_BYTES ((size_t)40<<20) // it counts against the 128 MiB of system memory the desktop also draws with
#define TV_KEPT_SECONDS 2.0
typedef struct {
    const void *owner;
    void *address;
    size_t bytes;
    uint64_t used;
    double when;
    int busy,kept; // kept: owned by the picture itself, not by one texture
} TVSlot;
// Without the keeping, an entry belongs to one texture and is never found again, so more room only leaves more old pictures
// wired: 720p60 video fell from 54.8 to 51.6 a second when everyone got the 40 (measured 2027-01-01).
static inline int tvSlotMost(int keeping){return keeping?TVSlots:TVSlotsSafe;}
static inline int tvSlotFind(const TVSlot *s,const void *owner){
    for(int n=0;n<TVSlots;n++)if(s[n].owner==owner)return n;
    return -1;
}
static inline int tvSlotOldest(const TVSlot *s,int keptOnly){
    int old=-1;
    for(int n=0;n<TVSlots;n++)if(s[n].owner&&!s[n].busy&&(s[n].kept||!keptOnly)&&(old<0||s[n].used<s[old].used))old=n;
    return old;
}
// What to do before `bytes` more: TVSlotFree and a free slot in *at, TVSlotDrop and the one to let go, or TVSlotNone.
enum { TVSlotNone, TVSlotDrop, TVSlotFree };
static inline int tvSlotRoom(const TVSlot *s,size_t bytes,int kept,int most,int *at){
    const size_t limit=most>TVSlotsSafe?TV_IMPORT_BYTES:TV_IMPORT_BYTES/2;
    size_t total=0,pinned=0,keptBytes=0;
    int count=0,held=0,keptCount=0,empty=-1;
    for(int n=0;n<TVSlots;n++){
        if(!s[n].owner){if(empty<0)empty=n;continue;}
        total+=s[n].bytes;count++;
        if(s[n].busy){pinned+=s[n].bytes;held++;}
        if(s[n].kept){keptBytes+=s[n].bytes;keptCount++;}
    }
    // Do not drop every idle one only to find that the busy ones leave too little.
    if(held>=most||bytes>limit||pinned>limit-bytes)return TVSlotNone;
    if(kept&&(keptCount>=TVKeptSlots||keptBytes+bytes>TV_KEPT_BYTES)){
        *at=tvSlotOldest(s,1);
        return *at<0?TVSlotNone:TVSlotDrop;
    }
    if(count<most&&empty>=0&&total+bytes<=limit){*at=empty;return TVSlotFree;}
    *at=tvSlotOldest(s,0);
    return *at<0?TVSlotNone:TVSlotDrop;
}
static inline int tvSlotStale(const TVSlot *s,double now){
    for(int n=0;n<TVSlots;n++)if(s[n].owner&&s[n].kept&&!s[n].busy&&now-s[n].when>=TV_KEPT_SECONDS)return n;
    return -1;
}
// The whole allocation of a picture, so that both planes and every later fetch ask for the same range. 0: not this way.
static inline size_t tvKeptSpan(uintptr_t base,size_t total){
    return base&&!(base&4095)&&total&&!(total&4095)&&total<=((size_t)8<<20)?total:0;
}

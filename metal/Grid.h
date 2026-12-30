// SPDX-License-Identifier: MIT
// Partition into at most eight disjoint boxes. Running a smaller block along
// each tail axis avoids padded invocations, including at a workgroup barrier.
#pragma once
#include <stdint.h>
typedef struct {uint32_t base[3],groups[3],size[3];} TVBox;
static int tvSplitGrid(const uint64_t t[3],const uint32_t l[3],TVBox boxes[8]){
    for(unsigned i=0;i<3;i++)
        if(!l[i]||l[i]>(i==2?64:512)||t[i]>65535ull*l[i])return -1;
    if(l[0]*l[1]*l[2]>512)return -1;
    int n=0;
    for(unsigned mask=0;mask<8;mask++){
        TVBox b={0};
        for(unsigned i=0;i<3;i++){
            unsigned tail=mask&(1u<<i);
            b.base[i]=tail?t[i]/l[i]:0;
            b.groups[i]=tail?1:t[i]/l[i];
            b.size[i]=tail?t[i]%l[i]:l[i];
            if(!b.size[i]||!b.groups[i])break;
            if(i==2)boxes[n++]=b;
        }
    }
    return n;
}

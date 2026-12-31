// A buffer copy of a 3D region must stay inside the buffer (2026-12-31).
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "../Volume.h"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"volume_test.c:%d\n",__LINE__);exit(1);}}while(0)
int main(void){
    CHECK(tvVolumeFits(64,0,64,0,1,4));                  // one slice: the spacing is not looked at
    CHECK(!tvVolumeFits(63,0,64,0,1,4));
    CHECK(tvVolumeFits(164,0,64,100,2,4));               // the last slice needs no padding after it
    CHECK(!tvVolumeFits(163,0,64,100,2,4));
    CHECK(!tvVolumeFits(1000,0,64,0,2,4));               // slices would land on each other
    CHECK(!tvVolumeFits(1000,0,64,66,2,4));              // not on a texel boundary
    CHECK(!tvVolumeFits(1000,0,64,64,SIZE_MAX,4));       // no overflow
    CHECK(!tvVolumeFits(100,104,4,4,1,4));
    puts("3D buffer layout passed.");
    return 0;
}

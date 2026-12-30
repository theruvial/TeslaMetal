// SPDX-License-Identifier: MIT
// A colour table asked for with length 0 comes back as one that changes nothing; a real 1D array keeps its values.
#import <Foundation/Foundation.h>
#include <stdio.h>
#import <Metal/Metal.h>
#import "TVKMetal.h"
#define CHECK(x) do{if(!(x)){printf("FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(void){@autoreleasepool{
    id<MTLDevice> gpu=TVKMetalCreateDevice();CHECK(gpu);
    MTLTextureDescriptor *d=[MTLTextureDescriptor new];
    d.textureType=MTLTextureType1DArray;d.pixelFormat=MTLPixelFormatR32Float;d.arrayLength=3;d.height=1;d.storageMode=MTLStorageModeManaged;
    d.usage=MTLTextureUsageShaderRead;
    float v[1024],w[1024];
    d.width=256;id<MTLTexture> real=[gpu newTextureWithDescriptor:d];CHECK(real&&real.arrayLength==3&&real.width==256&&real.textureType==MTLTextureType1DArray);
    for(int s=0;s<3;s++){for(int i=0;i<256;i++)v[i]=s*1000+i;
        [real replaceRegion:MTLRegionMake2D(0,0,256,1) mipmapLevel:0 slice:s withBytes:v bytesPerRow:1024 bytesPerImage:1024];}
    for(int s=0;s<3;s++){[real getBytes:w bytesPerRow:1024 bytesPerImage:1024 fromRegion:MTLRegionMake2D(0,0,256,1) mipmapLevel:0 slice:s];
        for(int i=0;i<256;i++)CHECK(w[i]==s*1000+i);}
    puts("PASS 1D array");
    CHECK(![gpu newBufferWithLength:0 options:0]); // refused until an empty table asks for its staging
    d.width=0;id<MTLTexture> none=[gpu newTextureWithDescriptor:d];CHECK(none&&none.width==1024);
    [none replaceRegion:MTLRegionMake2D(0,0,0,1) mipmapLevel:0 slice:0 withBytes:v bytesPerRow:0 bytesPerImage:0];
    for(int s=0;s<3;s++){[none getBytes:w bytesPerRow:4096 bytesPerImage:4096 fromRegion:MTLRegionMake2D(0,0,1024,1) mipmapLevel:0 slice:s];
        CHECK(w[0]==0&&w[1023]==1);for(int i=1;i<1024;i++)CHECK(w[i]>w[i-1]);}
    id<MTLBuffer> staging=[gpu newBufferWithLength:0 options:0];CHECK(staging&&staging.contents);
    id<MTLCommandBuffer> c=[[gpu newCommandQueue] commandBuffer];id<MTLBlitCommandEncoder> e=[c blitCommandEncoder];
    for(int s=0;s<3;s++)[e copyFromBuffer:staging sourceOffset:0 sourceBytesPerRow:0 sourceBytesPerImage:0 sourceSize:MTLSizeMake(0,1,1)
        toTexture:none destinationSlice:s destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
    [e endEncoding];[c commit];[c waitUntilCompleted];CHECK(c.status==MTLCommandBufferStatusCompleted&&!c.error);
    [none getBytes:w bytesPerRow:4096 bytesPerImage:4096 fromRegion:MTLRegionMake2D(0,0,1024,1) mipmapLevel:0 slice:1];
    CHECK(w[0]==0&&w[1023]==1);
    puts("PASS neutral table");
    d.arrayLength=2;CHECK(![gpu newTextureWithDescriptor:d]); // any other empty texture is still refused
    puts("PASS other empty textures refused");
}return 0;}

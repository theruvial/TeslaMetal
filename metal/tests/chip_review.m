// SPDX-License-Identifier: MIT
// Four fixes from the 2027-01-01 code review that only the chip can show: a dispatchThreads grid that is not a
// multiple of the thread width, copies between slices and subresources of one texture, copies of wide 16 byte
// textures, and a submit while the chip is off. Each check compares the bytes itself and prints one line.
//
// Run from the source root: chip-review            (the first three)
//                           chip-review sleep      (also turns the display off and on again: nobody else may be using it)
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
extern id<MTLDevice> TVKMetalCreateDevice(void);

static int failed;
static void report(const char *name,int ok){ printf("{\"test\":\"%s\",\"pass\":%s}\n",name,ok?"true":"false"); fflush(stdout); failed|=!ok; }

static int finish(id<MTLCommandBuffer> c){
    [c commit]; [c waitUntilCompleted];
    if(c.status==MTLCommandBufferStatusError) fprintf(stderr,"command buffer: %s\n",c.error.localizedDescription.UTF8String);
    return c.status==MTLCommandBufferStatusCompleted;
}

// The kernel writes out[i]=i+13. 47 threads in groups of 32 leaves a group of 15, which the layer used to refuse for a
// pipeline that promises multiples of the thread width.
static int dispatch_threads(id<MTLDevice> d,id<MTLCommandQueue> q){
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithURL:[NSURL fileURLWithPath:@"metal/tests/fill.air"] error:&err];
    MTLComputePipelineDescriptor *desc=[MTLComputePipelineDescriptor new];
    desc.computeFunction=[lib newFunctionWithName:@"fill_k"];
    desc.threadGroupSizeIsMultipleOfThreadExecutionWidth=YES;
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithDescriptor:desc options:0 reflection:NULL error:&err];
    id<MTLBuffer> b=[d newBufferWithLength:4*96 options:0];
    if(!p||!b) return 0;
    memset(b.contents,0x55,b.length);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
    uint32_t args[4]={0,2,1,1};
    [e setComputePipelineState:p];
    [e setBytes:args length:sizeof args atIndex:1];
    [e setBuffer:b offset:0 atIndex:0];
    [e dispatchThreads:MTLSizeMake(47,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    [e endEncoding];
    if(!finish(c)) return 0;
    const uint32_t *v=b.contents;
    for(unsigned i=0;i<96;i++) if(v[i]!=(i<47?i+13:0x55555555u)){ fprintf(stderr,"dispatch: word %u is %08x\n",i,v[i]); return 0; }
    return 1;
}

static id<MTLTexture> texture(id<MTLDevice> d,MTLPixelFormat format,unsigned w,unsigned h,unsigned layers,unsigned levels){
    MTLTextureDescriptor *t=[MTLTextureDescriptor new];
    t.textureType=layers>1?MTLTextureType2DArray:MTLTextureType2D;
    t.pixelFormat=format; t.width=w; t.height=h; t.arrayLength=layers; t.mipmapLevelCount=levels;
    t.storageMode=MTLStorageModePrivate;
    t.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    return [d newTextureWithDescriptor:t];
}

static void put(id<MTLBlitCommandEncoder> b,id<MTLBuffer> from,unsigned w,unsigned h,unsigned bytes,id<MTLTexture> t,
                unsigned slice,unsigned level){
    [b copyFromBuffer:from sourceOffset:0 sourceBytesPerRow:w*bytes sourceBytesPerImage:w*h*bytes
           sourceSize:MTLSizeMake(w,h,1) toTexture:t destinationSlice:slice destinationLevel:level destinationOrigin:MTLOriginMake(0,0,0)];
}
static void get(id<MTLBlitCommandEncoder> b,id<MTLTexture> t,unsigned slice,unsigned level,unsigned w,unsigned h,
                unsigned bytes,id<MTLBuffer> to){
    [b copyFromTexture:t sourceSlice:slice sourceLevel:level sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(w,h,1)
              toBuffer:to destinationOffset:0 destinationBytesPerRow:w*bytes destinationBytesPerImage:w*h*bytes];
}

// One array texture: slice 0 copied to slice 2, a 32x32 corner of slice 0 copied into level 1 of slice 0, and slices 1
// and 3 cleared as the two colour targets of one pass.
static int subresources(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLTexture> t=texture(d,MTLPixelFormatRGBA8Unorm,64,64,4,2);
    id<MTLBuffer> src=[d newBufferWithLength:64*64*4 options:0];
    id<MTLBuffer> two=[d newBufferWithLength:64*64*4 options:0], mip=[d newBufferWithLength:32*32*4 options:0];
    id<MTLBuffer> one=[d newBufferWithLength:64*64*4 options:0], three=[d newBufferWithLength:64*64*4 options:0];
    if(!t||!src||!two||!mip||!one||!three) return 0;
    uint32_t *s=src.contents;
    for(unsigned y=0;y<64;y++) for(unsigned x=0;x<64;x++) s[y*64+x]=0xff000000u|(y<<8)|x;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[c blitCommandEncoder];
    put(b,src,64,64,4,t,0,0);
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(64,64,1)
             toTexture:t destinationSlice:2 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(16,16,0) sourceSize:MTLSizeMake(32,32,1)
             toTexture:t destinationSlice:0 destinationLevel:1 destinationOrigin:MTLOriginMake(0,0,0)];
    [b endEncoding];
    MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
    for(unsigned i=0;i<2;i++){
        pass.colorAttachments[i].texture=t;
        pass.colorAttachments[i].slice=i?3:1;
        pass.colorAttachments[i].loadAction=MTLLoadActionClear;
        pass.colorAttachments[i].storeAction=MTLStoreActionStore;
        pass.colorAttachments[i].clearColor=i?MTLClearColorMake(0,1,0,1):MTLClearColorMake(1,0,0,1);
    }
    id<MTLRenderCommandEncoder> r=[c renderCommandEncoderWithDescriptor:pass];
    if(!r){ fprintf(stderr,"subresources: the pass with two slices of one texture was refused\n"); return 0; }
    [r endEncoding];
    b=[c blitCommandEncoder];
    get(b,t,2,0,64,64,4,two); get(b,t,0,1,32,32,4,mip); get(b,t,1,0,64,64,4,one); get(b,t,3,0,64,64,4,three);
    [b endEncoding];
    if(!finish(c)) return 0;
    if(memcmp(two.contents,src.contents,64*64*4)){ fprintf(stderr,"subresources: slice 2 differs\n"); return 0; }
    const uint32_t *m=mip.contents;
    for(unsigned y=0;y<32;y++) for(unsigned x=0;x<32;x++) if(m[y*32+x]!=s[(y+16)*64+x+16]){ fprintf(stderr,"subresources: level 1 differs at %u,%u\n",x,y); return 0; }
    for(unsigned i=0;i<64*64;i++) if(((uint32_t *)one.contents)[i]!=0xff0000ffu||((uint32_t *)three.contents)[i]!=0xff00ff00u){
        fprintf(stderr,"subresources: cleared slices are %08x %08x\n",((uint32_t *)one.contents)[i],((uint32_t *)three.contents)[i]); return 0; }
    return 1;
}

// RGBA32Uint, 8192 across: 131072 bytes a row. Upload, copy a part that starts past byte 65536 to another such place,
// read back and compare every word.
static int wide_texture(id<MTLDevice> d,id<MTLCommandQueue> q){
    const unsigned W=8192,H=64,from=5000,to=4100,n=3000;
    id<MTLTexture> a=texture(d,MTLPixelFormatRGBA32Uint,W,H,1,1), z=texture(d,MTLPixelFormatRGBA32Uint,W,H,1,1);
    id<MTLBuffer> src=[d newBufferWithLength:W*H*16 options:0], zero=[d newBufferWithLength:W*H*16 options:0];
    id<MTLBuffer> back=[d newBufferWithLength:W*H*16 options:0], whole=[d newBufferWithLength:W*H*16 options:0];
    if(!a||!z||!src||!zero||!back||!whole){ fprintf(stderr,"wide: no %ux%u texture\n",W,H); return 0; }
    uint32_t *s=src.contents;
    for(unsigned y=0;y<H;y++) for(unsigned x=0;x<W;x++) for(unsigned k=0;k<4;k++) s[(y*W+x)*4+k]=(y<<20)|(x<<4)|k;
    memset(zero.contents,0,zero.length);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[c blitCommandEncoder];
    put(b,src,W,H,16,a,0,0); put(b,zero,W,H,16,z,0,0);
    [b copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(from,0,0) sourceSize:MTLSizeMake(n,H,1)
             toTexture:z destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(to,0,0)];
    get(b,a,0,0,W,H,16,back); get(b,z,0,0,W,H,16,whole);
    [b endEncoding];
    if(!finish(c)) return 0;
    if(memcmp(back.contents,src.contents,src.length)){ fprintf(stderr,"wide: upload and read back differ\n"); return 0; }
    const uint32_t *w=whole.contents;
    for(unsigned y=0;y<H;y++) for(unsigned x=0;x<W;x++) for(unsigned k=0;k<4;k++){
        const uint32_t want=x>=to&&x<to+n?s[(y*W+x-to+from)*4+k]:0;
        if(w[(y*W+x)*4+k]!=want){ fprintf(stderr,"wide: %u,%u word %u is %08x, not %08x\n",x,y,k,w[(y*W+x)*4+k],want); return 0; }
    }
    return 1;
}

static int fill_once(id<MTLCommandQueue> q,id<MTLBuffer> b,uint8_t value){
    memset(b.contents,0,b.length);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> e=[c blitCommandEncoder];
    [e fillBuffer:b range:NSMakeRange(0,b.length) value:value];
    [e endEncoding];
    return finish(c)&&((uint8_t *)b.contents)[b.length-1]==value;
}

// With the display off the GPU driver parks the chip and answers a submit with busy. That batch may fail; the program
// has to keep its device and work again once the display is on.
static int off_submit(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLBuffer> b=[d newBufferWithLength:4096 options:0];
    if(!b||!fill_once(q,b,1)) return 0;
    if(system("/usr/bin/pmset displaysleepnow")) return 0;
    sleep(6);
    const int off=fill_once(q,b,2);
    system("/usr/bin/caffeinate -u -t 5");
    sleep(2);
    printf("{\"note\":\"submit with the display off %s\"}\n",off?"ran":"failed");
    int after=fill_once(q,b,3) && fill_once(q,b,4);
    if(!after) fprintf(stderr,"off: the program did not work again after the display came back\n");
    return after;
}

int main(int argc,char **argv){
    @autoreleasepool{
        id<MTLDevice> d=TVKMetalCreateDevice();
        id<MTLCommandQueue> q=[d newCommandQueue];
        if(!d||!q){ report("device",0); return 1; }
        alarm(120); // a hang ends the program instead of the turn
        report("dispatch_threads",dispatch_threads(d,q));
        report("subresources",subresources(d,q));
        report("wide",wide_texture(d,q));
        if(argc==2&&!strcmp(argv[1],"sleep")) report("off_submit",off_submit(d,q));
        return failed;
    }
}

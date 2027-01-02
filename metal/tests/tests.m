/* SPDX-License-Identifier: MIT
 * Run probes in increasing order of GPU risk. Stop on the first failure. */
#include "render.h"
#include <stdlib.h>
#include <unistd.h>
#import <dispatch/dispatch.h>
#import <QuartzCore/QuartzCore.h>
#include "reference.h"
#include "imports.h"
#import <IOSurface/IOSurface.h>
extern id<MTLDevice> TVKMetalCreateDevice(void);

// Run explicitly with TVK_HOST_BUFFERS=1 on a build with the matching Vulkan driver.
static int nocopy_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    void *p=NULL;
    if(posix_memalign(&p,4096,8192))return 0;
    __block int calls=0;
    __block int valid=1;
    int ok=0;
    @autoreleasepool {
        void (^release)(void *,NSUInteger)=^(void *ptr,NSUInteger n){
            valid&=ptr==p&&n==8192;
            if(n==8192&&ptr==p&&calls==0){
                for(unsigned i=0;i<8192;i++)
                    valid&=((unsigned char *)ptr)[i]==(i<4096?0x29:0x53);
            }
            calls++;
            if(calls==1)free(p);
        };
        if([d newBufferWithBytesNoCopy:(char *)p+1 length:4096 options:0 deallocator:release]||
           [d newBufferWithBytesNoCopy:p length:4095 options:0 deallocator:release]||
           [d newBufferWithBytesNoCopy:p length:8192 options:MTLResourceStorageModePrivate deallocator:release]||
           calls)return 0;
        id<MTLBuffer> a=[d newBufferWithBytesNoCopy:p length:8192 options:0 deallocator:release];
        if(!a){if(!calls)free(p);return 0;}
        if(a.contents!=p||a.length!=8192||calls)return 0;
        id<MTLBuffer> b=[d newBufferWithLength:8192 options:0];
        if(!b||!b.contents)return 0;
        id<MTLTexture> tex=image2d(d,MTLPixelFormatRGBA8Unorm,64,32,MTLTextureUsageShaderRead);
        if(!tex)return 0;
        memset(p,0,8192);
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
        if(!e)return 0;
        [e copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:8192];
        [e copyFromBuffer:a sourceOffset:0 sourceBytesPerRow:256 sourceBytesPerImage:8192
            sourceSize:(MTLSize){64,32,1} toTexture:tex destinationSlice:0 destinationLevel:0
            destinationOrigin:(MTLOrigin){0,0,0}];
        [e fillBuffer:a range:NSMakeRange(4096,4096) value:0x53];
        [e endEncoding];
        memset(p,0x29,8192);
        __block int held=0;
        [cmd addCompletedHandler:^(id<MTLCommandBuffer> c){(void)c;held=calls==0;}];
        a=nil;
        if(calls||!submit(cmd)||!held)return 0;
        unsigned char pixels[8192]={0};
        [tex getBytes:pixels bytesPerRow:256 fromRegion:MTLRegionMake2D(0,0,64,32) mipmapLevel:0];
        for(unsigned i=0;i<8192;i++)if(((unsigned char *)b.contents)[i]!=0x29||pixels[i]!=0x29)return 0;
        ok=1;
    }
    return ok&&valid&&calls==1;
}

static int copy_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    uint32_t data[128], want[128]={0};
    for (int i=0;i<128;i++) data[i]=0x127a8d01u*i;
    id<MTLBuffer> a=shared(d,data,sizeof data), b=shared(d,want,sizeof want);
    if (!a || !b || !b.contents || b.length!=sizeof want) return 0;
    memcpy(want+7,data+3,400);
    id<MTLCommandBuffer> cmd=[q commandBuffer];
    id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
    if (!e) return 0;
    [e copyFromBuffer:a sourceOffset:12 toBuffer:b destinationOffset:28 size:400];
    [e endEncoding];
    __block int completions=0;
    [cmd addCompletedHandler:^(id<MTLCommandBuffer> done) {
        if (done.status==MTLCommandBufferStatusCompleted) completions++;
    }];
    return submit(cmd) && completions==1 && !memcmp(want,b.contents,sizeof want);
}

static int signaled(dispatch_semaphore_t sem,int milliseconds)
{
    return !dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,milliseconds*NSEC_PER_MSEC));
}

// Hold completion one while dropping the caller's references to the second
// command and its buffer. Commit four must wait until a slot is released.
static int flight_probe(id<MTLDevice> d)
{
    id<MTLCommandQueue> q=[d newCommandQueueWithMaxCommandBufferCount:3];
    id<MTLCommandBuffer> first=[q commandBuffer], third=[q commandBuffer], fourth=[q commandBuffer];
    if (!first || !third || !fourth) return 0;
    dispatch_semaphore_t entered=dispatch_semaphore_create(0), resume=dispatch_semaphore_create(0);
    dispatch_semaphore_t trying=dispatch_semaphore_create(0), returned=dispatch_semaphore_create(0);
    __block int order=0;
    [first addScheduledHandler:^(id<MTLCommandBuffer> c){
        if (c.status==MTLCommandBufferStatusScheduled) order=1;
    }];
    [first addCompletedHandler:^(id<MTLCommandBuffer> c){
        dispatch_semaphore_signal(entered);
        if (signaled(resume,5000) && order==1 && !c.error) order=2;
    }];
    [first commit];
    if (!signaled(entered,5000)) return 0;
    [first waitUntilScheduled];
    __weak id<MTLBuffer> borrowed;
    @autoreleasepool {
        unsigned bytes=0;
        id<MTLBuffer> b=shared(d,&bytes,sizeof bytes);
        borrowed=b;
        id<MTLCommandBuffer> second=[q commandBuffer];
        id<MTLBlitCommandEncoder> e=[second blitCommandEncoder];
        if (!b || !e) { dispatch_semaphore_signal(resume); return 0; }
        [e fillBuffer:b range:NSMakeRange(0,4) value:0x42];
        [e endEncoding];
        [second addCompletedHandler:^(id<MTLCommandBuffer> c){
            id<MTLBuffer> live=borrowed;
            if (!c.error && order==2 && live && *(unsigned *)live.contents==0x42424242) order=3;
        }];
        [second commit];
    }
    [third addCompletedHandler:^(id<MTLCommandBuffer> c){ if (!c.error && order==3) order=4; }];
    [fourth addCompletedHandler:^(id<MTLCommandBuffer> c){ if (!c.error && order==4) order=5; }];
    [third commit];
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT,0),^{
        dispatch_semaphore_signal(trying);
        [fourth commit];
        dispatch_semaphore_signal(returned);
    });
    int blocked=signaled(trying,2000) && !signaled(returned,100) && borrowed!=nil;
    dispatch_semaphore_signal(resume);
    if (!blocked || !signaled(returned,5000)) return 0;
    [fourth waitUntilCompleted];
    return order==5 && !fourth.error;
}

// Dedicated probe only. With tvkmb=16 and full PT, five simultaneous
// 4 MiB images cannot fit in the 14 MiB pool. Write all before reading
// any so an accidental alias cannot silently pass.
static int spill_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    id<MTLRenderPipelineState> paint=pipeline(d,MTLPixelFormatRGBA8Unorm,0,0,0);
    id<MTLRenderPipelineState> sample=pipeline(d,MTLPixelFormatRGBA8Unorm,0,1,0);
    id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    id<MTLTexture> out=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageRenderTarget);
    if (!paint||!sample||!sampler||!out) return 0;
    struct point v[]={{{-1,-1,0,1},{.5,.5,0,1}},{{3,-1,0,1},{.5,.5,0,1}},{{-1,3,0,1},{.5,.5,0,1}}};
    id<MTLBuffer> uv=shared(d,v,sizeof v);
    if (!uv) return 0;
    for (unsigned cycle=0;cycle<2;cycle++) @autoreleasepool {
        id<MTLTexture> t[5]={nil};
        for (unsigned i=0;i<5;i++) {
            t[i]=image2d(d,MTLPixelFormatRGBA8Unorm,1024,1024,MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead);
            if (!t[i]) return 0;
            unsigned bits=cycle?6-i:i+1;
            for (unsigned j=0;j<3;j++) for (unsigned k=0;k<3;k++) v[j].color[k]=(bits>>k)&1;
            id<MTLBuffer> vb=shared(d,v,sizeof v);
            id<MTLCommandBuffer> cmd=[q commandBuffer];
            MTLRenderPassDescriptor *rp=pass(t[i],nil);
            rp.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,0);
            id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
            if (!vb||!e) return 0;
            [e setRenderPipelineState:paint];[e setVertexBuffer:vb offset:0 atIndex:0];
            [e setViewport:(MTLViewport){0,0,1024,1024,0,1}];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [e endEncoding];
            if (!submit(cmd)) return 0;
        }
        for (unsigned i=0;i<5;i++) {
            unsigned bits=cycle?6-i:i+1;
            uint8_t want[]={bits&1?255:0,bits&2?255:0,bits&4?255:0,255},got[4]={0};
            [t[i] getBytes:got bytesPerRow:4 fromRegion:MTLRegionMake2D(1023,1023,1,1) mipmapLevel:0];
            if (memcmp(got,want,4)) return 0;
            id<MTLCommandBuffer> cmd=[q commandBuffer];
            MTLRenderPassDescriptor *rp=pass(out,nil);
            rp.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,0);
            id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
            if (!e) return 0;
            [e setRenderPipelineState:sample];[e setVertexBuffer:uv offset:0 atIndex:0];
            [e setViewport:(MTLViewport){0,0,2,2,0,1}];
            [e setFragmentTexture:t[i] atIndex:0];[e setFragmentSamplerState:sampler atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [e endEncoding];
            if (!submit(cmd)) return 0;
            uint8_t observed[4]={0};
            [out getBytes:observed bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
            if (memcmp(observed,want,4)) return 0;
        }
    }
    return 1;
}

static int pixels(id<MTLDevice> d,id<MTLCommandQueue> q,enum probe k)
{
    id<MTLTexture> color=image2d(d,MTLPixelFormatRGBA8Unorm,WIDTH,HEIGHT,MTLTextureUsageRenderTarget);
    if (!color) return 0;
    id<MTLTexture> depth=nil, tex=nil;
    id<MTLDepthStencilState> z=nil;
    id<MTLSamplerState> sampler=nil;
    id<MTLBuffer> vb=nil, ib=nil;
    id<MTLRenderPipelineState> p=nil;
    if (k!=CLEAR) {
        p=pipeline(d,color.pixelFormat,k==CUBE,k==TEXTURE,k==BLEND);
        if (!p) return 0;
    }
    if (k==CUBE) {
        struct scene s;
        geometry(&s);
        vb=shared(d,s.vertices,sizeof s.vertices);
        ib=shared(d,s.indices,sizeof s.indices);
        depth=image2d(d,MTLPixelFormatDepth32Float,WIDTH,HEIGHT,MTLTextureUsageRenderTarget);
        z=depth_state(d);
        if (!vb || !ib || !depth || !z) return 0;
    } else if (k!=CLEAR) {
        struct point t[]={
            {{-.75,.75,.5,1},{0,0,1,1}},{{.75,.75,.5,1},{1,0,0,1}},
            {{-.75,-.75,.5,1},{0,1,0,1}}
        };
        if (k==BLEND) for (int i=0;i<3;i++)
            memcpy(t[i].color,(float[]){1,0,0,.5},sizeof t[i].color);
        vb=shared(d,t,sizeof t);
        if (!vb) return 0;
    }
    if (k==TEXTURE) {
        const uint8_t table[]={255,255,0,255, 0,255,0,255, 255,0,0,255, 0,0,0,255};
        tex=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageShaderRead);
        sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
        if (!tex || !sampler) return 0;
        [tex replaceRegion:MTLRegionMake2D(0,0,2,2) mipmapLevel:0 withBytes:table bytesPerRow:8];
    }
    id<MTLCommandBuffer> cmd=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:pass(color,depth)];
    if (!e) return 0;
    if (p) {
        [e setRenderPipelineState:p];
        [e setViewport:(MTLViewport){0,0,WIDTH,HEIGHT,0,1}];
        [e setScissorRect:(MTLScissorRect){0,0,WIDTH,HEIGHT}];
        if (k==CUBE) draw_cube(e,vb,ib,z,WIDTH,HEIGHT,0,0);
        else {
            [e setVertexBuffer:vb offset:0 atIndex:0];
            if (tex) {
                [e setFragmentTexture:tex atIndex:0];
                [e setFragmentSamplerState:sampler atIndex:0];
            }
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    }
    [e endEncoding];
    if (!submit(cmd)) return 0;
    uint8_t actual[WIDTH*HEIGHT*4]={0};
    [color getBytes:actual bytesPerRow:WIDTH*4 fromRegion:MTLRegionMake2D(0,0,WIDTH,HEIGHT) mipmapLevel:0];
    return verify(k,actual);
}

// Separate hardware step after nocopy. Compare with the ordinary cube oracle.
static int nocopy_draw_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    struct scene s;
    geometry(&s);
    if(sizeof s.vertices>4096||sizeof s.indices>4096)return 0;
    void *p=NULL;
    if(posix_memalign(&p,4096,12288))return 0;
    id<MTLBuffer> a=[d newBufferWithBytesNoCopy:p length:12288 options:0
        deallocator:^(void *ptr,NSUInteger length){(void)length;free(ptr);}];
    if(!a){free(p);return 0;}
    if(a.contents!=p)return 0;
    id<MTLTexture> color=image2d(d,MTLPixelFormatRGBA8Unorm,WIDTH,HEIGHT,MTLTextureUsageRenderTarget);
    id<MTLTexture> depth=image2d(d,MTLPixelFormatDepth32Float,WIDTH,HEIGHT,MTLTextureUsageRenderTarget);
    id<MTLRenderPipelineState> state=pipeline(d,color.pixelFormat,YES,NO,NO);
    id<MTLDepthStencilState> z=depth_state(d);
    if(!color||!depth||!state||!z)return 0;
    for(int repeat=0;repeat<3;repeat++){
        memset(p,0,12288);
        memcpy(p,s.vertices,sizeof s.vertices);
        memcpy((char *)p+4096,s.indices,sizeof s.indices);
        float *matrix=(float *)((char *)p+8192);
        camera(matrix,WIDTH,HEIGHT,0);
        if(repeat==1)matrix[12]+=100.0f; // clip the cube, then restore the same bytes
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:pass(color,depth)];
        if(!e)return 0;
        [e setRenderPipelineState:state];
        [e setViewport:(MTLViewport){0,0,WIDTH,HEIGHT,0,1}];
        [e setScissorRect:(MTLScissorRect){0,0,WIDTH,HEIGHT}];
        [e setVertexBuffer:a offset:0 atIndex:0];
        [e setVertexBuffer:a offset:8192 atIndex:1];
        [e setDepthStencilState:z];
        [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:36
            indexType:MTLIndexTypeUInt16 indexBuffer:a indexBufferOffset:4096];
        [e endEncoding];
        if(!submit(cmd))return 0;
        uint8_t actual[WIDTH*HEIGHT*4]={0};
        [color getBytes:actual bytesPerRow:WIDTH*4 fromRegion:MTLRegionMake2D(0,0,WIDTH,HEIGHT) mipmapLevel:0];
        if(!verify(repeat==1?CLEAR:CUBE,actual))return 0;
    }
    return 1;
}

// Video surfaces keep brightness and colour in two planes. Read each one through
// the chip, unchanged, then changed: an unchanged surface is not uploaded again,
// so a stale copy would show in the third round.
static int planes_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    NSDictionary *luma=@{@"IOSurfacePlaneWidth":@8,@"IOSurfacePlaneHeight":@4,@"IOSurfacePlaneBytesPerElement":@1,
        @"IOSurfacePlaneBytesPerRow":@64,@"IOSurfacePlaneOffset":@0,@"IOSurfacePlaneSize":@256};
    NSDictionary *chroma=@{@"IOSurfacePlaneWidth":@4,@"IOSurfacePlaneHeight":@2,@"IOSurfacePlaneBytesPerElement":@2,
        @"IOSurfacePlaneBytesPerRow":@64,@"IOSurfacePlaneOffset":@256,@"IOSurfacePlaneSize":@128};
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@8,(__bridge NSString *)kIOSurfaceHeight:@4,
        (__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'420f'),@"IOSurfaceAllocSize":@4096,
        @"IOSurfacePlaneInfo":@[luma,chroma]};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s || IOSurfaceGetPlaneCount(s)!=2) return 0;
    id<MTLTexture> t[2];
    for (int i=0;i<2;i++) {
        MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
            i?MTLPixelFormatRG8Unorm:MTLPixelFormatR8Unorm width:i?4:8 height:i?2:4 mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;
        desc.usage=MTLTextureUsageShaderRead;
        t[i]=[d newTextureWithDescriptor:desc iosurface:s plane:i];
        if (!t[i] || t[i].iosurfacePlane!=(NSUInteger)i) return 0;
    }
    int ok=1;
    for (int round=0;round<3 && ok;round++) {
        uint8_t mark=round==2?0x70:0x10, zero[48]={0};
        if (round!=1) {
            if (IOSurfaceLock(s,0,NULL)) return 0;
            for (int i=0;i<2;i++) for (int y=0;y<(i?2:4);y++) for (int x=0;x<8;x++)
                ((uint8_t *)IOSurfaceGetBaseAddressOfPlane(s,i))[y*IOSurfaceGetBytesPerRowOfPlane(s,i)+x]=mark+i*0x40+y*8+x;
            if (IOSurfaceUnlock(s,0,NULL)) return 0;
        }
        id<MTLBuffer> b=shared(d,zero,sizeof zero);
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLBlitCommandEncoder> blit=[cmd blitCommandEncoder];
        for (int i=0;i<2;i++)
            [blit copyFromTexture:t[i] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                sourceSize:MTLSizeMake(i?4:8,i?2:4,1) toBuffer:b destinationOffset:i*32
                destinationBytesPerRow:8 destinationBytesPerImage:i?16:32];
        [blit endEncoding];
        if (!submit(cmd)) return 0;
        const uint8_t *got=b.contents;
        for (int i=0;i<2;i++) for (int y=0;y<(i?2:4);y++) for (int x=0;x<8;x++)
            ok&=got[i*32+y*8+x]==(uint8_t)(mark+i*0x40+y*8+x);
        if (!ok) fprintf(stderr,"planes round %d differs\n",round);
    }
    CFRelease(s);
    return ok;
}

// Encode both commands first. An external change before submission must be
// visible through the view. The second completion must see stored BGRA bytes.
static int desktop_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    if (![d supportsTextureSampleCount:1] || ![d supportsTextureSampleCount:4] || [d supportsTextureSampleCount:2] ||
        ![d newSharedEvent] || ![d newFence] || [d newHeapWithDescriptor:[MTLHeapDescriptor new]]) return 0;
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@8,
        (__bridge NSString *)kIOSurfaceHeight:@4, (__bridge NSString *)kIOSurfaceBytesPerElement:@4,
        (__bridge NSString *)kIOSurfaceBytesPerRow:@64, (__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s) return 0;
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:8 height:4 mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget|MTLTextureUsagePixelFormatView;
    __attribute__((objc_precise_lifetime)) id<MTLTexture> t=[d newTextureWithDescriptor:desc iosurface:s plane:0];
    id<MTLTexture> bad=[d newTextureWithDescriptor:desc iosurface:s plane:1];
    CFRelease(s);
    if (!t || bad || t.iosurface!=s || t.iosurfacePlane) return 0;
    id<MTLTexture> v=[t newTextureViewWithPixelFormat:t.pixelFormat textureType:MTLTextureType2D
        levels:NSMakeRange(0,1) slices:NSMakeRange(0,1)];
    if (!v || v.parentTexture!=t || v.iosurface!=s || ![t newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm]) return 0;
    id<MTLTexture> snapshot=image2d(d,t.pixelFormat,8,4,MTLTextureUsageShaderRead);
    uint8_t zero[16]={0};
    id<MTLBuffer> b=shared(d,zero,sizeof zero);
    id<MTLCommandBuffer> first=[q commandBuffer], second=[q commandBuffer];
    id<MTLBlitCommandEncoder> blit=[first blitCommandEncoder];
    if (!snapshot || !b || !blit || !second) return 0;
    [blit copyFromTexture:v sourceSlice:0 sourceLevel:0 toTexture:snapshot destinationSlice:0
        destinationLevel:0 sliceCount:1 levelCount:1];
    [blit fillBuffer:b range:NSMakeRange(4,8) value:0x5a];
    [blit endEncoding];
    id<MTLRenderCommandEncoder> draw=[second renderCommandEncoderWithDescriptor:pass(v,nil)];
    if (!draw) return 0;
    MTLViewport vp={0,0,8,4,0,1};
    MTLScissorRect rect={2,1,4,2};
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,v.pixelFormat,0,0,1);
    if (!pd) return 0;
    pd.colorAttachments[0].sourceRGBBlendFactor=MTLBlendFactorOne;
    NSError *error=nil;
    id<MTLRenderPipelineState> pipelineState=[d newRenderPipelineStateWithDescriptor:pd
        options:MTLPipelineOptionNone reflection:NULL error:&error];
    // Oversized triangle covers the viewport. Only the center rectangle changes.
    struct point vertices[]={
        {{-1,-1,.5,1},{.5,0,0,.5}},{{3,-1,.5,1},{.5,0,0,.5}},{{-1,3,.5,1},{.5,0,0,.5}}
    };
    id<MTLBuffer> vb=shared(d,vertices,sizeof vertices);
    if (!pipelineState || error || !vb) return 0;
    [draw setRenderPipelineState:pipelineState];
    [draw setVertexBuffer:vb offset:0 atIndex:0];
    [draw setViewports:&vp count:1];
    [draw setScissorRects:&rect count:1];
    [draw drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [draw endEncoding];
    if (IOSurfaceLock(s,0,NULL)) return 0;
    size_t pitch=IOSurfaceGetBytesPerRow(s);
    memset(IOSurfaceGetBaseAddress(s),0x37,4*pitch);
    if (IOSurfaceUnlock(s,0,NULL)) return 0;
    __block int order=0;
    [first addCompletedHandler:^(id<MTLCommandBuffer> cmd){
        if (cmd.status==MTLCommandBufferStatusCompleted && order==0) order=1;
    }];
    [second addCompletedHandler:^(id<MTLCommandBuffer> cmd){
        uint8_t pixel[4]={0};
        [t getBytes:pixel bytesPerRow:4 bytesPerImage:0 fromRegion:MTLRegionMake2D(7,3,1,1) mipmapLevel:0 slice:0];
        if (cmd.status==MTLCommandBufferStatusCompleted && order==1 &&
            !memcmp(pixel,(uint8_t[]){255,0,0,255},4)) order=2;
    }];
    [first commit];
    [second commit];
    [second waitUntilCompleted];
    if (first.error || second.error || order!=2) return 0;
    memset(zero+4,0x5a,8);
    if (memcmp(b.contents,zero,sizeof zero)) return 0;
    uint8_t copy[128]={0};
    [snapshot getBytes:copy bytesPerRow:32 fromRegion:MTLRegionMake2D(0,0,8,4) mipmapLevel:0];
    for (unsigned i=0;i<sizeof copy;i++) if (copy[i]!=0x37) return 0;
    if (IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL)) return 0;
    const uint8_t *data=IOSurfaceGetBaseAddress(s);
    int ok=1;
    for (size_t y=0;y<4;y++) {
        const uint8_t *row=data+y*pitch;
        for (size_t x=0;x<8;x++) {
            const uint8_t *p=row+x*4;
            if (x>=2 && x<6 && y>=1 && y<3) {
                if (p[0]<127 || p[0]>128 || p[1] || p[2]<127 || p[2]>128 || p[3]!=255) ok=0;
            } else if (memcmp(p,(uint8_t[]){255,0,0,255},4)) ok=0;
        }
        for (size_t x=32;x<pitch;x++) if (row[x]!=0x37) ok=0;
    }
    return !IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL) && ok;
}

// Another process reads a shared picture as soon as it hears that the work was
// committed, without waiting for this command. Screenshots of the desktop had
// black bands from the top when the picture was stored later (2026-12-29).
static int handoff_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    enum {W=1280,H=800};
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@(W),(__bridge NSString *)kIOSurfaceHeight:@(H),
        (__bridge NSString *)kIOSurfaceBytesPerElement:@4,(__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    int ok=1;
    for (int round=0;round<8 && ok;round++) @autoreleasepool {
        IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
        if (!s) return 0;
        MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:W height:H mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;
        desc.usage=MTLTextureUsageRenderTarget;
        id<MTLTexture> t=[d newTextureWithDescriptor:desc iosurface:s plane:0];
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=t?[cmd renderCommandEncoderWithDescriptor:pass(t,nil)]:nil;
        if (!e) {CFRelease(s);return 0;}
        [e endEncoding];
        [cmd commit];
        unsigned empty=0;
        if (IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL)) ok=0;
        else {
            const uint8_t *p=IOSurfaceGetBaseAddress(s);
            for (int y=0;y<H;y++) empty+=!*(const uint32_t *)(p+y*IOSurfaceGetBytesPerRow(s));
            IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL);
        }
        [cmd waitUntilCompleted];
        if (cmd.error || empty) {fprintf(stderr,"handoff round %d: %u of %d rows empty\n",round,empty,H);ok=0;}
        CFRelease(s);
    }
    return ok;
}

// Video: a new surface and a new texture for every picture, all of one shape. The layer reuses the image behind them
// (Spare.inc), so each round must show its own surface and nothing of the one before. Prints the time a round takes.
static int pictures_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    enum {W=1280,H=720,ROUNDS=60};
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@(W),(__bridge NSString *)kIOSurfaceHeight:@(H),
        (__bridge NSString *)kIOSurfaceBytesPerElement:@2,(__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'2C08')};
    id<MTLBuffer> out=[d newBufferWithLength:W*H*2 options:0];
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm
        width:W height:H mipmapped:NO];
    desc.usage=MTLTextureUsageShaderRead;
    double making=0;
    unsigned wrong=0;
    for (int round=0;round<ROUNDS && !wrong;round++) @autoreleasepool {
        IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
        if (!s || !out || IOSurfaceLock(s,0,NULL)) return 0;
        size_t row=IOSurfaceGetBytesPerRow(s);
        uint8_t *p=IOSurfaceGetBaseAddress(s);
        for (int y=0;y<H;y++) for (int x=0;x<W;x++) ((uint16_t *)(p+y*row))[x]=(uint16_t)(round*1031+y*127+x);
        IOSurfaceUnlock(s,0,NULL);
        double from=CACurrentMediaTime();
        id<MTLTexture> t=[d newTextureWithDescriptor:desc iosurface:s plane:0];
        making+=CACurrentMediaTime()-from;
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLBlitCommandEncoder> e=t?[cmd blitCommandEncoder]:nil;
        if (!e) {CFRelease(s);return 0;}
        [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1)
            toBuffer:out destinationOffset:0 destinationBytesPerRow:W*2 destinationBytesPerImage:W*H*2];
        [e endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        const uint16_t *got=out.contents;
        for (int y=0;y<H;y+=7) for (int x=0;x<W;x+=5) wrong+=got[y*W+x]!=(uint16_t)(round*1031+y*127+x);
        if (cmd.error || wrong) fprintf(stderr,"pictures round %d: %u wrong pixels\n",round,wrong);
        wrong+=cmd.error!=nil;
        CFRelease(s);
    }
    printf("making a picture's texture: %.2f ms\n",1000*making/ROUNDS);
    return !wrong;
}

@protocol TVImportProbe
- (BOOL)hasSurfaceImport;
@end
static id<MTLTexture> store_target(id<MTLDevice> d,int pitch)
{
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@64,(__bridge NSString *)kIOSurfaceHeight:@16,
        (__bridge NSString *)kIOSurfaceBytesPerElement:@4,(__bridge NSString *)kIOSurfaceBytesPerRow:@(pitch),
        (__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s) return nil;
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:64 height:16 mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc iosurface:s plane:0];
    CFRelease(s);
    return t;
}
static int clear_shared(id<MTLCommandQueue> q,id<MTLTexture> t,int imported)
{
    if (!t) return 0;
    id<MTLCommandBuffer> cmd=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:pass(t,nil)];
    if (!e) return 0;
    [e endEncoding];[cmd commit];
    IOSurfaceRef s=t.iosurface;
    if (IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL)) return 0;
    size_t row=IOSurfaceGetBytesPerRow(s);
    const uint8_t *p=IOSurfaceGetBaseAddress(s);
    int ok=1;
    for (unsigned y=0;y<16;y++)for (unsigned x=0;x<64;x++)
        if (memcmp(p+y*row+x*4,(uint8_t[]){255,0,0,255},4)) ok=0;
    if (IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL)) ok=0;
    [cmd waitUntilCompleted];
    // imported<0 checks the pixels only and leaves the import to the caller.
    return ok&&!cmd.error&&(imported<0||[(id<TVImportProbe>)t hasSurfaceImport]==imported);
}
static int readback_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    const char *off=getenv("TVK_NO_SURFACE_IMPORT");
    int direct=!off||strcmp(off,"1")!=0;
    id<MTLTexture> t[9];
    for (int i=0;i<9;i++) {
        if (i==8&&!clear_shared(q,t[0],direct)) return 0;
        t[i]=store_target(d,256);
        if (!i) {
            if (!clear_shared(q,t[0],-1)) return 0;
            direct=expect_import(!direct,geteuid(),[(id<TVImportProbe>)t[0] hasSurfaceImport]);
            if (!direct) fprintf(stderr,"readback: no surface import here, checking the copy path\n");
        }
        if (!clear_shared(q,t[i],direct)) return 0;
    }
    // Touching zero should evict one when the ninth import arrives.
    if ([(id<TVImportProbe>)t[1] hasSurfaceImport]||
        [(id<TVImportProbe>)t[0] hasSurfaceImport]!=direct) return 0;
    // The signal ends a segment. The last segment has no destinations.
    id<MTLEvent> event=[d newEvent];
    id<MTLCommandBuffer> split=[q commandBuffer];
    id<MTLRenderCommandEncoder> draw=[split renderCommandEncoderWithDescriptor:pass(t[1],nil)];
    if (!event||!draw) return 0;
    [draw endEncoding];[split encodeSignalEvent:event value:1];[split commit];
    if ([(id<TVImportProbe>)t[1] hasSurfaceImport]!=direct) return 0;
    [split waitUntilCompleted];
    if (split.error) return 0;
    id<MTLTexture> padded=store_target(d,65536);
    if (!clear_shared(q,padded,0)||!clear_shared(q,padded,0)) return 0;
    // The queued command is the last owner before submission. Drop even
    // the encoder and autoreleased descriptor before letting it run.
    id<MTLCommandBuffer> head=[q commandBuffer],busy=[q commandBufferWithUnretainedReferences];
    [head enqueue];
    @autoreleasepool {
        id<MTLRenderCommandEncoder> e=[busy renderCommandEncoderWithDescriptor:pass(t[0],nil)];
        if (!e) return 0;
        [e endEncoding];[busy commit];t[0]=nil;
    }
    [head commit];[busy waitUntilCompleted];
    return !busy.error&&clear_shared(q,t[1],direct);
}

static int check_reduced(id<MTLDevice> d,id<MTLCommandQueue> q,IOSurfaceRef s,unsigned plane,
                         MTLPixelFormat format,unsigned side,unsigned channels)
{
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
        width:side height:side mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc iosurface:s plane:plane];
    if (!t||t.width!=side||t.height!=side||t.iosurfacePlane!=plane) return 0;
    uint8_t corner[256],last[]={3,4,5,6},got[4]={0};
    for (unsigned i=0;i<64;i++)for (unsigned k=0;k<channels;k++)
        corner[i*channels+k]=(i%2?100:20)+10*k;
    MTLRegion end=MTLRegionMake2D(side-1,side-1,1,1);
    [t replaceRegion:end mipmapLevel:0 withBytes:last bytesPerRow:channels];
    [t getBytes:got bytesPerRow:channels fromRegion:end mipmapLevel:0];
    if (memcmp(got,last,channels)) return 0;
    [t replaceRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0 withBytes:corner bytesPerRow:8*channels];
    id<MTLTexture> out=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageRenderTarget);
    id<MTLRenderPipelineState> p=pipeline(d,MTLPixelFormatRGBA8Unorm,0,1,0);
    id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    struct point points[]={{{-1,-1,0,1},{0,0,0,1}},{{3,-1,0,1},{0,0,0,1}},{{-1,3,0,1},{0,0,0,1}}};
    id<MTLBuffer> vertices=shared(d,points,sizeof points);
    if (!p||!out||!vertices||!sampler) return 0;
    id<MTLCommandBuffer> cmd=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:pass(out,nil)];
    if (!e) return 0;
    [e setRenderPipelineState:p];[e setVertexBuffer:vertices offset:0 atIndex:0];
    [e setViewport:(MTLViewport){0,0,2,2,0,1}];
    [e setFragmentTexture:t atIndex:0];[e setFragmentSamplerState:sampler atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];
    if (!submit(cmd)) return 0;
    [out getBytes:got bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
    uint8_t expected[]={channels==4?80:60,channels>=2?70:0,channels==4?60:0,channels==4?90:255};
    if (memcmp(got,expected,4)) return 0;
    id<MTLCommandBuffer> bad=[q commandBuffer];
    id<MTLBlitCommandEncoder> blit=[bad blitCommandEncoder];
    [blit copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
        sourceSize:MTLSizeMake(1,1,1) toBuffer:vertices destinationOffset:0 destinationBytesPerRow:4 destinationBytesPerImage:4];
    [blit endEncoding];[bad commit];[bad waitUntilCompleted];
    return bad.error!=nil;
}
static int reduced_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    NSDictionary *y=@{@"IOSurfacePlaneWidth":@6016,@"IOSurfacePlaneHeight":@6016,@"IOSurfacePlaneBytesPerElement":@1,
        @"IOSurfacePlaneBytesPerRow":@6016,@"IOSurfacePlaneOffset":@0,@"IOSurfacePlaneSize":@(6016*6016)};
    NSDictionary *uv=@{@"IOSurfacePlaneWidth":@3008,@"IOSurfacePlaneHeight":@3008,@"IOSurfacePlaneBytesPerElement":@2,
        @"IOSurfacePlaneBytesPerRow":@6016,@"IOSurfacePlaneOffset":@(6016*6016),@"IOSurfacePlaneSize":@(6016*3008)};
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@6016,(__bridge NSString *)kIOSurfaceHeight:@6016,
        (__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'420v'),@"IOSurfaceAllocSize":@(6016*9024),
        @"IOSurfacePlaneInfo":@[y,uv]};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s) return 0;
    int ok=check_reduced(d,q,s,0,MTLPixelFormatR8Unorm,6016,1)&&check_reduced(d,q,s,1,MTLPixelFormatRG8Unorm,3008,2);
    CFRelease(s);
    props=@{(__bridge NSString *)kIOSurfaceWidth:@2560,(__bridge NSString *)kIOSurfaceHeight:@2560,
        (__bridge NSString *)kIOSurfaceBytesPerElement:@4,(__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s) return 0;
    ok=ok&&check_reduced(d,q,s,0,MTLPixelFormatBGRA8Unorm,2560,4);
    CFRelease(s);
    return ok;
}

// The private questions macOS's drawing program asks. Idle, in the handler and after the wait: complete.
@protocol TVCompleteness
- (BOOL)isComplete;
- (BOOL)isWriteComplete;
- (void)waitUntilComplete;
@end
static int busy_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    int ok=1;
    for (unsigned borrowed=0;borrowed<2;borrowed++) @autoreleasepool {
        id<MTLTexture> t=image2d(d,MTLPixelFormatRGBA8Unorm,1024,1024,MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead);
        id<MTLTexture> view=[t newTextureViewWithPixelFormat:t.pixelFormat];
        id<MTLBuffer> out=[d newBufferWithLength:1024*1024*4 options:MTLResourceStorageModeShared];
        id<TVCompleteness> a=(id)t,v=(id)view,b=(id)out;
        if (!t || !view || !out || !a.isComplete || !b.isComplete) return 0;
        id<MTLCommandBuffer> cmd=borrowed?[q commandBufferWithUnretainedReferences]:[q commandBuffer];
        for (unsigned i=0;i<20;i++) {
            [[cmd renderCommandEncoderWithDescriptor:pass(t,nil)] endEncoding];
            id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
            [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:(MTLOrigin){0,0,0} sourceSize:(MTLSize){1024,1024,1}
                toBuffer:out destinationOffset:0 destinationBytesPerRow:4096 destinationBytesPerImage:4096*1024];
            [e endEncoding];
        }
        ok&=a.isComplete; // not committed yet
        __block int inside=0;
        [cmd addCompletedHandler:^(id<MTLCommandBuffer> c){(void)c;inside=a.isComplete&&b.isWriteComplete;}];
        [cmd commit];
        int early=!a.isComplete&&!v.isComplete&&!b.isComplete;
        [v waitUntilComplete];
        int after=a.isComplete&&v.isComplete&&b.isComplete;
        [cmd waitUntilCompleted];
        if (!early || !after || !inside || cmd.error) {
            fprintf(stderr,"busy %u: early %d after %d in handler %d\n",borrowed,early,after,inside);ok=0;
        }
    }
    return ok;
}

// Two textures of one surface in one command buffer: draw into the first, read the second.
static int twins_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    NSDictionary *props=@{(__bridge NSString *)kIOSurfaceWidth:@64,(__bridge NSString *)kIOSurfaceHeight:@64,
        (__bridge NSString *)kIOSurfaceBytesPerElement:@4,(__bridge NSString *)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!s) return 0;
    int ok=1;
    for (unsigned round=0;round<2;round++) @autoreleasepool {
        MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:64 height:64 mipmapped:NO];
        td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
        id<MTLTexture> a=[d newTextureWithDescriptor:td iosurface:s plane:0];
        td.usage=MTLTextureUsageShaderRead;
        id<MTLTexture> b=[d newTextureWithDescriptor:td iosurface:s plane:0];
        id<MTLBuffer> out=[d newBufferWithLength:64*64*4 options:MTLResourceStorageModeShared];
        if (!a || !b || !out || b.parentTexture || b.usage!=MTLTextureUsageShaderRead || b.iosurface!=s) {ok=0;break;}
        MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture=a;
        rp.colorAttachments[0].loadAction=MTLLoadActionClear;
        rp.colorAttachments[0].storeAction=MTLStoreActionStore;
        rp.colorAttachments[0].clearColor=round?MTLClearColorMake(0,0,1,1):MTLClearColorMake(1,0,0,1);
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        [[cmd renderCommandEncoderWithDescriptor:rp] endEncoding];
        a=nil;rp=nil; // the second texture must keep the image alive
        id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
        [e copyFromTexture:b sourceSlice:0 sourceLevel:0 sourceOrigin:(MTLOrigin){0,0,0} sourceSize:(MTLSize){64,64,1}
            toBuffer:out destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:256*64];
        [e endEncoding];
        if (!submit(cmd)) {ok=0;break;}
        uint32_t want=round?0xff0000ffu:0xffff0000u, bad=0;
        const uint32_t *got=out.contents;
        for (unsigned i=0;i<64*64;i++) bad+=got[i]!=want;
        IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL);
        for (unsigned y=0;y<64;y++) for (unsigned x=0;x<64;x++)
            bad+=((const uint32_t *)((const char *)IOSurfaceGetBaseAddress(s)+y*IOSurfaceGetBytesPerRow(s)))[x]!=want;
        IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL);
        if (bad) {fprintf(stderr,"twins round %u: %u wrong pixels\n",round,bad);ok=0;}
    }
    CFRelease(s);
    return ok;
}

#include "compositor.inc"
#include "frame118.inc"
#include "round2.inc"

// One pass. Change the low address bits, cross a slot boundary, then rebind.
static int constants_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    struct point v[]={
        {{-1,-1,.5,1},{1,1,1,1}},{{3,-1,.5,1},{1,1,1,1}},{{-1,3,.5,1},{1,1,1,1}}
    };
    float data[72]={0}, other[]={0,0,1,1};
    data[4]=data[7]=1;
    data[69]=data[71]=1;
    id<MTLBuffer> vb=shared(d,v,sizeof v), a=shared(d,data,sizeof data), b=shared(d,other,sizeof other);
    id<MTLTexture> t=image2d(d,MTLPixelFormatRGBA8Unorm,4,1,MTLTextureUsageRenderTarget);
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,t.pixelFormat,0,0,0);
    pd.fragmentFunction=shader(d,@"metal/tests/constants.air",@"constants_f");
    if (!vb || !a || !b || !t || !pd.fragmentFunction) return 0;
    NSError *error=nil;
    id<MTLRenderPipelineState> p=[d newRenderPipelineStateWithDescriptor:pd error:&error];
    if (!p) {fprintf(stderr,"%s\n",error.localizedDescription.UTF8String);return 0;}
    id<MTLCommandBuffer> cmd=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:pass(t,nil)];
    [e setRenderPipelineState:p];
    [e setViewport:(MTLViewport){0,0,4,1,0,1}];
    [e setVertexBuffer:vb offset:0 atIndex:0];
    const unsigned offsets[]={16,272,0,16};
    for (unsigned i=0;i<4;i++) {
        [e setScissorRect:(MTLScissorRect){i,0,1,1}];
        [e setFragmentBuffer:i==2?b:a offset:offsets[i] atIndex:1];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [e endEncoding];
    if (!submit(cmd)) return 0;
    uint8_t pixels[16]={0};
    [t getBytes:pixels bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,1) mipmapLevel:0];
    const uint8_t want[]={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,0,0,255};
    return !memcmp(pixels,want,sizeof want);
}

#include "compute.inc"

// Keep one client, one queue and both BOs alive while the operator sleeps
// the display or the machine. Read the old data via a fresh GPU copy.
static int resume_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    id<MTLBuffer> a=[d newBufferWithLength:4096 options:0];
    id<MTLBuffer> b=[d newBufferWithLength:4096 options:0];
    if(!a||!b||!b.contents)return 0;
    __block int calls=0;
    for(int i=0;i<2;i++){
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
        if(!e)return 0;
        if(!i)[e fillBuffer:a range:NSMakeRange(0,4096) value:0x5a];
        else [e copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:4096];
        [e endEncoding];
        [cmd addCompletedHandler:^(id<MTLCommandBuffer> done){
            if(!done.error&&done.status==MTLCommandBufferStatusCompleted)calls++;
        }];
        [cmd commit];
        [cmd waitUntilCompleted];
        if(cmd.error||calls!=i+1)return 0;
        if(!i){
            fprintf(stderr,"resume: ready, 30 seconds before the copy\n");
            for(int tick=0;tick<300;tick++)usleep(100000);
        }
    }
    for(unsigned i=0;i<4096;i++)if(((uint8_t *)b.contents)[i]!=0x5a)return 0;
    return handoff_probe(d,q);
}

/* An optional probe name stops the run after it, so each GPU step can be run alone. */
// More small buffers at once than the chip driver has places for (1024). Each must keep its own bytes
// through copies, fills and reuse, though many now live in one allocation (2026-12-30).
static int small_buffers_probe(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    enum { COUNT=1500, WORDS=25 };
    // A buffer says the storage it was asked for. Apple's OpenGL never used its private ones twice when ours all said
    // shared, and Firefox ran out of kernel buffers (2026-12-31).
    id<MTLBuffer> hidden=[d newBufferWithLength:4096 options:MTLResourceStorageModePrivate];
    id<MTLBuffer> managed=[d newBufferWithLength:4096 options:MTLResourceStorageModeManaged];
    id<MTLBuffer> plain=[d newBufferWithLength:8192 options:0];
    if(hidden.storageMode!=MTLStorageModePrivate||hidden.contents||managed.storageMode!=MTLStorageModeManaged||
       !managed.contents||plain.storageMode!=MTLStorageModeShared||!plain.contents)return 0;
    for(unsigned round=0;round<2;round++)@autoreleasepool{
        NSMutableArray *all=[NSMutableArray array];
        id<MTLBuffer> out=[d newBufferWithLength:COUNT*WORDS*4 options:0];
        if(!out)return 0;
        for(unsigned i=0;i<COUNT;i++){
            id<MTLBuffer> b=[d newBufferWithLength:WORDS*4+4 options:0];
            if(!b||!b.contents||b.length!=WORDS*4+4)return 0;
            uint32_t *w=b.contents;
            for(unsigned k=0;k<=WORDS;k++){if(w[k])return 0;w[k]=(round+1)*1000003u*i+k;} // a reused place starts zeroed
            [all addObject:b];
        }
        id<MTLCommandBuffer> cmd=[q commandBuffer];
        id<MTLBlitCommandEncoder> e=[cmd blitCommandEncoder];
        if(!e)return 0;
        for(unsigned i=0;i<COUNT;i++){
            id<MTLBuffer> b=all[i];
            if(i%7==3)[e fillBuffer:b range:NSMakeRange(4,8) value:0x5a];
            [e copyFromBuffer:b sourceOffset:4 toBuffer:out destinationOffset:i*WORDS*4 size:WORDS*4];
        }
        [e endEncoding];
        if(!submit(cmd))return 0;
        const uint32_t *got=out.contents;
        for(unsigned i=0;i<COUNT;i++)for(unsigned k=0;k<WORDS;k++)
            if(got[i*WORDS+k]!=(i%7==3&&k<2?0x5a5a5a5au:(round+1)*1000003u*i+k+1))return 0;
    }
    return 1;
}

// With TVK_STAND_IN=1, as WindowServer always has it: what can't be made is handed out as a stand-in, and using it
// neither fails the command buffer nor writes anything (gap review, item 1).
static int standin_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLRenderPipelineDescriptor *rd=[MTLRenderPipelineDescriptor new]; // no functions, so it is refused
    rd.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm;
    NSError *err=nil;
    id<MTLRenderPipelineState> nothing=[d newRenderPipelineStateWithDescriptor:rd error:&err];
    id<MTLComputePipelineState> idle=[d newComputePipelineStateWithFunction:nil error:&err];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:40000 height:4 mipmapped:NO];
    td.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    id<MTLTexture> gone=[d newTextureWithDescriptor:td];
    id<MTLTexture> view=[gone newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm];
    id<MTLTexture> real=image2d(d,MTLPixelFormatRGBA8Unorm,4,4,MTLTextureUsageRenderTarget);
    // A swizzled view of a stand-in once destroyed the picture every other stand-in looks into.
    id<MTLTexture> swizzled=[gone newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm textureType:MTLTextureType2D
        levels:NSMakeRange(0,1) slices:NSMakeRange(0,1) swizzle:MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue,
        MTLTextureSwizzleGreen,MTLTextureSwizzleRed,MTLTextureSwizzleAlpha)];
    // Every way to make a pipeline.
    MTLComputePipelineDescriptor *cd=[MTLComputePipelineDescriptor new];
    MTLRenderPipelineReflection *rr=nil;MTLComputePipelineReflection *cr=nil;
    __block int late=0;
    if(![d newRenderPipelineStateWithDescriptor:rd options:MTLPipelineOptionArgumentInfo reflection:&rr error:&err]||
       ![d newRenderPipelineStateWithDescriptor:rd options:1<<20 reflection:&rr error:&err]||
       ![d newComputePipelineStateWithDescriptor:cd options:0 reflection:&cr error:&err]||
       ![d newComputePipelineStateWithFunction:nil options:0 reflection:&cr error:&err]||
       ![d newComputePipelineStateWithDescriptor:cd error:&err])return 0;
    [d newRenderPipelineStateWithDescriptor:rd completionHandler:^(id<MTLRenderPipelineState> p,NSError *e){late+=p&&!e;}];
    [d newRenderPipelineStateWithDescriptor:rd options:0
        completionHandler:^(id<MTLRenderPipelineState> p,MTLRenderPipelineReflection *f,NSError *e){late+=p&&!e;}];
    [d newComputePipelineStateWithFunction:nil completionHandler:^(id<MTLComputePipelineState> p,NSError *e){late+=p&&!e;}];
    [d newComputePipelineStateWithFunction:nil options:0
        completionHandler:^(id<MTLComputePipelineState> p,MTLComputePipelineReflection *f,NSError *e){late+=p&&!e;}];
    [d newComputePipelineStateWithDescriptor:cd options:0
        completionHandler:^(id<MTLComputePipelineState> p,MTLComputePipelineReflection *f,NSError *e){late+=p&&!e;}];
    if(late!=5||!swizzled)return 0;
    // A view that is refused of a picture that exists, and a heap texture of the wrong storage mode.
    MTLHeapDescriptor *hd=[MTLHeapDescriptor new];hd.size=1<<20;hd.storageMode=MTLStorageModePrivate;
    id<MTLHeap> heap=[d newHeapWithDescriptor:hd];
    MTLTextureDescriptor *wrong=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:4 height:4 mipmapped:NO];
    wrong.storageMode=MTLStorageModeShared;
    if(!heap||![heap newTextureWithDescriptor:wrong]||![real newTextureViewWithPixelFormat:MTLPixelFormatR8Unorm])return 0;
    // Read through a stand-in afterwards: the one picture they all share must still be there, and black.
    id<MTLRenderPipelineState> sample=pipeline(d,MTLPixelFormatRGBA8Unorm,0,1,0);
    id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    struct point points[]={{{-1,-1,0,1},{0,0,0,1}},{{3,-1,0,1},{0,0,0,1}},{{-1,3,0,1},{0,0,0,1}}};
    id<MTLBuffer> vertices=[d newBufferWithBytes:points length:sizeof points options:0];
    id<MTLTexture> seen=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageRenderTarget);
    if(!sample||!sampler||!vertices||!seen)return 0;
    id<MTLCommandBuffer> look=[q commandBuffer];
    id<MTLRenderCommandEncoder> l=[look renderCommandEncoderWithDescriptor:pass(seen,nil)];
    [l setRenderPipelineState:sample];[l setVertexBuffer:vertices offset:0 atIndex:0];
    [l setViewport:(MTLViewport){0,0,2,2,0,1}];
    [l setFragmentTexture:gone atIndex:0];[l setFragmentSamplerState:sampler atIndex:0];
    [l drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[l endEncoding];
    if(!submit(look))return 0;
    uint32_t pixel=1;
    [seen getBytes:&pixel bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
    if(pixel)return 0;
    id<MTLBuffer> out=[d newBufferWithLength:128 options:0];
    if(!nothing||!idle||err||!gone||gone.width!=40000||!view||!real||!out)return 0;
    memset(out.contents,0x55,out.length);
    uint32_t dot=0x01020304u;
    [gone replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:&dot bytesPerRow:4];
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> r=[c renderCommandEncoderWithDescriptor:pass(real,nil)];
    [r setRenderPipelineState:nothing];
    [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [r endEncoding];
    r=[c renderCommandEncoderWithDescriptor:pass(gone,nil)];
    [r setViewport:(MTLViewport){0,0,4,4,0,1}];
    [r setRenderPipelineState:nothing];
    [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [r endEncoding];
    id<MTLComputeCommandEncoder> k=[c computeCommandEncoder];
    [k setComputePipelineState:idle];
    [k dispatchThreads:MTLSizeMake(8,1,1) threadsPerThreadgroup:MTLSizeMake(8,1,1)];
    [k endEncoding];
    id<MTLBlitCommandEncoder> b=[c blitCommandEncoder];
    [b copyFromTexture:gone sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(4,4,1)
              toBuffer:out destinationOffset:64 destinationBytesPerRow:16 destinationBytesPerImage:64];
    [b copyFromTexture:real sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(4,4,1)
              toBuffer:out destinationOffset:0 destinationBytesPerRow:16 destinationBytesPerImage:64];
    [b endEncoding];
    if(!submit(c))return 0;
    const uint32_t *got=out.contents;
    for(unsigned i=0;i<16;i++)if(got[i]!=0xffff0000u||got[16+i]!=0x55555555u)return 0; // cleared blue, untouched
    return 1;
}

int main(int argc,char **argv)
{
    @autoreleasepool {
        const struct {const char *name;int (*run)(id<MTLDevice>,id<MTLCommandQueue>);} extra[]={
            {"frame118",test_frame_preserves_sampled_pixels},
            {"resume",resume_probe},{"small_buffers",small_buffers_probe},
            {"compute_sample",compute_sample},{"compute_images",compute_images},{"compute_spread",compute_spread},{"compute_tail",compute_tail},
            {"compute_api",compute_api},{"compute_groups",compute_groups},
            {"compute_threads",compute_threads},{"compute_indirect",compute_indirect},
            {"nocopy",nocopy_probe},{"nocopy_draw",nocopy_draw_probe},
            {"spill",spill_probe},{"busy",busy_probe},{"twins",twins_probe},{"readback",readback_probe},{"reduced",reduced_probe},
            {"constants",constants_probe},{"handoff",handoff_probe},{"pictures",pictures_probe},{"heaps",heaps_probe},{"events",events_probe},{"commands",commands_probe},
            {"passes",passes_probe},{"blits",blits_probe},
            {"views",views_probe},{"faces",faces_probe},{"alpha",alpha_probe},
            {"stencil",stencil_probe},{"samplers",samplers_probe},{"formats",formats_probe},{"bc",bc_probe},{"3d",volume_probe},{"visibility",visibility_probe},{"msaa",msaa_probe},{"more_formats",more_formats_probe}
        };
        for(unsigned i=0;argc==2&&i<sizeof extra/sizeof *extra;i++)if(!strcmp(argv[1],extra[i].name)){
            id<MTLDevice> d=TVKMetalCreateDevice();
            int ok=d&&extra[i].run(d,[d newCommandQueue]);
            printf("{\"test\":\"%s\",\"pass\":%s}\n",argv[1],ok?"true":"false");
            return !ok;
        }
        if (argc==2 && !strcmp(argv[1],"flight")) {
            int ok=flight_probe(TVKMetalCreateDevice());
            printf("{\"test\":\"flight\",\"pass\":%s}\n",ok?"true":"false");
            return !ok;
        }
        if (argc==2 && !strcmp(argv[1],"standin")) {
            setenv("TVK_STAND_IN","1",1); // before the device, which makes its blank picture
            id<MTLDevice> d=TVKMetalCreateDevice();
            int ok=d && standin_probe(d,[d newCommandQueue]);
            printf("{\"test\":\"standin\",\"pass\":%s}\n",ok?"true":"false");
            return !ok;
        }
        if (argc==2 && !strcmp(argv[1],"planes")) {
            id<MTLDevice> d=TVKMetalCreateDevice();
            int ok=d && planes_probe(d,[d newCommandQueue]);
            printf("{\"test\":\"planes\",\"pass\":%s}\n",ok?"true":"false");
            return !ok;
        }
        if (argc==2 && !strcmp(argv[1],"desktop")) {
            id<MTLDevice> d=TVKMetalCreateDevice();
            int ok=desktop_probe(d,[d newCommandQueue]);
            printf("{\"test\":\"desktop\",\"pass\":%s}\n",ok?"true":"false");
            return !ok;
        }
        const char *names[]={"device","buffer_copy","clear","triangle","cube","texture","blend"};
        enum probe last=BLEND;
        /* "all": every probe, and one that fails does not stop the rest. Without an argument only the seven
         * below "names" run, so the others ran only when somebody named them (review 2027-01-01). */
        const int all=argc==2 && !strcmp(argv[1],"all");
        int failed=0;
        if (argc>1 && !all) {
            for (last=DEVICE;last<=BLEND && strcmp(argv[1],names[last]);last++) {}
            if (argc>2 || last>BLEND) {
                fprintf(stderr,"usage: tvk-metal-tests [all|standin|small_buffers|compute_images|compute_spread|compute_sample|compute_tail|compute_api|compute_groups|compute_threads|compute_indirect|constants|planes|device|nocopy|nocopy_draw|buffer_copy|clear|triangle|cube|texture|blend|desktop|flight|heaps|events|commands|passes|blits|views|faces|alpha|stencil|samplers|formats]\n");
                return 2;
            }
        }
        id<MTLDevice> d=TVKMetalCreateDevice();
        id<MTLCommandQueue> q=[d newCommandQueue];
        if (all) {
            const struct {const char *name;int (*run)(id<MTLDevice>,id<MTLCommandQueue>);} more[]={
                {"planes",planes_probe},{"desktop",desktop_probe}};
            for(unsigned i=0;i<sizeof extra/sizeof *extra+sizeof more/sizeof *more;i++) @autoreleasepool {
                const unsigned n=sizeof extra/sizeof *extra;
                int ok=d && (i<n?extra[i].run:more[i-n].run)(d,q);
                printf("{\"test\":\"%s\",\"pass\":%s}\n",i<n?extra[i].name:more[i-n].name,ok?"true":"false");
                fflush(stdout);
                failed|=!ok;
            }
            int ok=d && flight_probe(d);
            printf("{\"test\":\"flight\",\"pass\":%s}\n",ok?"true":"false");
            failed|=!ok;
        }
        for (enum probe k=DEVICE;k<=last;k++) @autoreleasepool {
            int ok=k==DEVICE ? d && d.name && q : k==COPY ? copy_probe(d,q) : pixels(d,q,k);
            printf("{\"test\":\"%s\",\"pass\":%s}\n",names[k],ok?"true":"false");
            fflush(stdout);
            failed|=!ok;
            if (!ok && !all) return 1;
        }
        return failed;
    }
}

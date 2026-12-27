/* SPDX-License-Identifier: MIT
 * Run probes in increasing order of GPU risk. Stop on the first failure. */
#include "render.h"
#include "reference.h"
extern id<MTLDevice> TVKMetalCreateDevice(void);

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

/* An optional probe name stops the run after it, so each GPU step can be run alone. */
int main(int argc,char **argv)
{
    @autoreleasepool {
        const char *names[]={"device","buffer_copy","clear","triangle","cube","texture","blend"};
        enum probe last=BLEND;
        if (argc>1) {
            for (last=DEVICE;last<=BLEND && strcmp(argv[1],names[last]);last++) {}
            if (argc>2 || last>BLEND) {
                fprintf(stderr,"usage: tvk-metal-tests [device|buffer_copy|clear|triangle|cube|texture|blend]\n");
                return 2;
            }
        }
        id<MTLDevice> d=TVKMetalCreateDevice();
        id<MTLCommandQueue> q=[d newCommandQueue];
        for (enum probe k=DEVICE;k<=last;k++) @autoreleasepool {
            int ok=k==DEVICE ? d && d.name && q : k==COPY ? copy_probe(d,q) : pixels(d,q,k);
            printf("{\"test\":\"%s\",\"pass\":%s}\n",names[k],ok?"true":"false");
            fflush(stdout);
            if (!ok) return 1;
        }
    }
    return 0;
}

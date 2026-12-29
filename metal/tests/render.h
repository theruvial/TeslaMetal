/* SPDX-License-Identifier: MIT
 * Keep all drawing shared between the pixel tests and the demo. The
 * camera, geometry and CLI come from the same C header as tvk-live. */
#import <Metal/Metal.h>
#include "../../vulkan/live/cube.h"
#include <stdio.h>

static id<MTLFunction> shader(id<MTLDevice> d, NSString *path, NSString *name)
{
    NSError *error=nil;
    id<MTLLibrary> lib=[d newLibraryWithURL:[NSURL fileURLWithPath:path] error:&error];
    if (!lib) fprintf(stderr,"AIR load failed: %s\n",error.localizedDescription.UTF8String);
    return [lib newFunctionWithName:name];
}

static MTLRenderPipelineDescriptor *pipeline_descriptor(id<MTLDevice> d, MTLPixelFormat fmt,
                                          int cube, int texture, int blend)
{
    MTLRenderPipelineDescriptor *p=[MTLRenderPipelineDescriptor new];
    p.vertexFunction=cube ? shader(d,@"metal/tests/cube.air",@"cube_v")
                          : shader(d,@"metal/tests/flat.air",@"flat_v");
    p.fragmentFunction=texture ? shader(d,@"metal/tests/texture.air",@"texture_f")
                               : shader(d,@"metal/tests/color.air",@"color_f");
    if (!p.vertexFunction || !p.fragmentFunction) return nil;
    MTLVertexDescriptor *v=[MTLVertexDescriptor vertexDescriptor];
    for (unsigned i=0;i<2;i++) {
        v.attributes[i].format=MTLVertexFormatFloat4;
        v.attributes[i].offset=16*i;
        v.attributes[i].bufferIndex=0;
    }
    v.layouts[0].stride=sizeof(struct point);
    v.layouts[0].stepFunction=MTLVertexStepFunctionPerVertex;
    p.vertexDescriptor=v;
    p.colorAttachments[0].pixelFormat=fmt;
    if (cube) p.depthAttachmentPixelFormat=MTLPixelFormatDepth32Float;
    if (blend) {
        p.colorAttachments[0].blendingEnabled=YES;
        p.colorAttachments[0].sourceRGBBlendFactor=MTLBlendFactorSourceAlpha;
        p.colorAttachments[0].destinationRGBBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
        p.colorAttachments[0].sourceAlphaBlendFactor=MTLBlendFactorOne;
        p.colorAttachments[0].destinationAlphaBlendFactor=MTLBlendFactorOneMinusSourceAlpha;
    }
    return p;
}

static id<MTLRenderPipelineState> pipeline(id<MTLDevice> d, MTLPixelFormat fmt,
                                          int cube, int texture, int blend)
{
    MTLRenderPipelineDescriptor *p=pipeline_descriptor(d,fmt,cube,texture,blend);
    if (!p) return nil;
    NSError *error=nil;
    id<MTLRenderPipelineState> state=[d newRenderPipelineStateWithDescriptor:p error:&error];
    if (!state) fprintf(stderr,"Pipeline failed: %s\n",error.localizedDescription.UTF8String);
    return state;
}

static id<MTLTexture> image2d(id<MTLDevice> d, MTLPixelFormat fmt, unsigned w, unsigned h,
                              MTLTextureUsage usage)
{
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
        width:w height:h mipmapped:NO];
    desc.usage=usage;
    desc.storageMode=fmt==MTLPixelFormatDepth32Float ? MTLStorageModePrivate : MTLStorageModeShared;
    return [d newTextureWithDescriptor:desc];
}

static MTLRenderPassDescriptor *pass(id<MTLTexture> color,id<MTLTexture> depth)
{
    MTLRenderPassDescriptor *p=[MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture=color;
    p.colorAttachments[0].loadAction=MTLLoadActionClear;
    p.colorAttachments[0].clearColor=MTLClearColorMake(0,0,1,1);
    p.colorAttachments[0].storeAction=MTLStoreActionStore;
    if (depth) {
        p.depthAttachment.texture=depth;
        p.depthAttachment.loadAction=MTLLoadActionClear;
        p.depthAttachment.clearDepth=1;
        p.depthAttachment.storeAction=MTLStoreActionDontCare;
    }
    return p;
}

static id<MTLDepthStencilState> depth_state(id<MTLDevice> d)
{
    MTLDepthStencilDescriptor *s=[MTLDepthStencilDescriptor new];
    s.depthCompareFunction=MTLCompareFunctionLess;
    s.depthWriteEnabled=YES;
    return [d newDepthStencilStateWithDescriptor:s];
}

static void draw_cube(id<MTLRenderCommandEncoder> e,id<MTLBuffer> vb,id<MTLBuffer> ib,
                      id<MTLDepthStencilState> state,unsigned w,unsigned h,float time,int y_down)
{
    float matrix[16];
    camera(matrix,w,h,time);
    /* cube.h's camera is Vulkan's, with +Y down. The demo flips it to look like tvk-live;
     * the pixel tests keep the matrix as is, since their reference has Metal's +Y up. */
    if (y_down) for (int i=1;i<16;i+=4) matrix[i]=-matrix[i];
    [e setVertexBuffer:vb offset:0 atIndex:0];
    [e setVertexBytes:matrix length:sizeof matrix atIndex:1];
    [e setDepthStencilState:state];
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:36
        indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
}

static id<MTLBuffer> shared(id<MTLDevice> d,const void *src,size_t size)
{
    return [d newBufferWithBytes:src length:size options:MTLResourceStorageModeShared];
}

static int submit(id<MTLCommandBuffer> cmd)
{
    if (!cmd) return 0;
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.error) fprintf(stderr,"Submission failed: %s\n",cmd.error.localizedDescription.UTF8String);
    return cmd.status==MTLCommandBufferStatusCompleted && !cmd.error;
}

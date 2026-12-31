// SPDX-License-Identifier: MIT
// Keep each offscreen probe independently runnable on the test Mac.
static int views_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB
        width:8 height:8 mipmapped:YES];
    desc.storageMode=MTLStorageModeShared;
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget|MTLTextureUsagePixelFormatView;
    desc.textureType=MTLTextureType2DArray;desc.arrayLength=2;
    id<MTLTexture> a=[d newTextureWithDescriptor:desc],b=[d newTextureWithDescriptor:desc];
    if(!a||!b||a.mipmapLevelCount!=4||a.arrayLength!=2)return 0;
    id<MTLTexture> linear=[a newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm];
    id<MTLTexture> rgba=[linear newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm textureType:MTLTextureType2D
        levels:NSMakeRange(1,2) slices:NSMakeRange(1,1)];
    if(!rgba||rgba.width!=4||rgba.mipmapLevelCount!=2||rgba.parentTexture!=linear||
       [rgba newTextureViewWithPixelFormat:MTLPixelFormatR8Unorm]||
       [rgba newTextureViewWithPixelFormat:rgba.pixelFormat textureType:MTLTextureType2D
           levels:NSMakeRange(1,2) slices:NSMakeRange(0,1)])return 0;
    uint32_t input[16],out=0;
    for(unsigned i=0;i<16;i++)input[i]=0xff134567;
    [rgba replaceRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0 withBytes:input bytesPerRow:16];
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> e=[c blitCommandEncoder];
    [e generateMipmapsForTexture:rgba];
    [e copyFromTexture:a sourceSlice:1 sourceLevel:2 toTexture:b destinationSlice:0 destinationLevel:2
        sliceCount:1 levelCount:1];
    [e endEncoding];
    if(!submit(c))return 0;
    [b getBytes:&out bytesPerRow:4 bytesPerImage:0 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2 slice:0];
    if(out!=input[0])return 0;
    // Render through an RGBA view, inspect exact bytes from the BGRA parent.
    MTLRenderPassDescriptor *p=pass(rgba,nil);
    p.colorAttachments[0].level=1;p.colorAttachments[0].clearColor=MTLClearColorMake(1,0,0,1);
    c=[q commandBuffer];[[c renderCommandEncoderWithDescriptor:p] endEncoding];
    if(!submit(c))return 0;
    [a getBytes:&out bytesPerRow:4 bytesPerImage:0 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2 slice:1];
    return out==0xff0000ff;
}
static int faces_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:4 height:4 mipmapped:YES];
    desc.storageMode=MTLStorageModeShared;desc.textureType=MTLTextureTypeCube;
    desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
    id<MTLTexture> cube=[d newTextureWithDescriptor:desc];
    if(!cube||cube.arrayLength!=1||cube.textureType!=MTLTextureTypeCube)return 0;
    for(unsigned i=0;i<6;i++){
        uint32_t v=100+i;
        [cube replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2 slice:i withBytes:&v bytesPerRow:4 bytesPerImage:4];
    }
    MTLRenderPassDescriptor *p=pass(cube,nil);
    p.colorAttachments[0].level=2;p.colorAttachments[0].slice=4;
    id<MTLCommandBuffer> c=[q commandBuffer];[[c renderCommandEncoderWithDescriptor:p] endEncoding];
    if(!submit(c))return 0;
    for(unsigned i=0;i<6;i++){
        uint32_t v=0;
        [cube getBytes:&v bytesPerRow:4 bytesPerImage:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2 slice:i];
        if(v!=(i==4?0xffff0000u:100+i))return 0;
    }
    return 1;
}
static void cover(id<MTLRenderCommandEncoder> e,float x,float y){
    struct point pts[]={{{-1,-1,.5,1},{x,y,0,.5}},{{-1,3,.5,1},{x,y,0,.5}},{{3,-1,.5,1},{x,y,0,.5}}};
    [e setVertexBytes:pts length:sizeof pts atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}
static int alpha_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLTexture> a=image2d(d,MTLPixelFormatA8Unorm,8,8,MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead);
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,MTLPixelFormatA8Unorm,0,0,1);
    pd.colorAttachments[0].writeMask=MTLColorWriteMaskAlpha;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithDescriptor:pd error:NULL];
    if(!a||!ps)return 0;
    MTLRenderPassDescriptor *p=pass(a,nil);
    p.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,.25);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:ps];[e setScissorRect:(MTLScissorRect){0,0,4,8}];cover(e,0,0);[e endEncoding];
    if(!submit(c))return 0;
    uint8_t row[8]={0};
    [a getBytes:row bytesPerRow:8 fromRegion:MTLRegionMake2D(0,0,8,1) mipmapLevel:0];
    return row[0]>=159&&row[0]<=160&&row[7]==64;
}
static int stencil_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLTexture> a=image2d(d,MTLPixelFormatRGBA8Unorm,8,8,MTLTextureUsageRenderTarget);
    id<MTLTexture> s=image2d(d,MTLPixelFormatStencil8,8,8,MTLTextureUsageRenderTarget);
    if(!a||!s)return 0;
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,a.pixelFormat,0,0,0);
    pd.stencilAttachmentPixelFormat=s.pixelFormat;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithDescriptor:pd error:NULL];
    MTLDepthStencilDescriptor *ds=[MTLDepthStencilDescriptor new];
    ds.frontFaceStencil.depthStencilPassOperation=MTLStencilOperationReplace;
    ds.backFaceStencil.depthStencilPassOperation=MTLStencilOperationReplace;
    id<MTLDepthStencilState> state=[d newDepthStencilStateWithDescriptor:ds];
    if(!state||!ps)return 0;
    MTLRenderPassDescriptor *p=pass(a,nil);
    p.stencilAttachment.texture=s;p.stencilAttachment.loadAction=MTLLoadActionClear;
    p.stencilAttachment.clearStencil=9;p.stencilAttachment.storeAction=MTLStoreActionStore;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:ps];[e setDepthStencilState:state];[e setStencilReferenceValue:42];
    [e setScissorRect:(MTLScissorRect){0,0,4,8}];cover(e,1,0);[e endEncoding];
    if(!submit(c))return 0;
    uint8_t row[8]={0};
    [s getBytes:row bytesPerRow:8 fromRegion:MTLRegionMake2D(0,0,8,1) mipmapLevel:0];
    if(row[0]!=42||row[7]!=9)return 0;
    // One picture holding depth and stencil (Apple's OpenGL, 2026-12-30): the first draw marks the left half,
    // the second passes only where the mark is.
    id<MTLTexture> z=image2d(d,MTLPixelFormatDepth32Float_Stencil8,8,8,MTLTextureUsageRenderTarget);
    if(!z)return 0;
    pd.depthAttachmentPixelFormat=pd.stencilAttachmentPixelFormat=z.pixelFormat;
    ps=[d newRenderPipelineStateWithDescriptor:pd error:NULL];
    ds.frontFaceStencil.stencilCompareFunction=ds.backFaceStencil.stencilCompareFunction=MTLCompareFunctionEqual;
    id<MTLDepthStencilState> marked=[d newDepthStencilStateWithDescriptor:ds];
    if(!ps||!marked)return 0;
    p=pass(a,z);
    p.stencilAttachment.texture=z;p.stencilAttachment.loadAction=MTLLoadActionClear;
    p.stencilAttachment.clearStencil=9;p.stencilAttachment.storeAction=MTLStoreActionStore;
    c=[q commandBuffer];e=[c renderCommandEncoderWithDescriptor:p];
    if(!e)return 0;
    [e setRenderPipelineState:ps];[e setDepthStencilState:state];[e setStencilReferenceValue:42];
    [e setScissorRect:(MTLScissorRect){0,0,4,8}];cover(e,1,0);
    [e setScissorRect:(MTLScissorRect){0,0,8,8}];[e setDepthStencilState:marked];cover(e,0,1);
    [e endEncoding];
    if(!submit(c))return 0;
    uint8_t left[4]={0},right[4]={0},first[4]={0};
    [a getBytes:left bytesPerRow:4 fromRegion:MTLRegionMake2D(1,4,1,1) mipmapLevel:0];
    [a getBytes:first bytesPerRow:4 fromRegion:MTLRegionMake2D(3,4,1,1) mipmapLevel:0];
    [a getBytes:right bytesPerRow:4 fromRegion:MTLRegionMake2D(6,4,1,1) mipmapLevel:0];
    return !memcmp(left,first,4)&&memcmp(left,right,4)&&left[1]>200&&left[0]<50&&right[1]<50&&right[0]<50;
}
static int samplers_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:4 height:4 mipmapped:YES];
    td.storageMode=MTLStorageModeShared;td.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    uint32_t input[16]={0},out;
    input[1]=0xff00ff00;input[3]=0xffff0000;
    [t replaceRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0 withBytes:input bytesPerRow:16];
    uint32_t last=0xff0000ff;
    [t replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2 withBytes:&last bytesPerRow:4];
    id<MTLTexture> a=image2d(d,t.pixelFormat,8,8,MTLTextureUsageRenderTarget);
    id<MTLRenderPipelineState> ps=pipeline(d,t.pixelFormat,0,1,0);
    if(!t||!a||!ps)return 0;
    for(int pixel=0;pixel<=1;pixel++){
        MTLSamplerDescriptor *sd=[MTLSamplerDescriptor new];
        sd.normalizedCoordinates=!pixel;
        if(!pixel){sd.mipFilter=MTLSamplerMipFilterNearest;sd.lodMinClamp=sd.lodMaxClamp=2;}
        id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:sd];
        if(!sampler)return 0;
        id<MTLCommandBuffer> c=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:pass(a,nil)];
        [e setRenderPipelineState:ps];[e setFragmentTexture:t atIndex:0];[e setFragmentSamplerState:sampler atIndex:0];
        cover(e,1.5,.5);[e endEncoding];if(!submit(c))return 0;
        out=0;[a getBytes:&out bytesPerRow:4 fromRegion:MTLRegionMake2D(1,1,1,1) mipmapLevel:0];
        if(out!=(pixel?input[1]:last))return 0;
    }
    // Reuse a single pipeline through both transitions without rebinding it.
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:pass(a,nil)];
    [e setRenderPipelineState:ps];[e setFragmentTexture:t atIndex:0];
    for(unsigned x=0;x<3;x++){
        MTLSamplerDescriptor *sd=[MTLSamplerDescriptor new];
        sd.normalizedCoordinates=x!=1;
        id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:sd];
        if(!sampler)return 0;
        [e setFragmentSamplerState:sampler atIndex:0];
        [e setScissorRect:(MTLScissorRect){x,0,1,1}];
        cover(e,1.5f,.125f);
    }
    [e endEncoding];if(!submit(c))return 0;
    uint32_t row[3]={0};
    [a getBytes:row bytesPerRow:12 fromRegion:MTLRegionMake2D(0,0,3,1) mipmapLevel:0];
    return row[0]==input[3]&&row[1]==input[1]&&row[2]==input[3];
}
static int formats_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    (void)q;
    MTLPixelFormat unsupported[]={MTLPixelFormatR16Unorm,MTLPixelFormatRG16Unorm,MTLPixelFormatRGBA16Unorm};
    for(unsigned i=0;i<3;i++){
        MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,unsupported[i],0,0,1);
        if(!pd||[d newRenderPipelineStateWithDescriptor:pd error:NULL])return 0;
        pd.colorAttachments[0].blendingEnabled=NO;
        if(![d newRenderPipelineStateWithDescriptor:pd error:NULL])return 0;
    }
    return 1;
}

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
// 3D textures (2026-12-31): slices go in at the caller's spacing, survive a copy through the chip and make mipmaps.
// Then a shader samples it: each texel holds its own place, so a wrong axis or slice shows.
static int volume_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLTextureDescriptor *desc=[MTLTextureDescriptor new];
    desc.textureType=MTLTextureType3D;desc.pixelFormat=MTLPixelFormatRGBA8Unorm;
    desc.width=desc.height=desc.depth=4;desc.mipmapLevelCount=3;
    desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc],copy=[d newTextureWithDescriptor:desc];
    if(!t||!copy||t.depth!=4)return 0;
    // Four slices of 4x4, each slice 80 bytes apart: 64 used, 16 of padding.
    uint8_t in[320],back[320];memset(in,0,sizeof in);memset(back,0,sizeof back);
    for(unsigned z=0;z<4;z++)for(unsigned i=0;i<64;i++)in[z*80+i]=(uint8_t)(40*z+10);
    MTLRegion all={{0,0,0},{4,4,4}};
    [t replaceRegion:all mipmapLevel:0 slice:0 withBytes:in bytesPerRow:16 bytesPerImage:80];
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[c blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:(MTLOrigin){0} sourceSize:MTLSizeMake(4,4,4)
        toTexture:copy destinationSlice:0 destinationLevel:0 destinationOrigin:(MTLOrigin){0}];
    [b generateMipmapsForTexture:copy];[b endEncoding];
    if(!submit(c))return 0;
    [copy getBytes:back bytesPerRow:16 bytesPerImage:80 fromRegion:all mipmapLevel:0 slice:0];
    if(memcmp(in,back,sizeof in)){fprintf(stderr,"3d copy differs\n");return 0;}
    // The smallest level is the average of all 64 texels: (10+50+90+130)/4.
    uint8_t one[4]={0};
    [copy getBytes:one bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:2];
    if(one[0]<69||one[0]>71){fprintf(stderr,"3d mipmap %u\n",one[0]);return 0;}

    desc.mipmapLevelCount=1;
    t=[d newTextureWithDescriptor:desc];
    if(!t)return 0;
    uint8_t cube[256];
    for(unsigned i=0;i<64;i++){
        cube[i*4]=(uint8_t)(i%4*60);cube[i*4+1]=(uint8_t)(i/4%4*60);cube[i*4+2]=(uint8_t)(i/16*60);cube[i*4+3]=255;
    }
    [t replaceRegion:all mipmapLevel:0 slice:0 withBytes:cube bytesPerRow:16 bytesPerImage:64];
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,MTLPixelFormatRGBA8Unorm,0,1,0);
    if(!pd)return 0;
    pd.fragmentFunction=shader(d,@"metal/tests/volume.air",@"volume_f");
    id<MTLRenderPipelineState> ps=pd.fragmentFunction?[d newRenderPipelineStateWithDescriptor:pd error:NULL]:nil;
    MTLSamplerDescriptor *sd=[MTLSamplerDescriptor new];
    id<MTLSamplerState> nearest=[d newSamplerStateWithDescriptor:sd];
    sd.minFilter=sd.magFilter=MTLSamplerMinMagFilterLinear;
    id<MTLSamplerState> linear=[d newSamplerStateWithDescriptor:sd];
    if(!ps||!nearest||!linear){fprintf(stderr,"3d pipeline or sampler\n");return 0;}
    // Four texel centres, then halfway between slices 0 and 1 with linear filtering.
    const struct {float x,y,z;uint8_t r,g,b;int filtered;} at[5]={
        {.125f,.125f,.875f,0,0,180,0},{.875f,.375f,.125f,180,60,0,0},{.375f,.625f,.375f,60,120,60,0},
        {.625f,.875f,.625f,120,180,120,0},{.125f,.125f,.25f,0,0,30,1}};
    for(unsigned i=0;i<5;i++){
        id<MTLTexture> out=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageRenderTarget);
        if(!out)return 0;
        struct point pts[]={{{-1,-1,.5,1},{at[i].x,at[i].y,at[i].z,1}},{{-1,3,.5,1},{at[i].x,at[i].y,at[i].z,1}},
                            {{3,-1,.5,1},{at[i].x,at[i].y,at[i].z,1}}};
        c=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:pass(out,nil)];
        [e setRenderPipelineState:ps];[e setFragmentTexture:t atIndex:0];
        [e setFragmentSamplerState:at[i].filtered?linear:nearest atIndex:0];
        [e setVertexBytes:pts length:sizeof pts atIndex:0];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];
        if(!submit(c))return 0;
        uint8_t got[4]={0};
        [out getBytes:got bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
        if(abs(got[0]-at[i].r)>1||abs(got[1]-at[i].g)>1||abs(got[2]-at[i].b)>1){
            fprintf(stderr,"3d sample %u: %u %u %u\n",i,got[0],got[1],got[2]);return 0;
        }
    }
    // Drawing into one slice (WebGL 2): clear slice 2 to red, then draw its left half white. Slice 1 stays.
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;
    t=[d newTextureWithDescriptor:desc];
    id<MTLRenderPipelineState> white=pipeline(d,MTLPixelFormatRGBA8Unorm,0,0,0);
    if(!t||!white){fprintf(stderr,"3d render target\n");return 0;}
    [t replaceRegion:all mipmapLevel:0 slice:0 withBytes:cube bytesPerRow:16 bytesPerImage:64];
    MTLRenderPassDescriptor *into=pass(t,nil);
    into.colorAttachments[0].depthPlane=2;into.colorAttachments[0].clearColor=MTLClearColorMake(1,0,0,1);
    c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:into];
    [e setRenderPipelineState:white];[e setScissorRect:(MTLScissorRect){0,0,2,4}];cover(e,1,1);[e endEncoding];
    if(!submit(c))return 0;
    uint8_t after[256];
    [t getBytes:after bytesPerRow:16 bytesPerImage:64 fromRegion:all mipmapLevel:0 slice:0];
    if(memcmp(after,cube,128)||memcmp(after+192,cube+192,64)){fprintf(stderr,"3d slice draw touched another slice\n");return 0;}
    // Right half of slice 2 keeps the clear colour; the left half is whatever the pipeline paints, not red.
    const uint8_t *two=after+128;
    if(two[12]!=255||two[13]||two[14]||!memcmp(two,two+12,4)){
        fprintf(stderr,"3d slice draw %u %u %u, right %u %u %u\n",two[0],two[1],two[2],two[12],two[13],two[14]);return 0;
    }
    return 1;
}
// Visibility results (2026-12-31): an 8x8 target, counted whole, cut in half, switched off and with nothing drawn.
static int visibility_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLTexture> out=image2d(d,MTLPixelFormatRGBA8Unorm,8,8,MTLTextureUsageRenderTarget);
    id<MTLRenderPipelineState> ps=pipeline(d,MTLPixelFormatRGBA8Unorm,0,0,0);
    uint64_t fill[5];memset(fill,0xff,sizeof fill);
    id<MTLBuffer> results=shared(d,fill,sizeof fill);
    if(!out||!ps||!results)return 0;
    MTLRenderPassDescriptor *p=pass(out,nil);p.visibilityResultBuffer=results;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:ps];
    [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:0];cover(e,0,0);
    [e setScissorRect:(MTLScissorRect){0,0,4,8}];
    [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:8];cover(e,0,0);cover(e,0,0);
    [e setVisibilityResultMode:MTLVisibilityResultModeBoolean offset:16];cover(e,0,0);
    [e setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];cover(e,0,0);
    [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:24];
    [e endEncoding];
    if(!submit(c))return 0;
    const uint64_t *got=(const uint64_t *)results.contents;
    if(got[0]==64&&got[1]==64&&got[2]&&got[3]==0&&got[4]==~0ull)return 1;
    fprintf(stderr,"visibility %llu %llu %llu %llu %llx\n",(unsigned long long)got[0],(unsigned long long)got[1],
        (unsigned long long)got[2],(unsigned long long)got[3],(unsigned long long)got[4]);
    return 0;
}
// Compressed pictures (2026-12-31): blocks go in and come back unchanged, and the chip decodes them.
static int bc_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    if(!d.supportsBCTextureCompression)return 0;
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBC1_RGBA
        width:8 height:8 mipmapped:YES];
    desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc];
    // One solid colour per block: red, green, blue, white. Caller rows are padded to 24 bytes.
    const uint16_t colour[4]={0xf800,0x07e0,0x001f,0xffff};
    const uint32_t expect[4]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff};
    uint8_t in[48]={0},back[48]={0};
    for(unsigned i=0;i<4;i++){
        uint8_t *block=in+(i/2)*24+(i%2)*8;
        block[0]=block[2]=(uint8_t)colour[i];block[1]=block[3]=(uint8_t)(colour[i]>>8);
    }
    if(!t)return 0;
    [t replaceRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0 withBytes:in bytesPerRow:24];
    [t replaceRegion:MTLRegionMake2D(0,0,2,2) mipmapLevel:2 withBytes:in+8 bytesPerRow:8];
    [t getBytes:back bytesPerRow:24 fromRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0];
    if(memcmp(in,back,sizeof in))return 0;
    uint8_t zero[32]={0};
    id<MTLBuffer> copy=shared(d,zero,sizeof zero);
    id<MTLRenderPipelineState> ps=pipeline(d,MTLPixelFormatRGBA8Unorm,0,1,0);
    id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    if(!copy||!ps||!sampler)return 0;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[c blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:(MTLOrigin){0} sourceSize:MTLSizeMake(8,8,1)
        toBuffer:copy destinationOffset:0 destinationBytesPerRow:16 destinationBytesPerImage:32];
    [b endEncoding];
    if(!submit(c))return 0;
    for(unsigned i=0;i<2;i++)if(memcmp((uint8_t *)copy.contents+i*16,in+i*24,16))return 0;
    for(unsigned i=0;i<4;i++){
        id<MTLTexture> out=image2d(d,MTLPixelFormatRGBA8Unorm,2,2,MTLTextureUsageRenderTarget);
        if(!out)return 0;
        c=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:pass(out,nil)];
        [e setRenderPipelineState:ps];[e setFragmentTexture:t atIndex:0];[e setFragmentSamplerState:sampler atIndex:0];
        cover(e,i%2?.75f:.25f,i/2?.75f:.25f);[e endEncoding];
        if(!submit(c))return 0;
        uint32_t got=0;
        [out getBytes:&got bytesPerRow:4 fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
        if(got!=expect[i]){fprintf(stderr,"bc block %u: %08x\n",i,got);return 0;}
    }
    // The two formats the driver unpacks itself keep the caller's blocks.
    for(unsigned f=0;f<2;f++){
        desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f?MTLPixelFormatBC7_RGBAUnorm:MTLPixelFormatBC6H_RGBUfloat
            width:4 height:4 mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
        t=[d newTextureWithDescriptor:desc];
        if(!t)return 0;
        [t replaceRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0 withBytes:in bytesPerRow:16];
        [t getBytes:back bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0];
        if(memcmp(in,back,16))return 0;
    }
    return 1;
}
// Four samples (2026-12-31): a slanted edge comes out half tone, and the samples survive a second pass.
static int msaa_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    if(![d supportsTextureSampleCount:4]||[d supportsTextureSampleCount:2])return 0;
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:8 height:8 mipmapped:NO];
    desc.textureType=MTLTextureType2DMultisample;desc.sampleCount=4;
    desc.storageMode=MTLStorageModePrivate;desc.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> many=[d newTextureWithDescriptor:desc];
    id<MTLTexture> first=image2d(d,MTLPixelFormatRGBA8Unorm,8,8,MTLTextureUsageRenderTarget);
    id<MTLTexture> again=image2d(d,MTLPixelFormatRGBA8Unorm,8,8,MTLTextureUsageRenderTarget);
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,MTLPixelFormatRGBA8Unorm,0,0,0);
    pd.rasterSampleCount=4;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithDescriptor:pd error:NULL];
    if(!many||many.sampleCount!=4||!first||!again||!ps)return 0;
    struct point half[]={{{-1,-1,.5,1},{1,1,1,1}},{{1,-1,.5,1},{1,1,1,1}},{{-1,1,.5,1},{1,1,1,1}}};
    MTLRenderPassDescriptor *p=pass(many,nil);
    p.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
    p.colorAttachments[0].resolveTexture=first;
    p.colorAttachments[0].storeAction=MTLStoreActionStoreAndMultisampleResolve;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    if(!e)return 0;
    [e setRenderPipelineState:ps];[e setVertexBytes:half length:sizeof half atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];
    if(!submit(c))return 0;
    p=pass(many,nil);
    p.colorAttachments[0].loadAction=MTLLoadActionLoad;
    p.colorAttachments[0].resolveTexture=again;
    p.colorAttachments[0].storeAction=MTLStoreActionMultisampleResolve;
    c=[q commandBuffer];e=[c renderCommandEncoderWithDescriptor:p];
    if(!e)return 0;
    [e endEncoding];
    if(!submit(c))return 0;
    uint8_t a[256],b[256];
    [first getBytes:a bytesPerRow:32 fromRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0];
    [again getBytes:b bytesPerRow:32 fromRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0];
    unsigned full=0,none=0,partial=0;
    for(unsigned i=0;i<64;i++){
        uint8_t red=a[i*4];
        if(red==255)full++;else if(!red)none++;else partial++;
    }
    if(!full||!none||!partial||memcmp(a,b,sizeof a)){
        fprintf(stderr,"msaa full %u none %u partial %u same %d\n",full,none,partial,!memcmp(a,b,sizeof a));
        return 0;
    }
    return 1;
}
// More pictures (2026-12-31): each comes back byte for byte, and a 16-bit depth test hides the farther draw.
static int more_formats_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    const struct {MTLPixelFormat format;unsigned bytes;BOOL drawn;} list[]={
        {MTLPixelFormatR8Snorm,1,YES},{MTLPixelFormatRG8Snorm,2,YES},{MTLPixelFormatRGBA8Snorm,4,YES},
        {MTLPixelFormatR16Snorm,2,YES},{MTLPixelFormatRG16Snorm,4,YES},{MTLPixelFormatRGBA16Snorm,8,YES},
        {MTLPixelFormatRGB10A2Uint,4,YES},{MTLPixelFormatRGB9E5Float,4,NO}};
    for(unsigned i=0;i<sizeof list/sizeof *list;i++){
        id<MTLTexture> t=image2d(d,list[i].format,4,4,
            MTLTextureUsageShaderRead|(list[i].drawn?MTLTextureUsageRenderTarget:0));
        uint8_t in[128],back[128]={0};
        for(unsigned n=0;n<sizeof in;n++)in[n]=(uint8_t)(n*7+1);
        NSUInteger row=4*list[i].bytes;
        if(!t){fprintf(stderr,"format %lu missing\n",(unsigned long)list[i].format);return 0;}
        [t replaceRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0 withBytes:in bytesPerRow:row];
        [t getBytes:back bytesPerRow:row fromRegion:MTLRegionMake2D(0,0,4,4) mipmapLevel:0];
        if(memcmp(in,back,4*row)){fprintf(stderr,"format %lu differs\n",(unsigned long)list[i].format);return 0;}
    }
    id<MTLTexture> colour=image2d(d,MTLPixelFormatRGBA8Unorm,4,4,MTLTextureUsageRenderTarget);
    id<MTLTexture> depth=image2d(d,MTLPixelFormatDepth16Unorm,4,4,MTLTextureUsageRenderTarget);
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,MTLPixelFormatRGBA8Unorm,0,0,0);
    pd.depthAttachmentPixelFormat=MTLPixelFormatDepth16Unorm;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithDescriptor:pd error:NULL];
    MTLDepthStencilDescriptor *ds=[MTLDepthStencilDescriptor new];
    ds.depthCompareFunction=MTLCompareFunctionLess;ds.depthWriteEnabled=YES;
    id<MTLDepthStencilState> less=[d newDepthStencilStateWithDescriptor:ds];
    if(!colour||!depth||!ps||!less)return 0;
    MTLRenderPassDescriptor *p=pass(colour,depth);
    p.depthAttachment.loadAction=MTLLoadActionClear;p.depthAttachment.clearDepth=1;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    if(!e)return 0;
    [e setRenderPipelineState:ps];[e setDepthStencilState:less];
    for(unsigned i=0;i<2;i++){
        // Red near (.25), then green farther away (.75).
        float z=i?.75f:.25f,red=i?0:1,green=i?1:0;
        struct point all[]={{{-1,-1,z,1},{red,green,0,1}},{{-1,3,z,1},{red,green,0,1}},{{3,-1,z,1},{red,green,0,1}}};
        [e setVertexBytes:all length:sizeof all atIndex:0];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [e endEncoding];
    if(!submit(c))return 0;
    uint32_t got=0;
    [colour getBytes:&got bytesPerRow:4 fromRegion:MTLRegionMake2D(1,1,1,1) mipmapLevel:0];
    return got==0xff0000ff;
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

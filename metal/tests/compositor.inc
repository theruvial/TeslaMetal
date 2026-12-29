// SPDX-License-Identifier: MIT
// Opt-in because each probe opens a real device on the test Mac.
static int heaps_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    (void)q;
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:16 height:16 mipmapped:NO];
    td.storageMode=MTLStorageModeShared;
    MTLSizeAndAlign b=[d heapBufferSizeAndAlignWithLength:256 options:0];
    MTLSizeAndAlign t=[d heapTextureSizeAndAlignWithDescriptor:td];
    if(b.size<256||!b.align||t.size<1024||!t.align)return 0;
    MTLHeapDescriptor *hd=[MTLHeapDescriptor new];hd.size=b.size+t.size;hd.storageMode=td.storageMode;
    id<MTLHeap> h=[d newHeapWithDescriptor:hd];
    id<MTLTexture> texture=[h newTextureWithDescriptor:td];
    id<MTLBuffer> first=[h newBufferWithLength:256 options:0];
    if(!texture||texture.heap!=h||!first.contents||h.usedSize!=hd.size||
       [h newBufferWithLength:256 options:0]||[h maxAvailableSizeWithAlignment:b.align])return 0;
    [first makeAliasable];
    if(![first isAliasable]||h.usedSize!=t.size)return 0;
    id<MTLBuffer> second=[h newBufferWithLength:256 options:0];
    if(!second.contents||second.contents==first.contents||h.usedSize!=hd.size)return 0;
    return [h setPurgeableState:MTLPurgeableStateVolatile]==MTLPurgeableStateNonVolatile&&
           [h setPurgeableState:MTLPurgeableStateNonVolatile]==MTLPurgeableStateVolatile;
}

static int events_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    id<MTLSharedEvent> event=[d newSharedEvent];
    id<MTLEvent> local=[d newEvent];
    id<MTLFence> fence=[d newFence];
    if(!event||!local||!fence||[event newSharedEventHandle])return 0;
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    MTLSharedEventListener *listener=[[MTLSharedEventListener alloc]
        initWithDispatchQueue:dispatch_get_global_queue(QOS_CLASS_DEFAULT,0)];
    unsigned zero=0;
    id<MTLBuffer> b=shared(d,&zero,4);
    if(!b.contents)return 0;
    [event notifyListener:listener atValue:2 block:^(id<MTLSharedEvent> e,uint64_t value){
        if(value==2&&*(unsigned *)b.contents==0x33333333){
            e.signaledValue=3;
            dispatch_semaphore_signal(done);
        }
    }];
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> blit=[c blitCommandEncoder];
    [blit fillBuffer:b range:NSMakeRange(0,4) value:0x33];
    [blit updateFence:fence];[blit endEncoding];
    [c encodeSignalEvent:local value:1];
    [c encodeSignalEvent:event value:2];
    [c encodeWaitForEvent:event value:3];
    if(!submit(c)||!signaled(done,1000)||event.signaledValue!=3)return 0;
    c=[q commandBuffer];[c encodeWaitForEvent:local value:1];
    blit=[c blitCommandEncoder];[blit waitForFence:fence];[blit endEncoding];
    return submit(c);
}

static int commands_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    (void)d;
    id<MTLCommandBuffer> a=[q commandBufferWithUnretainedReferences],b=[q commandBuffer];
    if(!a||a.retainedReferences||!b.retainedReferences)return 0;
    a.label=@"first";[a pushDebugGroup:@"empty"];[a popDebugGroup];
    [a enqueue];
    if(a.status!=MTLCommandBufferStatusEnqueued||![a.label isEqualToString:@"first"])return 0;
    __block unsigned order=0;
    [a addScheduledHandler:^(id<MTLCommandBuffer> c){if(c.status==MTLCommandBufferStatusScheduled)order=1;}];
    [a addScheduledHandler:^(id<MTLCommandBuffer> c){if(!c.error&&order==1)order=2;}];
    [a addCompletedHandler:^(id<MTLCommandBuffer> c){if(!c.error&&order==2)order=3;}];
    [b addCompletedHandler:^(id<MTLCommandBuffer> c){if(!c.error&&order==3)order=4;}];
    [b commit];
    if(b.status!=MTLCommandBufferStatusCommitted)return 0;
    [a commit];[a waitUntilScheduled];[b waitUntilCompleted];
    if(order!=4||a.GPUStartTime<=0||a.GPUEndTime<a.GPUStartTime)return 0;
    id<MTLCommandBuffer> invalid=[q commandBuffer];
    [invalid blitCommandEncoder];[invalid commit];[invalid waitUntilCompleted];
    return invalid.error&&invalid.status==MTLCommandBufferStatusError;
}

static int blits_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    unsigned data[16]={1,2,3,4,0,0,0,0,5,6,7,8};
    id<MTLBuffer> src=shared(d,data,sizeof data),dst=[d newBufferWithLength:sizeof data options:0];
    id<MTLTexture> a=image2d(d,MTLPixelFormatRGBA8Unorm,4,2,MTLTextureUsageShaderRead);
    id<MTLTexture> b=image2d(d,MTLPixelFormatRGBA8Unorm,4,2,MTLTextureUsageShaderRead);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLBlitCommandEncoder> e=[c blitCommandEncoder];
    if(!src||!dst.contents||!a||!b||!e)return 0;
    MTLSize size=MTLSizeMake(4,2,1);MTLOrigin origin=MTLOriginMake(0,0,0);
    [e fillBuffer:dst range:NSMakeRange(0,sizeof data) value:0x55];
    [e copyFromBuffer:src sourceOffset:0 sourceBytesPerRow:32 sourceBytesPerImage:0 sourceSize:size
        toTexture:a destinationSlice:0 destinationLevel:0 destinationOrigin:origin options:MTLBlitOptionNone];
    [e generateMipmapsForTexture:a];
    [e copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:origin sourceSize:size
        toTexture:b destinationSlice:0 destinationLevel:0 destinationOrigin:origin];
    [e synchronizeTexture:b slice:0 level:0];
    [e copyFromTexture:b sourceSlice:0 sourceLevel:0 sourceOrigin:origin sourceSize:size
        toBuffer:dst destinationOffset:0 destinationBytesPerRow:32 destinationBytesPerImage:0 options:MTLBlitOptionNone];
    [e synchronizeResource:dst];[e endEncoding];
    for(int i=0;i<16;i++)if(i%8>=4)data[i]=0x55555555;
    return submit(c)&&!memcmp(dst.contents,data,sizeof data);
}

static int passes_probe(id<MTLDevice> d,id<MTLCommandQueue> q){
    MTLPixelFormat fmt=MTLPixelFormatRGBA8Unorm;
    id<MTLTexture> a=image2d(d,fmt,8,8,MTLTextureUsageRenderTarget);
    id<MTLTexture> b=image2d(d,fmt,8,8,MTLTextureUsageRenderTarget);
    MTLRenderPipelineDescriptor *pd=pipeline_descriptor(d,fmt,0,0,0);
    pd.colorAttachments[1].pixelFormat=fmt;
    pd.colorAttachments[1].writeMask=MTLColorWriteMaskNone;
    NSError *err=nil;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithDescriptor:pd error:&err];
    struct point points[]={
        {{-1,-1,.5,1},{1,0,0,1}},{{-1,1,.5,1},{1,0,0,1}},
        {{1,-1,.5,1},{1,0,0,1}},{{1,1,.5,1},{1,0,0,1}}
    };
    uint16_t indices[]={0,1,2,3};
    id<MTLBuffer> vb=shared(d,points,sizeof points),ib=shared(d,indices,sizeof indices);
    if(!a||!b||!ps||!vb||!ib)return 0;
    MTLRenderPassDescriptor *p=pass(a,nil);
    p.colorAttachments[0].storeAction=MTLStoreActionUnknown;
    p.colorAttachments[1].texture=b;
    p.colorAttachments[1].loadAction=MTLLoadActionClear;
    p.colorAttachments[1].storeAction=MTLStoreActionStore;
    p.colorAttachments[1].clearColor=MTLClearColorMake(0,1,0,1);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:p];
    if(!e)return 0;
    [e setColorStoreAction:MTLStoreActionStore atIndex:0];
    [e setRenderPipelineState:ps];
    [e setTriangleFillMode:MTLTriangleFillModeLines];
    [e setCullMode:MTLCullModeNone];
    [e setBlendColorRed:1 green:0 blue:0 alpha:1];
    MTLViewport view={0,0,8,8,0,1};MTLScissorRect clip={0,0,4,8};
    [e setViewports:&view count:1];[e setScissorRects:&clip count:1];
    NSUInteger offset=0;
    [e setVertexBuffers:&vb offsets:&offset withRange:NSMakeRange(0,1)];
    [e setFragmentBuffers:&vb offsets:&offset withRange:NSMakeRange(1,1)];
    id<MTLTexture> tex=nil;id<MTLSamplerState> samp=nil;
    [e setFragmentTextures:&tex withRange:NSMakeRange(0,1)];
    [e setFragmentSamplerStates:&samp withRange:NSMakeRange(0,1)];
    [e setFragmentBytes:points length:16 atIndex:2];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:2 baseInstance:1];
    [e setTriangleFillMode:MTLTriangleFillModeFill];
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangleStrip indexCount:4 indexType:MTLIndexTypeUInt16
        indexBuffer:ib indexBufferOffset:0 instanceCount:2 baseVertex:0 baseInstance:1];
    [e endEncoding];
    p.colorAttachments[0].loadAction=MTLLoadActionLoad;
    p.colorAttachments[0].storeAction=MTLStoreActionStore;
    p.colorAttachments[1].loadAction=MTLLoadActionLoad;
    e=[c renderCommandEncoderWithDescriptor:p];[e endEncoding];
    if(!submit(c))return 0;
    uint32_t front[64]={0},back[64]={0};
    [a getBytes:front bytesPerRow:32 fromRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0];
    [b getBytes:back bytesPerRow:32 fromRegion:MTLRegionMake2D(0,0,8,8) mipmapLevel:0];
    for(int i=0;i<64;i++)if(front[i]!=(i%8<4?0xff0000ffu:0xffff0000u)||back[i]!=0xff00ff00u)return 0;
    return 1;
}

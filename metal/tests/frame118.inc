// SPDX-License-Identifier: MIT
// Use only the project's flat and texture fixtures. Read back outside timing.
static int test_frame_preserves_sampled_pixels(id<MTLDevice> d,id<MTLCommandQueue> q)
{
    enum { W=1280,H=800,N=21 };
    static uint32_t pattern[2][H][W],pixels[H][W];
    double ms[N];
    struct point vertices[]={
        {{-1, 1,.5,1},{0,0,0,1}},{{3,1,.5,1},{2,0,0,1}},
        {{-1,-3,.5,1},{0,2,0,1}}
    };
    id<MTLBuffer> vb=shared(d,vertices,sizeof vertices);
    id<MTLTexture> dst=image2d(d,MTLPixelFormatBGRA8Unorm,W,H,MTLTextureUsageRenderTarget);
    id<MTLTexture> src[2];
    id<MTLSamplerState> sampler=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    id<MTLRenderPipelineState> state=pipeline(d,MTLPixelFormatBGRA8Unorm,0,1,1);
    if(!q||!vb||!dst||!sampler||!state)return 0;
    for(unsigned k=0;k<2;k++){
        src[k]=image2d(d,MTLPixelFormatBGRA8Unorm,W,H,MTLTextureUsageShaderRead);
        if(!src[k])return 0;
        for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++)
            pattern[k][y][x]=0xff000000u|(k<<23)|(y<<12)|x;
        [src[k] replaceRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0
                    withBytes:pattern[k] bytesPerRow:W*4];
    }
    for(unsigned frame=0;frame<N+3;frame++) @autoreleasepool {
        id<MTLCommandBuffer> c=[q commandBuffer];
        for(unsigned p=0;p<7;p++){
            MTLRenderPassDescriptor *rp=pass(dst,nil);
            if(p)rp.colorAttachments[0].loadAction=MTLLoadActionLoad;
            id<MTLRenderCommandEncoder> e=[c renderCommandEncoderWithDescriptor:rp];
            if(!e)return 0;
            [e setRenderPipelineState:state];
            [e setViewport:(MTLViewport){0,0,W,H,0,1}];
            [e setVertexBuffer:vb offset:0 atIndex:0];
            [e setFragmentSamplerState:sampler atIndex:0];
            for(unsigned i=0;i<(p<4?1u:38u);i++){
                unsigned j=p<4?p:(p-4)*38+i;
                MTLScissorRect rect={0,0,W,H};
                if(p>=4)rect=(MTLScissorRect){(j%19)*64,(j/19)*128,48,96};
                [e setScissorRect:rect];
                [e setFragmentTexture:src[(j+frame)&1] atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }
            [e endEncoding];
        }
        if(!submit(c)||c.GPUEndTime<=c.GPUStartTime)return 0;
        if(frame>=3)ms[frame-3]=1000*(c.GPUEndTime-c.GPUStartTime);
        if(frame<2||frame==N+2){
            memset(pixels,0,sizeof pixels);
            [dst getBytes:pixels bytesPerRow:W*4 fromRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0];
            for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){
                unsigned cell=x<19*64&&y<6*128&&x%64<48&&y%128<96 ? y/128*19+x/64 : 3;
                if(pixels[y][x]!=pattern[(cell+frame)&1][y][x]){
                    fprintf(stderr,"frame %u mismatch at %u,%u\n",frame,x,y);
                    return 0;
                }
            }
        }
    }
    for(unsigned i=1;i<N;i++)for(unsigned j=i;j&&ms[j]<ms[j-1];j--){
        double tmp=ms[j];ms[j]=ms[j-1];ms[j-1]=tmp;
    }
    printf("frame118 submit-through-fence ms n=%d median=%.3f p95=%.3f\n",N,ms[N/2],ms[19]);
    return 1;
}

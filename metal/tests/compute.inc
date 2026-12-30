// Exercise the same AIR bitcode as the Rust bridge. Guard both ends of the
// output so an offset error cannot masquerade as a successful launch.
static int compute_api(id<MTLDevice> d,id<MTLCommandQueue> q){
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithURL:[NSURL fileURLWithPath:@"metal/tests/fill.air"] error:&err];
    MTLFunctionDescriptor *fd=[MTLFunctionDescriptor new];
    fd.name=@"fill_k";fd.specializedName=@"probe";
    id<MTLFunction> f=[lib newFunctionWithDescriptor:fd error:&err];
    if(![f.name isEqualToString:@"probe"])return 0;
    MTLComputePipelineDescriptor *desc=[MTLComputePipelineDescriptor new];desc.computeFunction=f;
    MTLComputePipelineReflection *r=nil;
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionArgumentInfo reflection:&r error:&err];
    if(!p||err||r.arguments.count!=1||p.threadExecutionWidth!=32||
       p.maxTotalThreadsPerThreadgroup!=512||p.staticThreadgroupMemoryLength)return 0;
    __block unsigned calls=0;
    [d newComputePipelineStateWithFunction:f options:MTLPipelineOptionArgumentInfo
        completionHandler:^(id<MTLComputePipelineState> state,MTLComputePipelineReflection *info,NSError *failure){
            if(state&&info.arguments.count==1&&!failure)calls++;
        }];
    desc.maxTotalThreadsPerThreadgroup=513;
    if([d newComputePipelineStateWithDescriptor:desc options:0 reflection:&r error:&err]||!err||r)return 0;
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
    [e setComputePipelineState:p];
    [e dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(513,1,1)];
    [e endEncoding];
    return calls==1&&c.error!=nil;
}
static int compute_run(id<MTLDevice> d,id<MTLCommandQueue> q,unsigned mode){
    id<MTLFunction> f=shader(d,@"metal/tests/fill.air",@"fill_k");
    NSError *err=nil;
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:&err];
    id<MTLBuffer> b=[d newBufferWithLength:768 options:0];
    uint32_t args[]={0,2,1,1};
    id<MTLBuffer> indirect=[d newBufferWithBytes:args length:sizeof args options:0];
    id<MTLFence> fence=[d newFence];
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
    if(!p||!b.contents||!indirect||!fence||!e)return 0;
    memset(b.contents,0x55,b.length);
    [e pushDebugGroup:@"fill"];
    [e setComputePipelineState:p];
    [e setBytes:args length:sizeof args atIndex:1];
    [e setBuffer:b offset:0 atIndex:0];
    [e setBufferOffset:256 atIndex:0];
    [e setThreadgroupMemoryLength:0 atIndex:0];
    MTLSize l=MTLSizeMake(32,1,1);
    if(mode==3)[e dispatchThreads:MTLSizeMake(47,1,1) threadsPerThreadgroup:l];
    else if(mode==2)[e dispatchThreadgroupsWithIndirectBuffer:indirect indirectBufferOffset:4 threadsPerThreadgroup:l];
    else if(mode==1)[e dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:l];
    else [e dispatchThreadgroups:MTLSizeMake(2,1,1) threadsPerThreadgroup:l];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e updateFence:fence];[e popDebugGroup];[e endEncoding];
    e=[c computeCommandEncoder];[e waitForFence:fence];[e endEncoding];
    if(!submit(c))return 0;
    for(unsigned i=0;i<192;i++)
        if(((uint32_t *)b.contents)[i]!=(i>=64&&i<(mode==3?111:128)?i-64+13:0x55555555u))return 0;
    return 1;
}
static int compute_groups(id<MTLDevice>d,id<MTLCommandQueue>q){return compute_run(d,q,0);}
static int compute_threads(id<MTLDevice>d,id<MTLCommandQueue>q){return compute_run(d,q,1);}
static int compute_indirect(id<MTLDevice>d,id<MTLCommandQueue>q){return compute_run(d,q,2);}
static int compute_tail(id<MTLDevice>d,id<MTLCommandQueue>q){return compute_run(d,q,3);}
static int compute_sample(id<MTLDevice>d,id<MTLCommandQueue>q){
    id<MTLFunction> f=shader(d,@"metal/tests/fetch.air",@"fetch_k");
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:NULL];
    id<MTLTexture> t=image2d(d,MTLPixelFormatRGBA8Unorm,1,1,MTLTextureUsageShaderRead);
    id<MTLSamplerState> s=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
    id<MTLBuffer> b=[d newBufferWithLength:16 options:0];
    if(!p||!s||!t||!b.contents)return 0;
    uint8_t green[]={0,255,0,255};
    [t replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:green bytesPerRow:4];
    memset(b.contents,0,16);
    id<MTLCommandBuffer> c=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
    float bias[]={2,3,4,5};
    [e setComputePipelineState:p];
    [e setTexture:t atIndex:0];
    [e setSamplerState:s atIndex:0];
    [e setBuffer:b offset:0 atIndex:0];
    [e setBytes:bias length:16 atIndex:1];
    [e dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
    [e endEncoding];
    const float want[]={2,4,4,6};
    return e&&submit(c)&&!memcmp(b.contents,want,16);
}
// Every thread writes its own position. A single pixel at 0,0 can't show a wrong address (Apple's box and tent
// filters wrote outside a 16-byte picture on 2026-12-29).
static int compute_spread(id<MTLDevice>d,id<MTLCommandQueue>q){
    for(int pair=0;pair<2;pair++){
        id<MTLFunction> f=shader(d,@"metal/tests/spread.air",pair?@"pair_k":@"spread_k");
        id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:NULL];
        if(!p)return 0;
        const unsigned sizes[][2]={{8,8},{64,64},{30,7},{300,200}};
        for(unsigned i=0;i<4;i++)@autoreleasepool{
            unsigned w=sizes[i][0],h=sizes[i][1];
            printf("compute spread %s %ux%u\n",pair?"pair":"single",w,h);fflush(stdout);
            id<MTLTexture> t=image2d(d,MTLPixelFormatRGBA32Float,w,h,MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead);
            id<MTLCommandBuffer> c=[q commandBuffer];
            id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
            if(!e||!t)return 0;
            [e setComputePipelineState:p];
            [e setTexture:t atIndex:0];
            // The second size and later run past the edge too: Metal drops those writes, the chip stops on them.
            unsigned over=i?37:0;
            [e dispatchThreads:MTLSizeMake((pair?w/2:w)+over,h+over,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
            [e endEncoding];
            if(!submit(c)){puts("command failed");return 0;}
            NSMutableData *m=[NSMutableData dataWithLength:w*h*16];
            [t getBytes:m.mutableBytes bytesPerRow:w*16 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
            const float *v=m.bytes;
            for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++,v+=4)
                if(v[0]!=x||v[1]!=y||v[2]!=0||v[3]!=1){printf("pixel %u,%u is %g %g %g %g\n",x,y,v[0],v[1],v[2],v[3]);return 0;}
        }
    }
    return 1;
}
static int compute_images(id<MTLDevice>d,id<MTLCommandQueue>q){
    id<MTLFunction> f=shader(d,@"metal/tests/paint.air",@"paint_k");
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:NULL];
    if(!p)return 0;
    const struct {MTLPixelFormat fmt;unsigned bytes;uint8_t want[16];} cases[]={
        {MTLPixelFormatRGBA8Unorm,4,{255,0,0,255}}, {MTLPixelFormatBGRA8Unorm,4,{0,0,255,255}},
        {MTLPixelFormatR8Unorm,1,{255}}, {MTLPixelFormatRG8Unorm,2,{255,0}},
        {MTLPixelFormatR16Float,2,{0,60}}, {MTLPixelFormatR32Float,4,{0,0,128,63}},
        {MTLPixelFormatRGBA16Float,8,{0,60,0,0,0,0,0,60}}, {MTLPixelFormatRG16Float,4,{0,60,0,0}},
        {MTLPixelFormatRG32Float,8,{0,0,128,63}}, {MTLPixelFormatRGBA32Float,16,{0,0,128,63,0,0,0,0,0,0,0,0,0,0,128,63}}
    };
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++)@autoreleasepool{
        printf("compute write format %lu\n",(unsigned long)cases[i].fmt);fflush(stdout);
        id<MTLTexture> t=image2d(d,cases[i].fmt,1,1,MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead);
        id<MTLCommandBuffer> c=[q commandBuffer];
        id<MTLComputeCommandEncoder> e=[c computeCommandEncoder];
        if(!e||!t)return 0;
        [e setComputePipelineState:p];
        [e setTexture:t atIndex:0];
        [e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
        [e endEncoding];
        if(!submit(c))return 0;
        uint8_t got[16]={0};
        [t getBytes:got bytesPerRow:cases[i].bytes fromRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0];
        if(memcmp(got,cases[i].want,cases[i].bytes))return 0;
    }
    return 1;
}

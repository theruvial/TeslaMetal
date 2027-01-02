// SPDX-License-Identifier: MIT
// Vulkan specializes the block at pipeline creation. Metal supplies it at dispatch.
// Keep a small set of exact variants per PSO and let queued commands retain evictions.
#include "Grid.h"
@interface TVVariant:NSObject {
@public uint32_t values[40]; VkPipeline handle;
}
@end
@implementation TVVariant
- (void)dealloc{if(handle)vkDestroyPipeline(gpu,handle,NULL);}
@end
@interface TVComputeState:TVPipeline<MTLComputePipelineState>{
@public uint32_t info[3]; BOOL multiple; NSMutableArray *variants; NSString *kernel;
}
@end
@implementation TVComputeState
- (NSUInteger)maxTotalThreadsPerThreadgroup{return info[0];}
- (NSUInteger)threadExecutionWidth{return info[1];}
- (NSUInteger)staticThreadgroupMemoryLength{return info[2];}
- (BOOL)supportIndirectCommandBuffers{return NO;}
- (NSUInteger)imageblockMemoryLengthForDimensions:(MTLSize)d{return 0;}
@end

static TVVariant *variant(TVComputeState *p,MTLSize local,const uint32_t *lengths,BOOL edge,NSError **err){
    const TVKOutput *o=p->out;
    uint32_t words[40]={0};
    VkSpecializationMapEntry entries[40];
    NSUInteger total=p->info[2];
    for(size_t i=0;i<o->nspec;i++){
        TVKSpec s=o->spec[i];
        entries[i]=(VkSpecializationMapEntry){s.id,4*(uint32_t)i,4};
        switch(s.kind){
        case 1:words[i]=local.width;break;
        case 2:words[i]=local.height;break;
        case 3:words[i]=local.depth;break;
        case 36:words[i]=edge;break;
        case 4:words[i]=local.width*local.height*local.depth;break;
        default:
            if(s.kind<5||s.kind>=36||!lengths||!lengths[s.kind-5])
                return refuse(err,@"missing threadgroup memory argument");
            total+=words[i]=lengths[s.kind-5];break;
        }
    }
    if(total>16352)return refuse(err,@"threadgroup memory exceeds 16352 bytes");
    @synchronized(p){
        for(TVVariant *v in p->variants)
            if(!memcmp(words,v->values,sizeof words))return v;
        TVVariant *v=[TVVariant new];
        memcpy(v->values,words,sizeof words);
        VkSpecializationInfo spec={(uint32_t)o->nspec,entries,o->nspec*4,words};
        VkComputePipelineCreateInfo ci={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,
                    .module=p->vs,.pName=o->compute.entry,.pSpecializationInfo=&spec},.layout=p->layout};
        VkResult rc=vkCreateComputePipelines(gpu,shaderCache,1,&ci,NULL,&v->handle);
        if(rc||!v->handle)return refuse(err,[NSString stringWithFormat:@"%@ compute compile failed (%d)",p->kernel,rc]);
        if(p->variants.count==16)[p->variants removeObjectAtIndex:0];
        [p->variants addObject:v];
        return v;
    }
}

// Reflection uses the AIR argument names and access qualifiers. Never expose a
// pointer into the translator after the library has been released.
static NSUInteger dataType(NSString *type){
    if([type isEqual:@"UInt"])return MTLDataTypeUInt;
    if([type isEqual:@"Int"])return MTLDataTypeInt;
    if([type isEqual:@"Float"])return MTLDataTypeFloat;
    if([type isEqual:@"Half"])return MTLDataTypeHalf;
    if([type isEqual:@"Struct"])return MTLDataTypeStruct;
    return MTLDataTypeNone;
}
@interface TVArgument:TVObject{
@public NSDictionary *row,*detail; NSUInteger kind;
}
@end
@implementation TVArgument
- (NSString *)name{return row[@"name"];}
- (NSString *)description{return [NSString stringWithFormat:@"%@:%lu:%lu",row[@"name"],(unsigned long)kind,(unsigned long)[self index]];}
- (NSUInteger)index{return [row[@"index"] unsignedIntValue];}
- (NSUInteger)type{return kind;}
- (NSUInteger)access{return [row[@"access"] isEqual:@"ReadWrite"]?1:[row[@"access"] isEqual:@"WriteOnly"]?2:0;}
- (BOOL)isActive{return [row[@"used"] unsignedIntValue]!=0;}
- (NSUInteger)arrayLength{return 1;}
- (NSUInteger)bufferAlignment{return [detail[@"alignment"] unsignedIntValue];}
- (NSUInteger)bufferDataSize{return [detail[@"data_size"] unsignedIntValue];}
- (NSUInteger)threadgroupMemoryAlignment{return [self bufferAlignment];}
- (NSUInteger)threadgroupMemoryDataSize{return [self bufferDataSize];}
- (NSUInteger)bufferDataType{return dataType(detail[@"data_type"]);}
- (NSUInteger)textureDataType{return dataType(detail[@"data_type"]);}
- (NSUInteger)textureType{return [detail[@"texture_type"] isEqual:@"Type2D"]?MTLTextureType2D:0;}
- (BOOL)isDepthTexture{return [detail[@"is_depth_texture"] unsignedIntValue]!=0;}
@end
@interface TVReflection:TVObject{
@public NSArray *args,*fragment;
    NSData *vertexData,*fragmentData; // what Apple's GL converter wants back
}
@end
@implementation TVReflection
- (NSArray *)arguments{return args;}
- (NSArray *)vertexArguments{return args;}
- (NSArray *)fragmentArguments{return fragment;}
- (NSArray *)tileArguments{return @[];}
- (NSData *)vertexPluginReturnData{return vertexData;}
- (NSData *)fragmentPluginReturnData{return fragmentData;}
- (uint64_t)usageFlags{return 0;}
- (NSDictionary *)performanceStatistics{return @{};}
@end
static TVReflection *reflectKernel(TVFunction *f){
    const char *json=tvk_m2v_function(f->library->lib,f->index)->reflection;
    NSDictionary *meta=[NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:json length:strlen(json)] options:0 error:NULL];
    // A shader with nothing bound describes itself as the bare word null (Firefox's clear, 2026-12-30).
    if(!meta&&strcmp(json,"null"))return nil;
    NSMutableArray *all=[NSMutableArray array];
    for(NSDictionary *r in meta[@"bindings"]){
        if(![r[@"argument"] unsignedIntValue])continue;
        TVArgument *a=[TVArgument new];a->row=r;
        NSString *type=r[@"binding_type"];
        a->kind=[type isEqual:@"Buffer"]?0:[type isEqual:@"ThreadgroupMemory"]?1:
                [type isEqual:@"Texture"]?2:[type isEqual:@"Sampler"]?3:NSNotFound;
        if(a->kind==NSNotFound){NSLog(@"TVKMetal reflection: unknown binding %@",r);return nil;}
        // A sampler's kind is the bare word, with nothing under it (crash on Apple's GL shaders, 2026-12-30).
        id k=r[@"kind"];a->detail=[k isKindOfClass:[NSDictionary class]]?k[type]:nil;
        [all addObject:a];
    }
    TVReflection *result=[TVReflection new];result->args=all;return result;
}
static id builtCompute(id function,MTLComputePipelineDescriptor *d,MTLPipelineOption opts,
                       MTLAutoreleasedComputePipelineReflection *reflection,NSError **error){
    if(reflection)*reflection=nil;
    if(error)*error=nil;
    TVFunction *f=function;
    if(![f isKindOfClass:[TVFunction class]]||f.functionType!=MTLFunctionTypeKernel)
        return refuse(error,@"expected a TVK kernel function");
#ifdef TVK_WATCH
    NSLog(@"TVKMetal compute %@ options %lu",f.name,(unsigned long)opts);
#endif
    if(opts&~MTLPipelineOptionArgumentInfo)return refuse(error,@"compute type reflection and additional pipeline options unavailable");
    // Reading the property makes an empty descriptor, so only a set attribute counts
    // (every MPS kernel was refused here, 2026-12-29). Archives are only a cache hint.
    MTLStageInputOutputDescriptor *in=d.stageInputDescriptor;
    for(NSUInteger i=0;in&&i<31;i++)if(in.attributes[i].format!=MTLAttributeFormatInvalid)
        return refuse(error,@"compute stage input unavailable");
    if(d.supportIndirectCommandBuffers)return refuse(error,@"compute indirect command buffers unavailable");
    TVComputeState *p=[TVComputeState new];p->kernel=f.name;p.label=d.label;
    char why[1024]={0};
    NSMutableData *rows=[NSMutableData data];
    TVKLinks links;
    if(!linkRows(d.linkedFunctions,rows,[NSMutableArray array],&links,error))return nil;
    p->pipe=tvk_m2v_compute_linked(f->library->lib,f->index,f->constants.bytes,
        f->constants.length/sizeof(TVKConstant),&links,p->info,why);
    if(!p->pipe)return refuse(error,[NSString stringWithFormat:@"kernel %@: %s",f.name,why]);
    if(!p->info[0]||p->info[2]>16352||!layoutFor(p)||!shader(p->out->compute,&p->vs))
        return refuse(error,@"unsupported compute layout, module or shared memory size");
    p->multiple=d.threadGroupSizeIsMultipleOfThreadExecutionWidth;
    if(d.maxTotalThreadsPerThreadgroup>p->info[0])return refuse(error,@"requested threadgroup limit exceeds kernel limit");
    if(d.maxTotalThreadsPerThreadgroup)p->info[0]=d.maxTotalThreadsPerThreadgroup;
    if(p->multiple&&p->info[0]<32)return refuse(error,@"kernel requires a complete warp");
    p->variants=[NSMutableArray array];
    // The length of threadgroup memory doesn't change the registers. Any length will do here.
    uint32_t some[31];
    for(unsigned i=0;i<31;i++)some[i]=16;
    TVVariant *first=variant(p,MTLSizeMake(p->info[0]<32?p->info[0]:32,1,1),some,NO,error);
    if(!first)return nil;
    if(computeThreads){
        TVCommand *scratch=[TVCommand new];
        if(!scratch)return refuse(error,@"no command buffer to measure the kernel");
        vkCmdBindPipeline(scratch->cb,VK_PIPELINE_BIND_POINT_COMPUTE,first->handle);
        uint32_t most=computeThreads(scratch->cb);
#ifdef TVK_WATCH
        NSLog(@"TVKMetal kernel %@ allows %u threads, asked for %u",f.name,most,p->info[0]);
#endif
        if(!most)return refuse(error,@"kernel needs more registers than one group can have");
        if(most<p->info[0])p->info[0]=most;
    }
    if(reflection&&opts){
        TVReflection *r=reflectKernel(f);
        if(!r)return refuse(error,@"unsupported kernel reflection");
        *reflection=(MTLComputePipelineReflection *)r;
    }
    return p;
}

static id standInCompute(id made,NSError **error){
    if(made||!standsIn())return made;
    TVComputeState *p=[TVComputeState new];
    p->standIn=YES;p->info[0]=512;p->info[1]=32;
    if(error)*error=nil;
    NSLog(@"TVKMetal STAND-IN compute pipeline: what it computes is missing");
    return p;
}
// Every compute factory goes through here, so none can hand the desktop nil.
static id computeState(id function,MTLComputePipelineDescriptor *d,MTLPipelineOption opts,
                       MTLAutoreleasedComputePipelineReflection *reflection,NSError **error){
    return standInCompute(builtCompute(function,d,opts,reflection,error),error);
}
@interface TVComputeEncoder:TVEncoder<MTLComputeCommandEncoder>{
    uint32_t lengths[31];
    BOOL muted; // the bound pipeline is a stand-in
}
@end
@implementation TVComputeEncoder
SLOTS(,vertex)
- (MTLDispatchType)dispatchType{return MTLDispatchTypeSerial;}
- (void)setComputePipelineState:(id<MTLComputePipelineState>)state{
    VALIDATE([(id)state isKindOfClass:[TVComputeState class]]);
    muted=((TVComputeState *)state)->standIn;
    if(muted){ps=nil;return;}
    ps=(TVComputeState *)state;[cmd->keep addObject:ps];
}
- (void)setThreadgroupMemoryLength:(NSUInteger)n atIndex:(NSUInteger)i{
    VALIDATE(i<31&&!(n%16)&&n<=16352);lengths[i]=(uint32_t)n;
}
- (void)memoryBarrierWithScope:(MTLBarrierScope)s{VALIDATE(s);barrier(cmd->cb);}
- (void)memoryBarrierWithResources:(const id<MTLResource> *)r count:(NSUInteger)n{
    VALIDATE(!n||r);barrier(cmd->cb);
}
- (void)updateFence:(id<MTLFence>)f{VALIDATE([(id)f isKindOfClass:[TVFence class]]);barrier(cmd->cb);}
- (void)waitForFence:(id<MTLFence>)f{[self updateFence:f];}
- (void)endEncoding{if(!ended&&!cmd->committed&&!cmd->failure)barrier(cmd->cb);[super endEncoding];}
- (void)encodeGroups:(MTLSize)g local:(MTLSize)l indirect:(TVBuffer *)b offset:(NSUInteger)offset box:(const TVBox *)box{
    if(muted||usesStandIn(&vertex))return;
    VALIDATE(ps&&l.width&&l.height&&l.depth&&l.width<=512&&l.height<=512&&l.depth<=64);
    TVComputeState *p=(TVComputeState *)ps;
    NSUInteger n=l.width*l.height*l.depth;
    // The multiple is the program's promise about the sizes it passes: dispatchThreads checks that one, not its
    // own smaller edge boxes (review 2027-01-02).
    VALIDATE(n<=p->info[0]&&(box||!p->multiple||!(n%32)));
    if(!b&&(!g.width||!g.height||!g.depth))return;
    VALIDATE(g.width<=65535&&g.height<=65535&&g.depth<=65535);
    uint32_t region[]={0,0,0,(uint32_t)((l.width-1)|((l.height-1)<<10)|((l.depth-1)<<20)),
        (uint32_t)(g.width*l.width),(uint32_t)(g.height*l.height),(uint32_t)(g.depth*l.depth),0};
    if(!box)memcpy(dispatchRegion,region,sizeof region);
    NSError *err=nil;
    TVVariant *v=variant(p,l,lengths,box&&dispatchRegion[3]!=region[3],&err);
    if(!v){[cmd fail:err.localizedDescription];return;}
    [(cmd->inlineData?:cmd->keep) addObject:v];
    barrier(cmd->cb);
    vkCmdBindPipeline(cmd->cb,VK_PIPELINE_BIND_POINT_COMPUTE,v->handle);
    VALIDATE(bindResources(self,NULL,nil));
#ifdef TVK_TIMELINE
    tvNote(cmd," compute %s %lux%lux%lu of %lux%lux%lu%s",p->kernel.UTF8String,(unsigned long)g.width,(unsigned long)g.height,
        (unsigned long)g.depth,(unsigned long)l.width,(unsigned long)l.height,(unsigned long)l.depth,b?" indirect":"");
    for(unsigned i=0;i<31;i++)if(vertex.buf[i])tvNote(cmd," b%u:%lu@%lu",i,(unsigned long)vertex.buf[i]->size,(unsigned long)vertex.offset[i]);
    for(unsigned i=0;i<31;i++)if(vertex.tex[i])tvNote(cmd," t%u:%ux%u",i,vertex.tex[i]->w,vertex.tex[i]->h);
#endif
    if(b)vkCmdDispatchIndirect(cmd->cb,b->buf,b->shift+offset);
    else vkCmdDispatch(cmd->cb,g.width,g.height,g.depth);
}
- (void)dispatchThreadgroups:(MTLSize)g threadsPerThreadgroup:(MTLSize)l{
    [self encodeGroups:g local:l indirect:nil offset:0 box:NULL];
}
- (void)dispatchThreads:(MTLSize)t threadsPerThreadgroup:(MTLSize)l{
    if(muted)return;
    VALIDATE(ps&&l.width<=512&&l.height<=512&&l.depth<=64);
    TVBox boxes[8];
    uint64_t grid[]={t.width,t.height,t.depth};
    uint32_t local[]={l.width,l.height,l.depth};
    int count=tvSplitGrid(grid,local,boxes);
    TVComputeState *p=(TVComputeState *)ps;
    VALIDATE(count>=0&&l.width*l.height*l.depth<=p->info[0]&&(!p->multiple||!(l.width*l.height*l.depth%32)));
    for(int i=0;i<count&&!cmd->failure;i++){
        TVBox *b=&boxes[i];
        MTLSize g=MTLSizeMake(b->groups[0],b->groups[1],b->groups[2]);
        MTLSize actual=MTLSizeMake(b->size[0],b->size[1],b->size[2]);
        uint32_t region[]={b->base[0],b->base[1],b->base[2],
            (local[0]-1)|((local[1]-1)<<10)|((local[2]-1)<<20),
            (uint32_t)t.width,(uint32_t)t.height,(uint32_t)t.depth,0};
        memcpy(dispatchRegion,region,sizeof region);
        [self encodeGroups:g local:actual indirect:nil offset:0 box:b];
    }
}
- (void)dispatchThreadgroupsWithIndirectBuffer:(id<MTLBuffer>)arg indirectBufferOffset:(NSUInteger)o threadsPerThreadgroup:(MTLSize)l{
    TVBuffer *b=(TVBuffer *)arg;
    VALIDATE([b isKindOfClass:[TVBuffer class]]&&!b->imported&&!(o%4)&&o<=b->size&&b->size-o>=12);
    [cmd->keep addObject:b];name(cmd,b);
    // MultiRegion is false, so the shader reads NumWorkgroups from hardware.
    [self encodeGroups:(MTLSize){0} local:l indirect:b offset:o box:NULL];
}
@end

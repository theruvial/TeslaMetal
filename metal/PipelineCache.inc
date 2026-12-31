// SPDX-License-Identifier: MIT
// Only our linked translator and ICD builds are eligible for reuse.
#include <mach-o/loader.h>
#include "CacheIdentity.h"
static int buildID(const void *symbol,unsigned char uuid[16]){
    Dl_info info;
    if(!dladdr(symbol,&info)||!info.dli_fbase)return 0;
    const struct mach_header *h=info.dli_fbase;
    if(h->magic!=MH_MAGIC_64)return 0;
    const char *p=(const char *)h+sizeof(struct mach_header_64);
    for(unsigned i=0;i<h->ncmds;i++){
        const struct load_command *cmd=(const void *)p;
        if(cmd->cmd==LC_UUID&&cmd->cmdsize==sizeof(struct uuid_command)){
            memcpy(uuid,((const struct uuid_command *)p)->uuid,16);return 1;
        }
        p+=cmd->cmdsize;
    }
    return 0;
}
static void hashFunction(CC_SHA256_CTX *ctx,TVFunction *fn){
    CC_SHA256_Update(ctx,&fn->library->hash,sizeof(Digest));
    CC_SHA256_Update(ctx,&fn->index,sizeof fn->index);
    const TVKConstant *rows=fn->constants.bytes;
    size_t n=fn->constants.length/sizeof *rows;
    CC_SHA256_Update(ctx,&n,sizeof n);
    for(size_t i=0;i<n;i++){
        TVKConstant c=rows[i];
        size_t length=c.name?strlen(c.name)+1:0;
        CC_SHA256_Update(ctx,&length,sizeof length);
        if(length)CC_SHA256_Update(ctx,c.name,(CC_LONG)length);
        else CC_SHA256_Update(ctx,&c.index,sizeof c.index);
        CC_SHA256_Update(ctx,&c.type,sizeof c.type);
        CC_SHA256_Update(ctx,&c.size,sizeof c.size);
        CC_SHA256_Update(ctx,c.bytes,c.size);
    }
}
static void hashLinked(CC_SHA256_CTX *ctx,unsigned char stage,NSArray *linked){
    // Nothing is added without linked functions, so those keys stay as they were.
    for(TVFunction *fn in linked){
        CC_SHA256_Update(ctx,&stage,1);
        hashFunction(ctx,fn);
        const char *name=fn->alias.UTF8String?:"";
        CC_SHA256_Update(ctx,name,(CC_LONG)strlen(name)+1);
        unsigned char specialized=fn->specialized;
        CC_SHA256_Update(ctx,&specialized,1);
    }
}
static int pipelineKey(Digest *key,TVFunction *v,TVFunction *f,NSArray *vertexLinked,NSArray *fragmentLinked,const TVKRender *r,
                       VkFormat zs,const uint32_t *formats,const VkPipelineColorBlendAttachmentState *blends,uint32_t multisample){
    static int dir=-1;
    static unsigned char builds[48];
    static dispatch_once_t once;
    dispatch_once(&once,^{
        if(buildID((void *)tvk_m2v_open,builds)&&buildID((void *)vkCreateGraphicsPipelines,builds+16)&&
           buildID((void *)TVKMetalCreateDevice,builds+32))dir=cacheFolder();
    });
    if(dir<0)return -1;
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    CC_SHA256_Update(&ctx,builds,sizeof builds);
    hashFunction(&ctx,v);hashFunction(&ctx,f);
    hashLinked(&ctx,'v',vertexLinked);hashLinked(&ctx,'f',fragmentLinked);
    CC_SHA256_Update(&ctx,&zs,sizeof zs);
    CC_SHA256_Update(&ctx,r,sizeof *r);
    CC_SHA256_Update(&ctx,formats,8*sizeof *formats);
    CC_SHA256_Update(&ctx,blends,8*sizeof *blends);
    CC_SHA256_Update(&ctx,&multisample,sizeof multisample);
    CC_SHA256_Final(key->b,&ctx);
    return dir;
}
static BOOL pipelinePair(VkPipelineCache cache,VkGraphicsPipelineCreateInfo ci,TVRenderState *p,
                         VkResult *failResult,const char **failStep){
    watchPhase("fill",0);
    VkResult result=vkCreateGraphicsPipelines(gpu,cache,1,&ci,NULL,&p->pipeline);
    if(result){*failResult=result;*failStep="graphics pipeline";return NO;}
    VkPipelineRasterizationStateCreateInfo wire=*ci.pRasterizationState;
    wire.polygonMode=VK_POLYGON_MODE_LINE;ci.pRasterizationState=&wire;
    watchPhase("wire",0);
    result=vkCreateGraphicsPipelines(gpu,cache,1,&ci,NULL,&p->wire);
    if(!result)return YES;
    *failResult=result;*failStep="wireframe pipeline";
    vkDestroyPipeline(gpu,p->pipeline,NULL);p->pipeline=VK_NULL_HANDLE;
    return NO;
}
static BOOL compilePair(int dir,Digest key,VkGraphicsPipelineCreateInfo ci,TVRenderState *p,
                        VkResult *failResult,const char **failStep){
    if(dir<0)return pipelinePair(shaderCache,ci,p,failResult,failStep);
    // Try the process cache first. Never serialize its unrelated shaders.
    if(shaderCache){
        VkGraphicsPipelineCreateInfo quick=ci;
        quick.flags|=VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        if(pipelinePair(shaderCache,quick,p,failResult,failStep))return YES;
    }
    watchPhase("cache-read",0);
    size_t n=0;
    void *bytes=cacheRead(dir,key,&n);
    if(bytes&&!sameCacheDevice(&cacheDevice,bytes,n)){free(bytes);bytes=NULL;n=0;}
    VkPipelineCacheCreateInfo init={.sType=VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .initialDataSize=n,.pInitialData=bytes};
    VkPipelineCache local;
    VkResult result=vkCreatePipelineCache(gpu,&init,NULL,&local);
    free(bytes);
    if(result)return pipelinePair(shaderCache,ci,p,failResult,failStep);
    BOOL ok=pipelinePair(local,ci,p,failResult,failStep);
    watchPhase("cache-merge-write-destroy",0);
    if(ok){
        if(shaderCache)vkMergePipelineCaches(gpu,shaderCache,1,&local);
        size_t size=0;
        if(!n&&!vkGetPipelineCacheData(gpu,local,&size,NULL)&&size&&size<=cacheLimit){
            void *data=malloc(size);
            if(data&&!vkGetPipelineCacheData(gpu,local,&size,data)&&
               sameCacheDevice(&cacheDevice,data,size))cacheWrite(dir,key,data,size);
            free(data);
        }
    }
    vkDestroyPipelineCache(gpu,local,NULL);
    return ok||(n&&pipelinePair(shaderCache,ci,p,failResult,failStep));
}

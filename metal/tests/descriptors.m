/* SPDX-License-Identifier: MIT
 * Build check, no GPU and no device. Apple's descriptor classes are real here
 * while the objects stored in them are ours, so find out on this machine
 * whether a setter asks them for something we do not answer. Any such selector
 * is logged by name by TVObject, or ends the program. */
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <stdio.h>
#include "tvk_m2v.h"

@interface NSObject (FunctionSnapshotProbe)
- (id)tvkFunctionWithName:(NSString *)name constants:(NSArray *)rows;
@end

/* The factories need a device, so fill a bare object's ivar by name. */
static void *field(id object,const char *name)
{
    Ivar v=class_getInstanceVariable(object_getClass(object),name);
    return v ? (char *)(__bridge void *)object+ivar_getOffset(v) : NULL;
}

/* A real library behind the function: a setter may ask for its name. */
static id<MTLFunction> function(void)
{
    static unsigned char air[1<<16];
    char why[1024]={0};
    FILE *file=fopen("metal/tests/flat.air","rb");
    size_t n=file ? fread(air,1,sizeof air,file) : 0;
    if (file) fclose(file);
    TVKLib *lib=n ? tvk_m2v_open(air,n,why) : NULL;
    id library=[NSClassFromString(@"TVLibrary") new];
    id f=[NSClassFromString(@"TVFunction") new];
    if (!lib || !library || !f || !field(library,"lib") || !field(f,"library")) return nil;
    *(TVKLib **)field(library,"lib")=lib;
    object_setIvar(f,class_getInstanceVariable(object_getClass(f),"library"),library);
    return f;
}

static int constant_snapshot(id f){
    id library=object_getIvar(f,class_getInstanceVariable(object_getClass(f),"library"));
    NSMutableData *data=[NSMutableData dataWithLength:1];
    *(uint8_t *)data.mutableBytes=17;
    id specialized=[library tvkFunctionWithName:@"flat_v" constants:@[@{@"data":data,@"type":@1,@"index":@0}]];
    if(!specialized)return 0;
    *(uint8_t *)data.mutableBytes=42;
    NSData *rows=object_getIvar(specialized,class_getInstanceVariable(object_getClass(specialized),"constants"));
    const TVKConstant *row=rows.bytes;
    return rows.length==sizeof *row&&row->size==1&&*(const uint8_t *)row->bytes==17;
}

int main(void)
{
    @autoreleasepool {
        id<MTLFunction> f=function();
        if (!f || !constant_snapshot(f)) return 1;
        id<MTLTexture> t=(id<MTLTexture>)[NSClassFromString(@"TVTexture") new];
        MTLRenderPipelineDescriptor *p=[MTLRenderPipelineDescriptor new];
        p.vertexFunction=f;
        p.fragmentFunction=f;
        MTLRenderPipelineDescriptor *copy=[p copy];
        MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=t;
        pass.depthAttachment.texture=t;
        int ok=f && t && copy.vertexFunction==f && copy.fragmentFunction==f &&
            pass.colorAttachments[0].texture==t && pass.depthAttachment.texture==t;
        /* The layer's own device object: judging a depth state needs no GPU. Untouched
         * face descriptors are not nil, which once got every depth state refused. */
        id<MTLDevice> device=(id<MTLDevice>)[NSClassFromString(@"TVDevice") new];
        MTLDepthStencilDescriptor *plain=[MTLDepthStencilDescriptor new];
        plain.depthCompareFunction=MTLCompareFunctionLess;
        plain.depthWriteEnabled=YES;
        ok=ok && device && plain.frontFaceStencil && plain.backFaceStencil &&
            [device newDepthStencilStateWithDescriptor:plain];
        MTLDepthStencilDescriptor *front=[plain copy];
        front.frontFaceStencil.depthStencilPassOperation=MTLStencilOperationReplace;
        MTLDepthStencilDescriptor *back=[plain copy];
        back.backFaceStencil.stencilCompareFunction=MTLCompareFunctionEqual;
        ok=ok && [device newDepthStencilStateWithDescriptor:front] &&
            [device newDepthStencilStateWithDescriptor:back];
        printf("{\"descriptors\":true,\"pass\":%s}\n",ok ? "true" : "false");
        return !ok;
    }
}

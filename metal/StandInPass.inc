// SPDX-License-Identifier: MIT
// The pipeline and pass side of StandIn.inc.
static id standInRender(id made,MTLRenderPipelineDescriptor *d,NSError **error){
    if(made||!standsIn())return made;
    TVRenderState *p=[TVRenderState new];
    p->standIn=YES;p->samples=d.rasterSampleCount;p.label=d.label;
    if(error)*error=nil;
    NSLog(@"TVKMetal STAND-IN render pipeline for %@: what it draws is missing",d.label?:d.fragmentFunction.name);
    return p;
}
static BOOL usesStandIn(const Slots *s){
    for(unsigned i=0;i<31;i++)if(s->tex[i]&&s->tex[i]->standIn)return YES;
    return NO;
}
static BOOL standInPass(MTLRenderPassDescriptor *d){
    TVTexture *t;
    for(unsigned i=0;i<8;i++){
        t=(TVTexture *)d.colorAttachments[i].texture;
        if([t isKindOfClass:[TVTexture class]]&&t->standIn)return YES;
        t=(TVTexture *)d.colorAttachments[i].resolveTexture;
        if([t isKindOfClass:[TVTexture class]]&&t->standIn)return YES;
    }
    t=(TVTexture *)d.depthAttachment.texture;
    if([t isKindOfClass:[TVTexture class]]&&t->standIn)return YES;
    t=(TVTexture *)d.stencilAttachment.texture;
    return [t isKindOfClass:[TVTexture class]]&&t->standIn;
}
// A pass into a stand-in picture records nothing. Every method of the protocol ends up in forwardInvocation.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wprotocol"
@interface TVMutedRender:TVEncoder<MTLRenderCommandEncoder>
@end
@implementation TVMutedRender
- (void)forwardInvocation:(NSInvocation *)call{
    NSUInteger len=call.methodSignature.methodReturnLength;
    if(len){void *zero=calloc(1,len);[call setReturnValue:zero];free(zero);}
}
@end
#pragma clang diagnostic pop

// SPDX-License-Identifier: MIT
// Unknown stores are recorded conservatively as STORE. Discard permits
// preserved contents. Resolve and custom samples require multisample images.
static BOOL beginPass(TVCommand *c,TVRender *e,MTLRenderPassDescriptor *d){
    VkRenderingAttachmentInfo colors[8]={0},depth,stencil;
    uint32_t count=0;
    e->passCount=0;e->passKind=0;e->cutSet=NO;e->resolving=0;
    for(unsigned i=0;i<8;i++)e->fetch[i]=nil;
    // Both at once only as one picture holding the two (Apple's OpenGL, Firefox's canvas).
    BOOL both=d.stencilAttachment.texture&&d.depthAttachment.texture;
    if(both&&(d.stencilAttachment.texture!=d.depthAttachment.texture||
              d.stencilAttachment.level!=d.depthAttachment.level||d.stencilAttachment.slice!=d.depthAttachment.slice))return NO;
    for(unsigned i=0;i<8;i++){
        MTLRenderPassColorAttachmentDescriptor *a=d.colorAttachments[i];
        colors[i].sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        if(!a.texture)continue;
        TVTexture *into,*t=attachment(a,&colors[i],VK_RESOLVE_MODE_AVERAGE_BIT,&into);
        if(i>=limits.maxColorAttachments||!t||t->aspect!=VK_IMAGE_ASPECT_COLOR_BIT)return NO;
        if(!e->target)e->target=t;
        if(t->w!=e->target->w||t->h!=e->target->h||t->samples!=e->target->samples)return NO;
        // Refused only for the same picture twice: other slices and levels of one image are pictures of their own
        // (review 2027-01-01).
        for(unsigned j=0;j<i;j++)
            if(e->targets[j]==t->image&&e->attached[j]->level==t->level&&e->attached[j]->slice==t->slice)return NO;
        if(!trackSurface(c,t,a.storeAction!=MTLStoreActionDontCare))return NO;
        if(t->backing&&a.storeAction==MTLStoreActionDontCare){
            TVTexture *root=t;
            while(root->base)root=root->base;
            if(!c->discarded)c->discarded=[NSMutableSet set];
            [c->discarded addObject:root];
        }
#ifdef TVK_WATCH
        if(t->w>=1000&&t->h>=600){
            if(a.loadAction==MTLLoadActionClear)++c->screenClears;
            else if(a.loadAction==MTLLoadActionLoad)++c->screenLoads;
            else ++c->screenUndefined;
            if(a.storeAction==MTLStoreActionDontCare)++c->screenDiscards;
            else ++c->screenStores;
        }
#endif
        [(c->inlineData?:c->keep) addObject:t];name(c,t);
        if(a.resolveTexture){
            e->resolving|=1u<<i;
            if(into){
                if(!trackSurface(c,into,YES))return NO;
                [(c->inlineData?:c->keep) addObject:into];name(c,into);
            }
        }
        if(a.storeAction==MTLStoreActionUnknown)e->unresolved|=1u<<i;
        e->targets[i]=t->image;e->formats[i]=format(t->pixel);count=i+1;
        e->attached[i]=t;
        MTLClearColor v=a.clearColor;
        if(t->pixel==MTLPixelFormatA8Unorm){v.red=v.alpha;e->alphaMask|=1u<<i;}
        colors[i].clearValue.color=signedPixel(t->pixel)?
            (VkClearColorValue){.int32={v.red,v.green,v.blue,v.alpha}}:unsignedPixel(t->pixel)?
            (VkClearColorValue){.uint32={v.red,v.green,v.blue,v.alpha}}:
            (VkClearColorValue){.float32={v.red,v.green,v.blue,v.alpha}};
    }
    e->passCount=count;memcpy(e->passColors,colors,sizeof(colors));
    if(d.depthAttachment.texture){
        TVTexture *depthInto;
        if(d.depthAttachment.resolveTexture&&d.depthAttachment.depthResolveFilter!=MTLMultisampleDepthResolveFilterSample0)return NO;
        e->z=attachment(d.depthAttachment,&depth,VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,&depthInto);
        if(!e->z||!(e->z->aspect&VK_IMAGE_ASPECT_DEPTH_BIT))return NO;
        if(!e->target)e->target=e->z;
        if(e->z->w!=e->target->w||e->z->h!=e->target->h||e->z->samples!=e->target->samples)return NO;
        [(c->inlineData?:c->keep) addObject:e->z];name(c,e->z);
        if(d.depthAttachment.storeAction==MTLStoreActionUnknown)e->unresolved|=256;
        if(d.depthAttachment.resolveTexture)e->resolving|=256;
        if(depthInto){[(c->inlineData?:c->keep) addObject:depthInto];name(c,depthInto);}
        depth.clearValue.depthStencil.depth=d.depthAttachment.clearDepth;
        e->passDepth=depth;e->passKind|=1;
    }
    if(d.stencilAttachment.texture){
        TVTexture *stencilInto;
        if(d.stencilAttachment.resolveTexture&&d.stencilAttachment.stencilResolveFilter!=MTLMultisampleStencilResolveFilterSample0)return NO;
        e->z=attachment(d.stencilAttachment,&stencil,VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,&stencilInto);
        if(!e->z||!(e->z->aspect&VK_IMAGE_ASPECT_STENCIL_BIT))return NO;
        if(!e->target)e->target=e->z;
        if(e->z->w!=e->target->w||e->z->h!=e->target->h||e->z->samples!=e->target->samples)return NO;
        [(c->inlineData?:c->keep) addObject:e->z];name(c,e->z);
        if(d.stencilAttachment.storeAction==MTLStoreActionUnknown)e->unresolved|=512;
        if(d.stencilAttachment.resolveTexture)e->resolving|=512;
        if(stencilInto){[(c->inlineData?:c->keep) addObject:stencilInto];name(c,stencilInto);}
        stencil.clearValue.depthStencil.stencil=d.stencilAttachment.clearStencil&255;
        e->passStencil=stencil;
        e->passKind|=2;
    }
    if(!e->target)return NO;
    barrier(c->cb);
    NOTE(c," pass %ux%u colors %u z %d load %d",e->target->w,e->target->h,count,e->z!=nil,(int)d.colorAttachments[0].loadAction);
    vkCmdBeginRendering(c->cb,&(VkRenderingInfo){.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea={{0,0},{e->target->w,e->target->h}},.layerCount=1,.colorAttachmentCount=count,
        .pColorAttachments=colors,.pDepthAttachment=d.depthAttachment.texture?&depth:NULL,
        .pStencilAttachment=d.stencilAttachment.texture?&stencil:NULL});
    return YES;
}

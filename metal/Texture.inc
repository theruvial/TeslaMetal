// SPDX-License-Identifier: MIT
// Base indices are absolute in VkImage. Public indices stay relative to the view.
static uint32_t mipExtent(uint32_t n,unsigned level){
    return (n>>level)?n>>level:1;
}
static BOOL span(NSUInteger first,NSUInteger count,NSUInteger total){
    return count&&first<total&&count<=total-first;
}
static BOOL writablePixel(MTLPixelFormat pixel){
    switch(pixel){
    case MTLPixelFormatBGRA8Unorm:case MTLPixelFormatRGBA8Unorm:
    case MTLPixelFormatR8Unorm:case MTLPixelFormatRG8Unorm:
    case MTLPixelFormatRGBA16Float:case MTLPixelFormatR16Float:case MTLPixelFormatR32Float:
    case MTLPixelFormatRG16Float:case MTLPixelFormatRG32Float:case MTLPixelFormatRGBA32Float:return YES; // MPS box and tent
    default:return NO;
    }
}
static BOOL imageInfo(MTLTextureDescriptor *d,VkImageCreateInfo *ci){
    VkFormat f=format(d.pixelFormat);
    BOOL line=d.textureType==MTLTextureType1D||d.textureType==MTLTextureType1DArray;
    BOOL cube=d.textureType==MTLTextureTypeCube,array=d.textureType==MTLTextureType2DArray||d.textureType==MTLTextureType1DArray;
    unsigned side=blockSide(d.pixelFormat);
    // Four samples: a private 2D picture that is only drawn to and resolved. Whole numbers cannot be averaged.
    BOOL multi=d.textureType==MTLTextureType2DMultisample;
    // 3D: colour cubes and the like. Sampled, copied, mipmapped and drawn into slice by slice (WebGL 2); not
    // written by shaders yet.
    BOOL volume=d.textureType==MTLTextureType3D;
    if(volume&&(side!=1||!d.depth||d.depth>2048||d.width>2048||d.height>2048||
                (d.usage&MTLTextureUsageShaderWrite)))return NO;
    if(multi?(d.sampleCount!=4||d.mipmapLevelCount!=1||d.storageMode!=MTLStorageModePrivate||
              (d.usage&MTLTextureUsageShaderWrite)||side!=1||signedPixel(d.pixelFormat)||unsignedPixel(d.pixelFormat))
            :d.sampleCount!=1)return NO;
    if(!f||(!cube&&!array&&!line&&!multi&&!volume&&d.textureType!=MTLTextureType2D)||!d.arrayLength||(line&&d.height!=1)||
       d.arrayLength>limits.maxImageArrayLayers||(!array&&d.arrayLength!=1)||
       (cube&&(d.width!=d.height||d.width>limits.maxImageDimensionCube))||
       (!volume&&d.depth!=1)||!d.width||!d.height||d.width>8192||d.height>8192||
       !d.mipmapLevelCount||d.mipmapLevelCount>14||
       !((d.width|d.height|d.depth)>>(d.mipmapLevelCount-1))||
       (d.usage&~(MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite|MTLTextureUsageRenderTarget|MTLTextureUsagePixelFormatView))||
       d.storageMode==MTLStorageModeMemoryless)return NO;
    if(readOnlyPixel(d.pixelFormat)&&((side!=1&&line)||(d.usage&(MTLTextureUsageShaderWrite|MTLTextureUsageRenderTarget))))return NO;
    BOOL depth=f==VK_FORMAT_D16_UNORM||f==VK_FORMAT_D32_SFLOAT||f==VK_FORMAT_D24_UNORM_S8_UINT||f==VK_FORMAT_D32_SFLOAT_S8_UINT;
    unsigned layers=cube?6:d.arrayLength;
    // Reject impossible allocations before the ICD computes padded layer strides.
    if(tvBlocks(d.width,side)*tvBlocks(d.height,side)*d.depth*layers*(depth?4:texelBytes(d.pixelFormat))>32u*1024*1024||(volume&&depth))return NO;
    *ci=(VkImageCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=volume?VK_IMAGE_TYPE_3D:line?VK_IMAGE_TYPE_1D:VK_IMAGE_TYPE_2D,
        .flags=(cube?VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT:0)|(volume?VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT:0)|(depth?0:VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT),
        .format=f,.extent={d.width,d.height,d.depth},.mipLevels=d.mipmapLevelCount,.arrayLayers=layers,.samples=d.sampleCount,
        .usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
        (depth?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:readOnlyPixel(d.pixelFormat)?0:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)};
    if(!multi&&(!d.usage||(d.usage&MTLTextureUsageShaderWrite))&&writablePixel(d.pixelFormat))ci->usage|=VK_IMAGE_USAGE_STORAGE_BIT;
    return YES;
}
static BOOL createView(TVTexture *t,BOOL attachment){
    VkImageViewType type=t->kind==MTLTextureTypeCube?VK_IMAGE_VIEW_TYPE_CUBE:
        t->kind==MTLTextureType1D?VK_IMAGE_VIEW_TYPE_1D:t->kind==MTLTextureType1DArray?VK_IMAGE_VIEW_TYPE_1D_ARRAY:
        t->kind==MTLTextureType2DArray?VK_IMAGE_VIEW_TYPE_2D_ARRAY:
        t->kind==MTLTextureType3D?VK_IMAGE_VIEW_TYPE_3D:VK_IMAGE_VIEW_TYPE_2D;
    VkImageViewCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=t->image,
        .viewType=type,.format=format(t->pixel),
        .subresourceRange={t->aspect,t->level,t->levels,t->slice,t->slices}};
    // Vulkan lets a shader read one part of a combined picture. Metal's depth_stencil format reads its depth.
    if(!attachment&&(t->aspect&(t->aspect-1)))ci.subresourceRange.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
    if(!attachment&&t->pixel==MTLPixelFormatA8Unorm)
        ci.components=(VkComponentMapping){VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_ZERO,
            VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_R};
    if(!attachment&&t->swizzled){
        // Metal numbers zero, one, red.. from 0; Vulkan the same from 1. A channel picked from the
        // picture goes through whatever the format already moved (alpha-only pictures).
        VkComponentMapping in=ci.components;
        VkComponentSwizzle held[4]={in.r?in.r:VK_COMPONENT_SWIZZLE_R,in.g?in.g:VK_COMPONENT_SWIZZLE_G,
            in.b?in.b:VK_COMPONENT_SWIZZLE_B,in.a?in.a:VK_COMPONENT_SWIZZLE_A},out[4];
        uint8_t want[4]={t->map.red,t->map.green,t->map.blue,t->map.alpha};
        for(unsigned i=0;i<4;i++)
            out[i]=want[i]>=MTLTextureSwizzleRed?held[want[i]-MTLTextureSwizzleRed]:(VkComponentSwizzle)(want[i]+1);
        ci.components=(VkComponentMapping){out[0],out[1],out[2],out[3]};
    }
    return !vkCreateImageView(gpu,&ci,NULL,&t->view);
}
static TVTexture *lend(TVTexture *b);
static TVTexture *standInView(TVTexture *b,MTLPixelFormat pixel,MTLTextureType kind);
static TVTexture *subview(TVTexture *b,MTLPixelFormat pixel,MTLTextureType kind,NSRange m,NSRange a,BOOL attachment){
    // A view of a stand-in is another stand-in: there is nothing of its own to look into.
    if([b isKindOfClass:[TVTexture class]]&&b->standIn){TVTexture *t=lend(b);t->pixel=pixel;t->kind=kind;return t;}
    if(![b isKindOfClass:[TVTexture class]]||!span(m.location,m.length,b->levels)||
       !span(a.location,a.length,b->slices)||!format(pixel)||texelBytes(pixel)!=b->texel||blockSide(pixel)!=blockSide(b->pixel)||
       (pixel==MTLPixelFormatStencil8)!=(b->pixel==MTLPixelFormatStencil8)||
       (pixel==MTLPixelFormatDepth32Float)!=(b->pixel==MTLPixelFormatDepth32Float)||
       (pixel==MTLPixelFormatDepth16Unorm)!=(b->pixel==MTLPixelFormatDepth16Unorm)||
       (pixel==MTLPixelFormatRGB9E5Float)!=(b->pixel==MTLPixelFormatRGB9E5Float))return nil;
    if(kind==MTLTextureType3D||b->kind==MTLTextureType3D){
        if(b->kind!=kind||a.length!=1||attachment)return nil;
    }else if(kind==MTLTextureTypeCube){
        if(b->kind!=MTLTextureTypeCube||a.length!=6)return nil;
    }else if(kind==MTLTextureType1D||kind==MTLTextureType1DArray||b->kind==MTLTextureType1D||b->kind==MTLTextureType1DArray){
        // A line stays a line: Vulkan gives no 2D view of a 1D image.
        if((b->kind!=MTLTextureType1D&&b->kind!=MTLTextureType1DArray)||(kind!=MTLTextureType1D&&kind!=MTLTextureType1DArray)||
           (kind==MTLTextureType1D&&a.length!=1))return nil;
    }else if(b->samples>1){
        if(!(kind==MTLTextureType2DMultisample||(attachment&&kind==MTLTextureType2D))||a.length!=1)return nil;
    }else if(kind!=MTLTextureType2DArray&&(kind!=MTLTextureType2D||a.length!=1))return nil;
    if(attachment&&b->levels==1&&b->kind==MTLTextureType2D&&pixel!=MTLPixelFormatA8Unorm)return b;
    TVTexture *t=lend(b);
    t->isView=YES;t->view=VK_NULL_HANDLE;t->kind=kind;t->pixel=pixel;
    t->level+=m.location;t->levels=m.length;t->slice+=a.location;t->slices=a.length;
    t->w=mipExtent(b->w,m.location);t->h=mipExtent(b->h,m.location);t->deep=mipExtent(deepOf(b),m.location);
    return createView(t,attachment)?t:nil;
}
// One slice of a 3D texture as a 2D picture to draw into. The driver lays slices out one after another, so the
// slice goes where Vulkan puts the layer.
static TVTexture *sliceView(TVTexture *b,NSUInteger l,NSUInteger z){
    if(l>=b->levels||z>=mipExtent(deepOf(b),l))return nil;
    TVTexture *t=lend(b);
    t->isView=YES;t->view=VK_NULL_HANDLE;t->kind=MTLTextureType2D;t->level+=l;t->levels=1;t->slice=(uint32_t)z;t->slices=1;
    t->w=mipExtent(b->w,l);t->h=mipExtent(b->h,l);t->deep=1;
    return createView(t,YES)?t:nil;
}
static BOOL region(TVTexture *t,MTLOrigin o,MTLSize s,NSUInteger l,NSUInteger a){
    if(![t isKindOfClass:[TVTexture class]]||t->samples>1||l>=t->levels||a>=t->slices)return NO;
    uint32_t w=mipExtent(t->w,l),h=mipExtent(t->h,l),z=mipExtent(deepOf(t),l);
    unsigned side=blockSide(t->pixel);
    return o.z<z&&s.depth&&s.depth<=z-o.z&&s.width&&s.height&&o.x<w&&o.y<h&&s.width<=w-o.x&&s.height<=h-o.y&&
        tvBlockSpan(o.x,s.width,w,side)&&tvBlockSpan(o.y,s.height,h,side);
}
static VkImageSubresourceLayers plane(TVTexture *t,unsigned l,unsigned a){
    return (VkImageSubresourceLayers){t->aspect,t->level+l,t->slice+a,1};
}

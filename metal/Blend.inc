// SPDX-License-Identifier: MIT
// Keep attachment indices intact, including unused slots.
// A8 fragment output is rotated to R by the translator. Apply Metal alpha math there.
static VkBlendFactor alphaInRed(VkBlendFactor f){
    switch(f){
    case VK_BLEND_FACTOR_SRC_ALPHA:return VK_BLEND_FACTOR_SRC_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case VK_BLEND_FACTOR_DST_ALPHA:return VK_BLEND_FACTOR_DST_COLOR;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case VK_BLEND_FACTOR_CONSTANT_COLOR:return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE:return VK_BLEND_FACTOR_ONE;
    default:return f;
    }
}
static BOOL colorStates(TVRenderState *p,MTLRenderPipelineDescriptor *d,VkPipelineColorBlendAttachmentState *states){
    for(unsigned i=0;i<8;i++){
        MTLRenderPipelineColorAttachmentDescriptor *a=d.colorAttachments[i];
        if(!a.pixelFormat)continue;
        VkFormat fmt=format(a.pixelFormat);
        if(a.blendingEnabled&&(fmt==VK_FORMAT_R16_UNORM||fmt==VK_FORMAT_R16G16_UNORM||
            fmt==VK_FORMAT_R16G16B16A16_UNORM||fmt==VK_FORMAT_R8_SNORM||fmt==VK_FORMAT_R8G8_SNORM||
            fmt==VK_FORMAT_R8G8B8A8_SNORM||fmt==VK_FORMAT_R16_SNORM||fmt==VK_FORMAT_R16G16_SNORM||
            fmt==VK_FORMAT_R16G16B16A16_SNORM))return NO;
        if(!fmt||fmt==VK_FORMAT_D24_UNORM_S8_UINT||fmt==VK_FORMAT_D32_SFLOAT||fmt==VK_FORMAT_D16_UNORM||i>=limits.maxColorAttachments||
           a.rgbBlendOperation>MTLBlendOperationMax||a.alphaBlendOperation>MTLBlendOperationMax||
           (a.writeMask&~MTLColorWriteMaskAll))return NO;
        VkPipelineColorBlendAttachmentState blend={.blendEnable=a.blendingEnabled,
            .srcColorBlendFactor=factor(a.sourceRGBBlendFactor),.dstColorBlendFactor=factor(a.destinationRGBBlendFactor),
            .srcAlphaBlendFactor=factor(a.sourceAlphaBlendFactor),.dstAlphaBlendFactor=factor(a.destinationAlphaBlendFactor),
            .colorBlendOp=(VkBlendOp)a.rgbBlendOperation,.alphaBlendOp=(VkBlendOp)a.alphaBlendOperation,
            .colorWriteMask=((a.writeMask&8)>>3)|((a.writeMask&4)>>1)|((a.writeMask&2)<<1)|((a.writeMask&1)<<3)};
        if(blend.srcColorBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||blend.dstColorBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||
           blend.srcAlphaBlendFactor==VK_BLEND_FACTOR_MAX_ENUM||blend.dstAlphaBlendFactor==VK_BLEND_FACTOR_MAX_ENUM)
            return NO;
        if(a.pixelFormat==MTLPixelFormatA8Unorm){
            p->alphaMask|=1u<<i;
            blend.colorWriteMask=(a.writeMask&MTLColorWriteMaskAlpha)?VK_COLOR_COMPONENT_R_BIT:0;
            blend.colorBlendOp=blend.alphaBlendOp;
            blend.srcColorBlendFactor=alphaInRed(blend.srcAlphaBlendFactor);
            blend.dstColorBlendFactor=alphaInRed(blend.dstAlphaBlendFactor);
        }
        p->colors[i]=fmt;p->colorCount=i+1;states[i]=blend;
    }
    return YES;
}

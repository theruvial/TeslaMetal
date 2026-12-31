// SPDX-License-Identifier: MIT
// A stencil-only pass uses the low byte of D24/S8. Depth stays disabled.
- (void)setStencilStoreAction:(MTLStoreAction)a{
    VALIDATE((unresolved&512)&&a<=(resolving&512?MTLStoreActionStoreAndMultisampleResolve:MTLStoreActionStore));
    unresolved&=~512u;
}
- (void)setStencilReferenceValue:(uint32_t)v{
    VALIDATE(YES);
    vkCmdSetStencilReference(cmd->cb,VK_STENCIL_FACE_FRONT_AND_BACK,v);
}
- (void)setStencilFrontReferenceValue:(uint32_t)front backReferenceValue:(uint32_t)back{
    VALIDATE(YES);
    vkCmdSetStencilReference(cmd->cb,VK_STENCIL_FACE_FRONT_BIT,front);
    vkCmdSetStencilReference(cmd->cb,VK_STENCIL_FACE_BACK_BIT,back);
}
- (void)setDepthStencilState:(id<MTLDepthStencilState>)state{
    TVDepth *d=(TVDepth *)state;
    VALIDATE(!d||[d isKindOfClass:[TVDepth class]]);
    BOOL test=d&&(d->write||d->compare!=VK_COMPARE_OP_ALWAYS);
    VALIDATE(!test||(z&&(z->aspect&VK_IMAGE_ASPECT_DEPTH_BIT)));
    VALIDATE(!d||!d->stencil||(z&&(z->aspect&VK_IMAGE_ASPECT_STENCIL_BIT)));
    vkCmdSetDepthTestEnable(cmd->cb,test);
    vkCmdSetDepthWriteEnable(cmd->cb,d&&d->write);
    vkCmdSetDepthCompareOp(cmd->cb,d?d->compare:VK_COMPARE_OP_ALWAYS);
    vkCmdSetStencilTestEnable(cmd->cb,d&&d->stencil);
    if(d&&d->stencil)for(unsigned i=0;i<2;i++){
        VkStencilFaceFlags side=i?VK_STENCIL_FACE_BACK_BIT:VK_STENCIL_FACE_FRONT_BIT;
        VkStencilOpState s=d->faces[i];
        vkCmdSetStencilOp(cmd->cb,side,s.failOp,s.passOp,s.depthFailOp,s.compareOp);
        vkCmdSetStencilCompareMask(cmd->cb,side,s.compareMask);
        vkCmdSetStencilWriteMask(cmd->cb,side,s.writeMask);
    }
}

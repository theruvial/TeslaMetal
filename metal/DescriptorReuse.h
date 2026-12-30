// SPDX-License-Identifier: MIT
// One encoder-local immutable descriptor snapshot. Only separate image
// and sampler arrays qualify. Buffer offsets can change on every draw.
#pragma once
#include <string.h>
typedef struct {
    VkPipelineLayout layout;
    VkDescriptorSet sets[2];
    VkDescriptorImageInfo images[15], samplers[16];
} TVDescriptorSnapshot;

static inline int tvSameDescriptors(const TVDescriptorSnapshot *old, VkPipelineLayout layout,
                                    const VkDescriptorImageInfo *images, const VkDescriptorImageInfo *samplers) {
    if (!layout || layout != old->layout) return 0;
    for (unsigned i=0;i<15;i++)
        if (images[i].imageView != old->images[i].imageView ||
            images[i].imageLayout != old->images[i].imageLayout) return 0;
    for (unsigned i=0;i<16;i++)
        if (samplers[i].sampler != old->samplers[i].sampler) return 0;
    return 1;
}

static inline void tvRememberDescriptors(TVDescriptorSnapshot *old, VkPipelineLayout layout,
                                          const VkDescriptorImageInfo *images, const VkDescriptorImageInfo *samplers) {
    old->layout=layout;
    memcpy(old->images,images,sizeof old->images);
    memcpy(old->samplers,samplers,sizeof old->samplers);
}

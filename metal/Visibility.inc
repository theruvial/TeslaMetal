// SPDX-License-Identifier: MIT
// Visibility (occlusion) results (2026-12-31): how many samples passed, one 8-byte result per offset in the pass's
// buffer. Each is a Vulkan query inside the pass; the results are copied into the buffer when the pass ends.
// Included inside @implementation TVRender.
- (void)stopCounting{
    if(!counting)return;
    TVQueries *p=pools.lastObject;
    vkCmdEndQuery(cmd->cb,p->pool,(uint32_t)((offsets.length/8-1)%TVPoolQueries));
    counting=NO;
}
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)m offset:(NSUInteger)o{
    VALIDATE(m<=MTLVisibilityResultModeCounting);
    [self stopCounting];
    if(m==MTLVisibilityResultModeDisabled)return;
    // Boolean asks only for zero or not, which a count also answers.
    VALIDATE(results&&!(o&7)&&results->size>=8&&o<=results->size-8);
    const uint64_t at=o;
    const uint64_t *used=(const uint64_t *)offsets.bytes;
    for(NSUInteger i=0;i<offsets.length/8;i++)VALIDATE(used[i]!=at); // Metal allows each offset once per pass
    if(!offsets)offsets=[NSMutableData data];
    const uint32_t i=(uint32_t)(offsets.length/8);
    if(!(i%TVPoolQueries)){
        TVQueries *p=[TVQueries new];
        // A new pool starts zeroed in this driver, and no query is used twice, so none needs a reset.
        VALIDATE(!vkCreateQueryPool(gpu,&(VkQueryPoolCreateInfo){.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType=VK_QUERY_TYPE_OCCLUSION,.queryCount=TVPoolQueries},NULL,&p->pool));
        if(!pools)pools=[NSMutableArray array];
        // A borrowed command (unretained references) has no keep list; its own objects go in inlineData, as in
        // Pass.inc. Otherwise the pool died with the encoder, before the recorded queries ran (review 2027-01-01).
        [pools addObject:p];[(cmd->inlineData?:cmd->keep) addObject:p];
    }
    [offsets appendBytes:&at length:8];
    vkCmdBeginQuery(cmd->cb,((TVQueries *)pools.lastObject)->pool,i%TVPoolQueries,0);
    counting=YES;
}
// After the pass: copies are not allowed inside it.
- (void)storeResults{
    const uint64_t *at=(const uint64_t *)offsets.bytes;
    if(!offsets.length)return;
    barrier(cmd->cb);
    for(uint32_t i=0;i<offsets.length/8;i++)
        vkCmdCopyQueryPoolResults(cmd->cb,((TVQueries *)pools[i/TVPoolQueries])->pool,i%TVPoolQueries,1,results->buf,
            results->shift+at[i],8,VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT);
    barrier(cmd->cb);
}

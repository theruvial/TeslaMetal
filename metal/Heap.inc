// SPDX-License-Identifier: MIT
// Automatic heaps share a budget, never a Vulkan binding. An aliasable
// allocation can still be referenced by a recorded draw or a texture view.
@interface TVHeap:TVObject<MTLHeap>{
@public NSUInteger capacity,used; MTLStorageMode mode; MTLPurgeableState purge;
}
@end
static MTLPurgeableState changePurge(MTLPurgeableState *state,MTLPurgeableState next){
    MTLPurgeableState old=*state?:MTLPurgeableStateNonVolatile;
    // Volatile storage may survive indefinitely. Empty promises no contents.
    if(next>=MTLPurgeableStateNonVolatile&&next<=MTLPurgeableStateEmpty)*state=next;
    return old;
}
@interface TVResource:TVObject{
@public TVHeap *budget; NSUInteger charge; BOOL releasedBudget; MTLPurgeableState purge;
}
@end
@implementation TVResource
- (id<MTLHeap>)heap{return budget;}
- (NSUInteger)heapOffset{return 0;}
- (NSUInteger)allocatedSize{return charge;}
- (BOOL)isAliasable{@synchronized(self){return releasedBudget;}}
- (void)makeAliasable{
    if(!budget){problem(@"only automatic heap resources can alias");return;}
    @synchronized(self){
        if(!releasedBudget){
            @synchronized(budget){budget->used-=charge;}
            releasedBudget=YES;
        }
    }
}
- (void)dealloc{if(budget&&!releasedBudget)@synchronized(budget){budget->used-=charge;}}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)s{
    @synchronized(self){return changePurge(&purge,s);}
}
@end

// SPDX-License-Identifier: MIT
// Automatic heaps share a budget, never a Vulkan binding. An aliasable
// allocation can still be referenced by a recorded draw or a texture view.
@class TVBuffer;
#ifdef TVK_CHECK
#define MTLHeapTypePlacement 1
#endif
@interface TVHeap:TVObject<MTLHeap>{
@public TVBuffer *arena; BOOL placement; NSUInteger capacity,used; MTLStorageMode mode; MTLPurgeableState purge;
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
    _Atomic int busy; // committed command buffers that use it and are not done yet
}
- (TVResource *)shared; // the resource that holds the storage: views and borrowed images share one
@end
#ifdef TVK_WATCH
static BOOL watchAnswer(TVResource *r,const char *what); // in TVKMetal.m, after the classes it describes
#else
#define watchAnswer(r,what) ((r)->busy==0)
#endif
@implementation TVResource
- (TVResource *)shared{return self;}
// Asked by macOS's drawing program. A constant NO reads as "never finished" (2026-12-29).
- (BOOL)isComplete{return watchAnswer(self.shared,"complete");}
- (BOOL)isWriteComplete{return watchAnswer(self.shared,"write");} // reads count too: later than needed, never too early
- (void)waitUntilComplete{
    TVResource *r=self.shared;
#ifdef TVK_WATCH
    watchAnswer(r,"wait");
    if(watchOld)return; // what the old answer did
#endif
    [gate lock];
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:20];
    while(r->busy&&callbackThread!=[NSThread currentThread]){
        if(![gate waitUntilDate:deadline]){
            [gate unlock];
            problem(@"resource timeout");
            return;
        }
    }
    [gate unlock];
}
- (id<MTLHeap>)heap{return budget;}
- (NSUInteger)heapOffset{return 0;}
- (NSUInteger)allocatedSize{return charge;}
- (BOOL)isAliasable{@synchronized(self){return releasedBudget;}}
- (void)makeAliasable{
    if(!budget||budget->placement){problem(@"only automatic heap resources can alias");return;}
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

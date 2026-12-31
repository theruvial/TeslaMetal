// SPDX-License-Identifier: MIT
// Whole-screen shared pictures that only the chip reads (2026-12-30). WindowServer draws each desktop picture in
// four commands, and each one copied 4 MB back to the IOSurface: 9 pictures a second. With TVK_LAZY_STORE=1 a picture
// that the screen driver never shows stays on the chip, and is copied back once nothing has been drawn for a while.
// TVKAccel lists the shown ones in its registry property TVKShown. No list: every picture is stored at once, as before.
// `owed`, `owedList` and `lastDrawn` belong to the submissions queue.
#ifdef TVK_CHECK // the PC check has no IOKit
typedef unsigned io_service_t;
enum{kIOMasterPortDefault=0};
extern const void *IOServiceMatching(const char *);
extern io_service_t IOServiceGetMatchingService(unsigned,const void *);
extern const void *IORegistryEntryCreateCFProperty(io_service_t,const void *,const void *,unsigned);
extern int IOObjectRelease(io_service_t);
extern id CFBridgingRelease(const void *);
#ifndef CFSTR
#define CFSTR(text) ((const void *)text)
#endif
#else
#import <IOKit/IOKitLib.h>
#endif
#include "Show.h"
static NSMutableArray *owedList;
static double lastDrawn;
// Copying a shown picture back costs about 4 MB of page work. With a pause of 0.1 s the menu bar's Wi-Fi animation (5
// pictures a second) paid it for every picture: 38% of a processor core on a still desktop (2026-12-30). A blinking text
// cursor redraws about twice a second, so the pause is longer than that.
#define QUIET 1.0
static BOOL lazyStores(void){
    static int on=-1;
    if(on<0){const char *v=getenv("TVK_LAZY_STORE");on=v&&!strcmp(v,"1");}
    return on;
}
// -1 is unknown. Never use missing registry data as authority to publish.
static int shownPicture(uint32_t number,BOOL again){
    static NSData *list;
    static double asked;
    double now=CACurrentMediaTime();
    if(again||now-asked>.5){
        asked=now;list=nil;
        io_service_t node=IOServiceGetMatchingService(kIOMasterPortDefault,IOServiceMatching("TVKAccel"));
        if(node){
            id value=CFBridgingRelease(IORegistryEntryCreateCFProperty(node,CFSTR("TVKShown"),NULL,0));
            if([value isKindOfClass:[NSData class]])list=value;
            IOObjectRelease(node);
        }
    }
    if(list.length<4||list.length%4)return -1;
    const uint32_t *shown=list.bytes;
    for(NSUInteger i=0;i<list.length/4;i++)if(shown[i]==number)return YES;
    return NO;
}

static uint64_t nextGeneration; // submissions is serial, including fence retirement
static BOOL tell(TVTexture *t,uint32_t action,uint64_t generation){
    return showImage&&!showImage(gpu,action,IOSurfaceGetID((__bridge IOSurfaceRef)t->backing),
                                  0,generation,NULL,NULL,0);
}
static void releaseHost(TVTexture *t){
    if(t->showHost)releaseImport((__bridge const void *)t,NO);
    t->showHost=NULL;t->showBase=NULL;t->showStride=0;
}
static BOOL forget(TVTexture *t,uint32_t action){
    if(t->generation&&!tell(t,action,t->generation))return NO;
    releaseHost(t);
    t->generation=0;t->owed=NO;
    [owedList removeObjectIdenticalTo:t];
    return YES;
}
static BOOL settle(TVTexture *t){
    // An external writer supersedes the entire old generation. Do not replace it
    // on a quiet timer. Uncoordinated partial external writes are unsupported.
    IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
    if(tvShowMustStore(t->owed,t->seeded,t->seed,IOSurfaceGetSeed(s))){
        NSArray *one=@[t];
        TVCommand *c=[TVCommand new];
        if(!c)return NO;
        appendStores(c,c->cb,one);
        [c commit];
        finishStores(c,one);
        if(c.error){
            problem(@"late surface store failed");
            forget(t,TVK_SHOW_ABORT);
            return NO;
        }
    }
    return forget(t,TVK_SHOW_READY);
}
static void settleQuiet(void){
    if(!owedList.count)return;
    double left=lastDrawn+QUIET-CACurrentMediaTime();
    if(left>0){
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)((left+.005)*1e9)),submissions,^{settleQuiet();});
        return;
    }
#ifdef TVK_PRESSURE
    inFlightWorker++;
#endif
    @autoreleasepool{for(TVTexture *t in [owedList copy])if(!settle(t))problem(@"late surface still pending");}
#ifdef TVK_PRESSURE
    inFlightWorker--;
#endif
}
static BOOL settleOthers(NSArray *used,BOOL all){
    if(!owedList.count)return YES;
    for(TVTexture *o in [owedList copy])for(TVTexture *t in used){
        IOSurfaceRef s=(__bridge IOSurfaceRef)o->backing;
        if(IOSurfaceGetID(s)!=IOSurfaceGetID((__bridge IOSurfaceRef)t->backing))continue;
        if(tvShowNeedsBarrier(all,o==t,o->seeded,o->seed,IOSurfaceGetSeed(s))&&!settle(o))return NO;
        break;
    }
    return YES;
}
// CPU reads, CPU writes and aliases must all settle the actual owner first.
static BOOL settleAllPictures(void){
    for(TVTexture *o in [owedList copy])if(!settle(o))return NO;
    return YES;
}
static BOOL settleNow(TVTexture *t,void *ptr,NSUInteger row,MTLRegion r,BOOL upload){
    if(!lazyStores())return surfacePixels(t,ptr,row,r,upload);
    __block BOOL ok=NO;
    dispatch_sync(submissions,^{
#ifdef TVK_PRESSURE
        inFlightWorker++;
#endif
        ok=settleOthers(@[t],YES)&&surfacePixels(t,ptr,row,r,upload);
#ifdef TVK_PRESSURE
        inFlightWorker--;
#endif
    });
    return ok;
}
static BOOL holdPicture(TVTexture *t){
    if(t->owed||t->generation)return YES;
    if(!owedList)owedList=[NSMutableArray array];
    while(owedList.count>=8)if(!settle(owedList.firstObject))return NO;
    [owedList addObject:t];
    if(owedList.count==1)dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)((QUIET+.005)*1e9)),submissions,^{settleQuiet();});
    return YES;
}
static BOOL eligible(TVTexture *t,IOSurfaceRef s){
    return showImage&&!t->scale&&!t->plane&&t->w==1280&&t->h==800&&
        (t->pixel==MTLPixelFormatBGRA8Unorm||t->pixel==MTLPixelFormatBGRA8Unorm_sRGB)&&
        !IOSurfaceGetPlaneCount(s)&&IOSurfaceGetPixelFormat(s)==0x42475241u&& // BGRA
        IOSurfaceGetWidth(s)==1280&&IOSurfaceGetHeight(s)==800;
}
// Keep the same busy import across chained writes. No writable host pointer
// crosses the new ABI. The kernel can materialize a pending frame on fallback.
static BOOL pinLocked(TVTexture *t,IOSurfaceRef s){
    const char *mode=getenv("TVK_SHOW_LATE"),*off=getenv("TVK_NO_SURFACE_IMPORT");
    if(!mode||strcmp(mode,"1")||(off&&!strcmp(off,"1")))return NO;
    size_t stride=IOSurfaceGetBytesPerRow(s);
    void *base=IOSurfaceGetBaseAddress(s);
    if(stride!=5120&&stride!=8192)return NO;
    size_t bytes=tvImportSize((uintptr_t)base,stride,800,4,IOSurfaceGetAllocSize(s));
    if(!bytes)return NO;
    if(t->showHost)return t->showBase==base&&t->showStride==stride;
    t->showHost=importHost((__bridge const void *)t,base,bytes,NO);
    if(!t->showHost)return NO;
    t->showBase=base;t->showStride=(uint32_t)stride;
    return YES;
}
static BOOL pinPicture(TVTexture *t,IOSurfaceRef s){
    if(IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL))return NO;
    BOOL pinned=t->seed==IOSurfaceGetSeed(s)&&pinLocked(t,s);
    return !IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL)&&pinned;
}
static NSArray *storesNow(TVCommand *command,NSArray *writes){
    if(!writes.count||command->presents.count||!lazyStores())return writes;
    lastDrawn=CACurrentMediaTime();
    NSMutableArray *now=[NSMutableArray array];
    for(TVTexture *t in writes){
        IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
        BOOL big=!t->scale&&(size_t)t->w*t->h*t->texel>=(1u<<19);
        if(big&&t->written<9)t->written++;
        int shown=big&&t->written>=8?shownPicture(IOSurfaceGetID(s),t->written==8):-1;
        // Single-output only. Multi-plane, event and uncertain layouts stay eager.
        if(shown==1&&writes.count==1&&eligible(t,s)&&nextGeneration!=UINT64_MAX&&
           !showImage(gpu,TVK_SHOW_QUERY,0,0,0,NULL,NULL,0)&&holdPicture(t)){
            uint64_t generation=++nextGeneration;
            if(tell(t,TVK_SHOW_DROP,generation)){
                t->generation=generation;
                t->showPending=YES;
                t->seed=IOSurfaceGetSeed(s);
                if(pinPicture(t,s)){
                    t->owed=YES;t->seeded=YES;
                    continue;
                }
                releaseHost(t);
                t->owed=NO;
                [now addObject:t];
                continue;
            }
            if(!t->generation&&!t->owed)[owedList removeObjectIdenticalTo:t];
        }
        if(t->generation&&!settle(t)){[command fail:@"cannot revoke shown surface"];break;}
        if(!shown&&holdPicture(t)){
            t->seed=IOSurfaceGetSeed(s);t->seeded=YES;t->owed=YES;
        }else{
            if(t->owed){t->owed=NO;[owedList removeObjectIdenticalTo:t];}
            [now addObject:t];
        }
    }
    return now;
}
// Called on submissions after the producer fence, before schedule callbacks,
// the store gate and command completion. Rejection requires an immediate store.
static void publishShown(TVCommand *c,NSArray *writes){
    for(TVTexture *t in writes)if(t->showPending){
        t->showPending=NO;
        IOSurfaceRef s=(__bridge IOSurfaceRef)t->backing;
        if(c.error){
            if(!forget(t,TVK_SHOW_ABORT))problem(@"cannot abort shown surface");
        }else if(!t->seeded||t->seed!=IOSurfaceGetSeed(s)||
                 showImage(gpu,TVK_SHOW_PUBLISH,IOSurfaceGetID(s),t->seed,
                           t->generation,t->image,t->showHost,t->showStride)){
            if(!settle(t))[c fail:@"shown surface fallback failed"];
        }
    }
}

// Only built with -DTVK_WATCH: every five seconds, where the time of the public
// command buffers went and what graphics memory is alive. For WindowServer, which
// we cannot give an environment variable or a debugger (2026-12-29).
#ifdef TVK_WATCH
#include <malloc/malloc.h>
#include <sys/stat.h>
// Bytes in use in this process. Slow with millions of blocks: watch builds only.
static size_t watchHeap(void){malloc_statistics_t st;malloc_zone_statistics(NULL,&st);return st.size_in_use;}
// 2026-12-29: about 1 GB appeared beside the first shader compiles, at a steady rate. Sample bytes and blocks for
// the first minute, so the start, the end and the average block size show whether it belongs to a compile.
static _Atomic unsigned watchCompiling;
// Correlate starts, transitions and all exits even when two compiles overlap.
// Heap counters cover the process. A transition names the work about to start.
static _Atomic unsigned watchNext;
static __thread unsigned watchID;
static void watchPhase(const char *phase,unsigned stage){
    malloc_statistics_t st;
    malloc_zone_statistics(NULL,&st);
    NSLog(@"TVKMetal job %u %s stage %u heap %zu bytes %zu blocks",watchID,phase,stage,st.size_in_use,(size_t)st.blocks_in_use);
}
static void watchCompiled(unsigned *previous){
    watchPhase("exit",0);
    watchID=*previous;
    watchCompiling--;
}
static void watchSampler(void){
    static dispatch_once_t once;
    dispatch_once(&once,^{
        [NSThread detachNewThreadWithBlock:^{
            malloc_statistics_t was,st;malloc_zone_statistics(NULL,&was);
            for(unsigned i=0;i<240;i++)@autoreleasepool{
                usleep(250000);
                malloc_zone_statistics(NULL,&st);
                long bytes=(long)st.size_in_use-(long)was.size_in_use,blocks=(long)st.blocks_in_use-(long)was.blocks_in_use;
                if(labs(bytes)>=(1<<20)||i%20==19)NSLog(@"TVKMetal heap sample: %zu KiB, %+ld KiB in %+ld blocks, %u pipelines being made",
                    st.size_in_use>>10,bytes>>10,blocks,watchCompiling);
                was=st;
            }
        }];
    });
}
// While /Library/GPUBundles/tvk/answer-no exists the layer gives the old constant answer and only counts what the true
// one would be. Removing the file switches a running WindowServer over: one variable, no new login (2026-12-29).
static BOOL watchOld;
static NSCountedSet *watchAsked;
static void watchMode(void){
    struct stat st;BOOL old=!lstat("/Library/GPUBundles/tvk/answer-no",&st);
    if(old!=watchOld){watchOld=old;NSLog(@"TVKMetal answers about finished pictures: %s",old?"old, always NO":"true");}
}
// A fix can be tried without a new login: a library that appears as patch-N.dylib beside the layer is opened once,
// and its constructor replaces methods. Watch builds only, and only a file that root alone could have put there.
static void watchPatches(void){
    static dispatch_once_t once;
    dispatch_once(&once,^{
        watchMode();
        [NSThread detachNewThreadWithBlock:^{
            char path[80];struct stat st;unsigned n=1;
            while(snprintf(path,sizeof path,"/Library/GPUBundles/tvk/patch-%u.dylib",n),!lstat(path,&st))n++;
            for(;;sleep(1)){
                watchMode();
                snprintf(path,sizeof path,"/Library/GPUBundles/tvk/patch-%u.dylib",n);
                if(lstat(path,&st))continue;
                n++;
                if(st.st_uid||!S_ISREG(st.st_mode)||(st.st_mode&022)){NSLog(@"TVKMetal %s refused",path);continue;}
                NSLog(@"TVKMetal %s: %s",path,dlopen(path,RTLD_NOW|RTLD_LOCAL)?"opened":dlerror());
            }
        }];
    });
}
static struct { double since,up,run,down,call,encode; unsigned n; NSMutableDictionary *live; uint64_t made[4],madeBytes[4]; } watch;
static void watchMemory(VkDeviceMemory m,VkDeviceSize n,int kind){
    static dispatch_once_t once;
    dispatch_once(&once,^{watch.live=[NSMutableDictionary dictionary];});
    @synchronized(watch.live){
        NSNumber *key=@((uint64_t)(uintptr_t)m);
        if(n){
            watch.live[key]=@((n<<2)|kind);
            // Each new allocation, and each release, makes the chip driver wait until the chip is idle (2026-12-30).
            watch.made[kind&3]++;watch.madeBytes[kind&3]+=n;
        }else [watch.live removeObjectForKey:key];
    }
}
static void watchFrame(double encode,double up,double run,double down,double call){
    double now=CACurrentMediaTime();
    watch.encode+=encode;watch.up+=up;watch.run+=run;watch.down+=down;watch.call+=call;watch.n++;
    if(!watch.since)watch.since=now;
    if(now-watch.since<5)return;
    uint64_t bytes[4]={0},count[4]={0},made[4],madeBytes[4];
    @synchronized(watch.live){
        memcpy(made,watch.made,sizeof made);memcpy(madeBytes,watch.madeBytes,sizeof madeBytes);
        memset(watch.made,0,sizeof watch.made);memset(watch.madeBytes,0,sizeof watch.madeBytes);
    for(NSNumber *v in watch.live.allValues){
        uint64_t x=v.unsignedLongLongValue;bytes[x&3]+=x>>2;count[x&3]++;}}
    NSLog(@"TVKMetal watch: %u buffers in %.1f s, ms each: encode %.0f upload %.0f gpu %.0f readback %.0f handlers %.0f; memory KiB (count): images %llu (%llu) buffers %llu (%llu) readback %llu (%llu)",
        watch.n,now-watch.since,1e3*watch.encode/watch.n,1e3*watch.up/watch.n,1e3*watch.run/watch.n,1e3*watch.down/watch.n,1e3*watch.call/watch.n,
        bytes[0]>>10,count[0],bytes[1]>>10,count[1],bytes[2]>>10,count[2]);
    NSLog(@"TVKMetal new per buffer: images %.1f (%.0f KiB) buffers %.1f (%.0f KiB) readback %.1f (%.0f KiB)",
        (double)made[0]/watch.n,madeBytes[0]/1024.0/watch.n,(double)made[1]/watch.n,madeBytes[1]/1024.0/watch.n,
        (double)made[2]/watch.n,madeBytes[2]/1024.0/watch.n);
    watch.encode=watch.up=watch.run=watch.down=watch.call=0;watch.n=0;watch.since=now;
}
#else
#define watchMemory(m,n,kind) ((void)0)
#define watchPhase(phase,stage) ((void)0)
#define watchHeap() ((size_t)0)
#endif

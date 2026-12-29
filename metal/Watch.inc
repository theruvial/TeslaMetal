// Only built with -DTVK_WATCH: every five seconds, where the time of the public
// command buffers went and what graphics memory is alive. For WindowServer, which
// we cannot give an environment variable or a debugger (2026-12-29).
#ifdef TVK_WATCH
static struct { double since,up,run,down,call,encode; unsigned n; NSMutableDictionary *live; } watch;
static void watchMemory(VkDeviceMemory m,VkDeviceSize n,int kind){
    static dispatch_once_t once;
    dispatch_once(&once,^{watch.live=[NSMutableDictionary dictionary];});
    @synchronized(watch.live){
        NSNumber *key=@((uint64_t)(uintptr_t)m);
        if(n)watch.live[key]=@((n<<2)|kind);else [watch.live removeObjectForKey:key];
    }
}
static void watchFrame(double encode,double up,double run,double down,double call){
    double now=CACurrentMediaTime();
    watch.encode+=encode;watch.up+=up;watch.run+=run;watch.down+=down;watch.call+=call;watch.n++;
    if(!watch.since)watch.since=now;
    if(now-watch.since<5)return;
    uint64_t bytes[4]={0},count[4]={0};
    @synchronized(watch.live){for(NSNumber *v in watch.live.allValues){
        uint64_t x=v.unsignedLongLongValue;bytes[x&3]+=x>>2;count[x&3]++;}}
    NSLog(@"TVKMetal watch: %u buffers in %.1f s, ms each: encode %.0f upload %.0f gpu %.0f readback %.0f handlers %.0f; memory KiB (count): images %llu (%llu) buffers %llu (%llu) readback %llu (%llu)",
        watch.n,now-watch.since,1e3*watch.encode/watch.n,1e3*watch.up/watch.n,1e3*watch.run/watch.n,1e3*watch.down/watch.n,1e3*watch.call/watch.n,
        bytes[0]>>10,count[0],bytes[1]>>10,count[1],bytes[2]>>10,count[2]);
    watch.encode=watch.up=watch.run=watch.down=watch.call=0;watch.n=0;watch.since=now;
}
#else
#define watchMemory(m,n,kind) ((void)0)
#endif

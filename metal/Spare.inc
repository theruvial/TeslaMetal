// Images of retired IOSurface textures, kept for the next surface of the same shape.
//
// Apple's OpenGL makes a new texture for every video picture. Each one asked the kernel for cleared memory, submitted a
// layout change and gave the memory back a picture later: half of a browser's drawing time at 720p (sampled 2026-12-31).
// Old pixels cannot show: a new wrapper starts unseeded, so the whole surface is uploaded before the first use.
// Kept for two seconds at most, and dropped at once when an allocation fails: an app has only a share of the chip's memory.
// Video planes only (one or two bytes a pixel). With 12 MiB of any picture, window tiles too, a browser on YouTube ran into
// its share of 80 MiB, and commands failed (2026-12-31).
enum { SPARES=8 };
static const VkDeviceSize SPARE_BYTES=6u<<20; // two 1080p pictures, each a full and a half-size plane
typedef struct { NSUInteger format,width,height,usage,storage; } SpareKey;
typedef struct { SpareKey key; VkImage image; VkDeviceMemory mem; VkDeviceSize bytes; double since; } Spare;
static Spare spares[SPARES];
static os_unfair_lock spareLock=OS_UNFAIR_LOCK_INIT;

static BOOL spareWanted(void){
    static dispatch_once_t once;static BOOL on;
    dispatch_once(&once,^{const char *e=getenv("TVK_SPARE_IMAGES");on=!e||strcmp(e,"0");});
    return on;
}
static void destroySpare(Spare *s){
    vkDestroyImage(gpu,s->image,NULL);
#ifdef TVK_PRESSURE
    pictures--;
#endif
    watchMemory(s->mem,0,0);vkFreeMemory(gpu,s->mem,NULL);
}
// Drops what has been here for `age` seconds or longer.
static void dropSpares(double age){
    Spare gone[SPARES];unsigned n=0;
    double now=CACurrentMediaTime();
    os_unfair_lock_lock(&spareLock);
    for(unsigned i=0;i<SPARES;i++)if(spares[i].image&&now-spares[i].since>=age){gone[n++]=spares[i];spares[i]=(Spare){0};}
    os_unfair_lock_unlock(&spareLock);
    while(n)destroySpare(&gone[--n]);
}
// Only what the IOSurface path makes: one level, one layer, one sample.
static BOOL spareKey(MTLTextureDescriptor *d,SpareKey *k){
    if(!spareWanted()||d.textureType!=MTLTextureType2D||d.mipmapLevelCount!=1||d.arrayLength!=1||d.sampleCount!=1||d.depth!=1||
       texelBytes(d.pixelFormat)>2)return NO;
    *k=(SpareKey){d.pixelFormat,d.width,d.height,d.usage,d.storageMode};
    return YES;
}
static BOOL takeSpare(const SpareKey *k,Spare *out){
    BOOL found=NO;
    os_unfair_lock_lock(&spareLock);
    for(unsigned i=0;i<SPARES&&!found;i++)if(spares[i].image&&!memcmp(&spares[i].key,k,sizeof *k)){
        *out=spares[i];spares[i]=(Spare){0};found=YES;
    }
    os_unfair_lock_unlock(&spareLock);
    return found;
}
// The chip is done with the image: this runs where it would have been destroyed. NO: the caller still owns it.
static BOOL keepSpare(const SpareKey *k,VkImage image,VkDeviceMemory mem){
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(gpu,image,&r);
    VkDeviceSize held=r.size;
    int place=-1;
    os_unfair_lock_lock(&spareLock);
    for(unsigned i=0;i<SPARES;i++){if(spares[i].image)held+=spares[i].bytes;else place=(int)i;}
    if(held>SPARE_BYTES)place=-1;
    if(place>=0)spares[place]=(Spare){*k,image,mem,r.size,CACurrentMediaTime()};
    os_unfair_lock_unlock(&spareLock);
    if(place<0)return NO;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,2100*NSEC_PER_MSEC),dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{dropSpares(2);});
    return YES;
}

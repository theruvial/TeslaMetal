// SPDX-License-Identifier: MIT
// Keep v1 names and keys. Fresh hits update mtime for byte-budget eviction.
#include <errno.h>
#ifdef TVK_CHECK
#define LOCK_EX 2
int flock(int,int);
#else
#include <sys/file.h>
#endif
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <CommonCrypto/CommonDigest.h>
#ifdef TVK_CHECK
int futimens(int,const struct timespec *);
int renameat(int,const char *,int,const char *);
int unlinkat(int,const char *,int);
#endif

typedef struct { unsigned char b[32]; } Digest;
typedef struct { Digest key,sum; } CacheHeader;
enum { cacheSlots=128, cacheLimit=1024*1024-sizeof(CacheHeader) };
static Digest digest(const void *bytes,size_t n){
    Digest d;
    CC_SHA256(bytes,(CC_LONG)n,d.b);
    return d;
}
static size_t cacheBudget(void){
    const char *s=getenv("TVK_CACHE_MIB");
    if(s){
        unsigned mb=0;
        while(*s>='0'&&*s<='9'&&mb<=128)mb=mb*10+(*s++-'0');
        if(!*s&&mb&&mb<=128)return (size_t)mb<<20;
        fprintf(stderr,"TVK_CACHE_MIB must be 1..128, using 32\n");
    }
    return 32u<<20;
}
// Separate open descriptions serialize threads sharing pipelineKey's dir,
// as well as processes. The last close (including exit) unlocks the directory.
static int cacheLock(int dir){
    int fd=openat(dir,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd>=0&&flock(fd,LOCK_EX)){close(fd);return -1;}
    return fd;
}
static void slotName(char name[32],unsigned slot){
    snprintf(name,32,"tvk-v1-%02x.bin",slot);
}
static void cacheName(char name[32],Digest key){
    slotName(name,key.b[0]%cacheSlots);
}
static int cacheRegular(int fd,struct stat *st){
    return !fstat(fd,st)&&S_ISREG(st->st_mode)&&st->st_uid==geteuid()&&
        st->st_nlink==1&&!(st->st_mode&0022);
}
typedef struct { size_t size; struct timespec used; } CacheSlot;
static int cacheOldest(CacheSlot *slots){
    int oldest=-1;
    for(int i=0;i<cacheSlots;i++)if(slots[i].size){
        struct timespec t=slots[i].used;
        if(oldest<0||t.tv_sec<slots[oldest].used.tv_sec||
            (t.tv_sec==slots[oldest].used.tv_sec&&t.tv_nsec<slots[oldest].used.tv_nsec))oldest=i;
    }
    return oldest;
}
static const char pendingName[]=".tvk-v1.pending";
// No directory enumeration. Scan only known slots under the exclusive lock.
// A null key trims an existing cache at open, even on a fully warm run.
static int cacheTrim(int dir,const Digest *key,size_t incoming,char target[32]){
    CacheSlot slots[cacheSlots]={0};
    size_t total=0,budget=cacheBudget();
    int freeSlot=-1,replace=-1;
    unsigned first=key?key->b[0]%cacheSlots:0;
    for(unsigned j=0;j<cacheSlots;j++){
        unsigned i=(first+j)%cacheSlots;
        char name[32];slotName(name,i);
        if(!key){
            char old[48];snprintf(old,sizeof old,".%s.tmp",name);
            if(unlinkat(dir,old,0)&&errno!=ENOENT)return 0;
        }
        int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        if(fd<0){
            if(errno!=ENOENT)return 0;
            if(freeSlot<0)freeSlot=(int)i;
            continue;
        }
        struct stat st;
        if(!cacheRegular(fd,&st)){close(fd);return 0;}
        CacheHeader h;
        if(st.st_size<=(off_t)sizeof h||st.st_size>(off_t)(sizeof h+cacheLimit)){
            close(fd);
            if(unlinkat(dir,name,0))return 0;
            if(freeSlot<0)freeSlot=(int)i;
            continue;
        }
        if(key){
            if(read(fd,&h,sizeof h)!=sizeof h){close(fd);return 0;}
            if(!memcmp(key,&h.key,sizeof *key))replace=(int)i;
        }
        close(fd);
        slots[i].size=(size_t)st.st_size;
#ifdef __APPLE__
        slots[i].used=st.st_mtimespec;
#else
        slots[i].used=st.st_mtim;
#endif
        total+=slots[i].size;
    }
    if(key&&replace<0&&freeSlot<0)replace=cacheOldest(slots);
    if(replace>=0){
        total-=slots[replace].size;
        slots[replace].size=0;
        freeSlot=replace;
    }
    while(total+incoming>budget){
        int victim=cacheOldest(slots);
        if(victim<0)return 0;
        char name[32];slotName(name,(unsigned)victim);
        if(unlinkat(dir,name,0))return 0;
        total-=slots[victim].size;slots[victim].size=0;
    }
    if(key){
        if(freeSlot<0)return 0;
        slotName(target,(unsigned)freeSlot);
    }
    return 1;
}
static int cachePrepare(int dir){
    int lock=cacheLock(dir);
    if(lock<0)return 0;
    unlinkat(dir,pendingName,0);
    int fd=openat(dir,pendingName,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    int ok=fd>=0;
    if(ok){close(fd);ok=!unlinkat(dir,pendingName,0)&&cacheTrim(dir,NULL,0,NULL);}
    close(lock);
    return ok;
}
static int cacheFolder(void){
    const char *override=getenv("TVK_CACHE_DIR");
    const char *roots[]={"/private/var/db/WindowServer","/Library/Caches","/private/var/tmp","/private/tmp",NULL};
    for(unsigned i=0;override?i==0:roots[i]!=NULL;i++){
        char path[1024];
        int n=override?snprintf(path,sizeof path,"%s",override):
            snprintf(path,sizeof path,"%s/tvk-metal-%u",roots[i],(unsigned)geteuid());
        if(n<=0||n>=(int)sizeof path||path[0]!='/')continue;
        mkdir(path,0700);
        int dir=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(dir<0)continue;
        struct stat st;
        if(!fstat(dir,&st)&&st.st_uid==geteuid()&&!(st.st_mode&0022)){
            if(cachePrepare(dir))return dir;
        }
        close(dir);
    }
    return -1;
}
static void *cacheReadSlot(int dir,const char *name,Digest key,size_t *size){
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return NULL;
    struct stat st;
    CacheHeader h;
    void *data=NULL;
    if(cacheRegular(fd,&st)&&
       st.st_size>(off_t)sizeof h&&st.st_size<=(off_t)(sizeof h+cacheLimit)&&
       read(fd,&h,sizeof h)==sizeof h&&!memcmp(&key,&h.key,sizeof key)){
        size_t n=st.st_size-sizeof h;
        data=malloc(n);
        if(data){
            if(read(fd,data,n)==(ssize_t)n){
                Digest sum=digest(data,n);
                if(!memcmp(&h.sum,&sum,sizeof sum)){if(!futimens(fd,NULL)){*size=n;close(fd);return data;}}
            }
            free(data);
        }
    }
    close(fd);
    return NULL;
}
static void *cacheRead(int dir,Digest key,size_t *size){
    int lock=cacheLock(dir);
    if(lock<0)return NULL;
    char name[32];cacheName(name,key);
    void *data=NULL;
    for(unsigned i=0;i<cacheSlots&&!data;i++){
        if(i)slotName(name,(key.b[0]+i)%cacheSlots);
        data=cacheReadSlot(dir,name,key,size);
    }
    close(lock);
    return data;
}
static void cacheWrite(int dir,Digest key,const void *data,size_t n){
    if(!n||n>cacheLimit)return;
    CacheHeader h={key,digest(data,n)};
    int lock=cacheLock(dir);
    if(lock<0)return;
    unlinkat(dir,pendingName,0);
    int fd=openat(dir,pendingName,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
    if(fd>=0){
        char target[32];
        int ok=write(fd,&h,sizeof h)==sizeof h&&write(fd,data,n)==(ssize_t)n&&!fsync(fd);
        if(close(fd)||!ok||!cacheTrim(dir,&key,sizeof h+n,target)||renameat(dir,pendingName,dir,target))
            unlinkat(dir,pendingName,0);
    }
    close(lock);
}

// SPDX-License-Identifier: MIT
// Direct mapping bounds disk usage without walking a WindowServer directory.
// Collisions cost a miss. Never feed an unchecked payload to the ICD.
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <CommonCrypto/CommonDigest.h>
#ifdef TVK_CHECK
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
            char probe[64];
            snprintf(probe,sizeof probe,".probe-%u",(unsigned)getpid());
            int fd=openat(dir,probe,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
            if(fd>=0){close(fd);unlinkat(dir,probe,0);return dir;}
        }
        close(dir);
    }
    return -1;
}
static void cacheName(char name[32],Digest key){
    snprintf(name,32,"tvk-v1-%02x.bin",key.b[0]%cacheSlots);
}
static void *cacheRead(int dir,Digest key,size_t *size){
    char name[32];cacheName(name,key);
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return NULL;
    struct stat st;
    CacheHeader h;
    void *data=NULL;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&!(st.st_mode&0022)&&
       st.st_size>(off_t)sizeof h&&st.st_size<=(off_t)(sizeof h+cacheLimit)&&
       read(fd,&h,sizeof h)==sizeof h&&!memcmp(&key,&h.key,sizeof key)){
        size_t n=st.st_size-sizeof h;
        data=malloc(n);
        if(data){
            if(read(fd,data,n)==(ssize_t)n){
                Digest sum=digest(data,n);
                if(!memcmp(&h.sum,&sum,sizeof sum)){*size=n;close(fd);return data;}
            }
            free(data);
        }
    }
    close(fd);
    return NULL;
}
static void cacheWrite(int dir,Digest key,const void *data,size_t n){
    if(!n||n>cacheLimit)return;
    char name[32],tmp[80];cacheName(name,key);
    snprintf(tmp,sizeof tmp,".%s.tmp",name);
    int fd=openat(dir,tmp,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
    if(fd<0)return;
    CacheHeader h={key,digest(data,n)};
    int ok=write(fd,&h,sizeof h)==sizeof h&&write(fd,data,n)==(ssize_t)n;
    if(close(fd)||!ok||renameat(dir,tmp,dir,name))unlinkat(dir,tmp,0);
}

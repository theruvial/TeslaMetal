// SPDX-License-Identifier: MIT
// MTLLinkedFunctions: visible functions are merged into the stage that names them, by the translator.
// 2026-12-30: Core Image asked for its visible functions, got nil, and WindowServer stopped with an
// uncaught exception at 08:09:43. Off unless the boot argument tvklink=1 is set.
#ifdef TVK_CHECK
int sysctlbyname(const char *,void *,size_t *,void *,size_t);
const char *getprogname(void);
#else
#include <sys/sysctl.h>
#endif

// WindowServer processes per start of the machine that may use linking. The third one, which
// follows two restarts, runs without it.
enum { linkedStarts=2 };
static BOOL linkingRequested(void){
    char args[1024]={0};
    size_t n=sizeof args-1;
    if(sysctlbyname("kern.bootargs",args,&n,NULL,0))return NO;
    for(const char *p=args;(p=strstr(p,"tvklink=1"));p++)
        if((p==args||p[-1]==' ')&&(!p[9]||p[9]==' '))return YES;
    return NO;
}
// One byte per process in a file named for this start of the machine. No file, no linking.
static BOOL linkingCounted(void){
    struct { long seconds; long rest; } boot={0,0};
    size_t n=sizeof boot;
    if(sysctlbyname("kern.boottime",&boot,&n,NULL,0))return NO;
    int dir=cacheFolder();
    if(dir<0)return NO;
    char name[48];
    snprintf(name,sizeof name,"tvk-linked-%lx",boot.seconds);
    int fd=openat(dir,name,O_WRONLY|O_APPEND|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
    close(dir);
    if(fd<0)return NO;
    struct stat st;
    BOOL ok=write(fd,"+",1)==1&&!fstat(fd,&st)&&st.st_size<=linkedStarts;
    close(fd);
    return ok;
}
static BOOL linkingOn(void){
    static BOOL on;
    static dispatch_once_t once;
    dispatch_once(&once,^{
        const char *test=getenv("TVK_LINKED"); // our own test programs
        if(!strcmp(getprogname(),"WindowServer"))on=linkingRequested()&&linkingCounted();
        else on=linkingRequested()||(test&&!strcmp(test,"1"));
        if(on||linkingRequested())NSLog(@"TVKMetal linked functions %s",on?"on":"off: third start since boot, or no cache folder");
    });
    return on;
}

static NSUInteger sameObject(NSArray *list,id object){
    for(NSUInteger i=0;i<list.count;i++)if(list[i]==object)return i;
    return NSNotFound;
}

// The rows the translator reads for one stage. `used` keeps the functions, in order, for the cache key.
// A descriptor that names nothing never asks whether linking is on. Off, the lists are ignored as before.
static BOOL linkRows(MTLLinkedFunctions *l,NSMutableData *rows,NSMutableArray *used,TVKLinks *links,NSError **error){
    *links=(TVKLinks){0};
    BOOL others=l.binaryFunctions.count||l.groups.allKeys.count;
    if((!others&&!l.functions.count&&!l.privateFunctions.count)||!linkingOn())return YES;
    if(others){
        refuse(error,@"binary and grouped linked functions unavailable");return NO;
    }
    for(int hidden=0;hidden<2;hidden++)for(id each in hidden?l.privateFunctions:l.functions){
        TVFunction *f=each;
        if(![f isKindOfClass:[TVFunction class]]||tvk_m2v_function(f->library->lib,f->index)->stage!=5){
            refuse(error,@"a linked function must be a TVK visible function");return NO;
        }
        TVKLinked row={.lib=f->library->lib,.index=f->index,.constants=f->constants.bytes,
            .count=f->constants.length/sizeof(TVKConstant),.name=f->alias.UTF8String,
            .specialized=f->specialized,.private_function=hidden};
        [rows appendBytes:&row length:sizeof row];
        [used addObject:f];
    }
    // What stitched functions call is linked with them, privately and under its own name.
    for(NSUInteger i=0;i<used.count;i++)for(TVFunction *c in ((TVFunction *)used[i])->library->calls){
        if(sameObject(used,c)!=NSNotFound)continue;
        TVKLinked row={.lib=c->library->lib,.index=c->index,.constants=c->constants.bytes,
            .count=c->constants.length/sizeof(TVKConstant),.specialized=c->specialized,.private_function=1};
        [rows appendBytes:&row length:sizeof row];
        [used addObject:c];
    }
    links->list=rows.bytes;links->count=used.count;
    return YES;
}

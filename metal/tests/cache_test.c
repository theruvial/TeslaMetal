// SPDX-License-Identifier: MIT
// Use a fresh directory so even failed assertions leave real caches untouched.
#include "../Cache.h"
#include <assert.h>
int main(void){
    char path[]="/private/tmp/tvk-cache-test.XXXXXX";
    assert(mkdtemp(path)&&!setenv("TVK_CACHE_DIR",path,1));
    int dir=cacheFolder();
    assert(dir>=0);
    Digest key=digest("input",5),foreign=key;
    foreign.b[31]^=1;
    size_t n=0;
    char name[32];cacheName(name,key);
    cacheWrite(dir,key,"compiled",8);
    char *data=cacheRead(dir,key,&n);
    assert(data&&n==8&&!memcmp(data,"compiled",8));free(data);
    assert(!cacheRead(dir,foreign,&n));
    int fd=openat(dir,name,O_WRONLY);
    assert(fd>=0&&pwrite(fd,"!",1,sizeof(CacheHeader))==1&&!close(fd));
    assert(!cacheRead(dir,key,&n));
    cacheWrite(dir,key,"ok",2);
    cacheWrite(dir,key,"too big",cacheLimit+1);
    data=cacheRead(dir,key,&n);
    assert(data&&n==2&&!memcmp(data,"ok",2));free(data);
    assert(!unlinkat(dir,name,0)&&!close(dir)&&!rmdir(path));
    assert(!setenv("TVK_CACHE_DIR","",1)&&cacheFolder()<0);
    puts("cache round trip, foreign key, damage, replacement, limit and opt-out passed");
}

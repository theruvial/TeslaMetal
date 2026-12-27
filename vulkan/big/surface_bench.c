/* Where does the row copy into a window surface go? Measured 2026-12-27: 7.7 ms
 * for 1280x800 on screen. No GPU and no window: ordinary cached memory is the
 * source, so this is only the IOSurface and CPU part.
 * usage: tvk-surface-bench [W H]   SPDX-License-Identifier: MIT */
#include <IOSurface/IOSurface.h>
#include <CoreFoundation/CoreFoundation.h>
#include <emmintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1e3+t.tv_nsec*1e-6; }
static IOSurfaceRef surface(int w,int h)
{
    const void *keys[]={kIOSurfaceWidth,kIOSurfaceHeight,kIOSurfaceBytesPerElement,kIOSurfacePixelFormat};
    int values[]={w,h,4,'BGRA'};
    CFNumberRef n[4];
    for (int i=0;i<4;i++) n[i]=CFNumberCreate(NULL,kCFNumberIntType,&values[i]);
    CFDictionaryRef d=CFDictionaryCreate(NULL,keys,(const void **)n,4,
        &kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    IOSurfaceRef s=IOSurfaceCreate(d);
    CFRelease(d);
    for (int i=0;i<4;i++) CFRelease(n[i]);
    return s;
}
/* Whole 16 byte blocks, past the cache. Rows here are multiples of 16. */
static void stream(void *to,const void *from,size_t n)
{
    __m128i *d=to;
    const __m128i *s=from;
    for (size_t i=0;i<n/16;i++) _mm_stream_si128(d+i,_mm_loadu_si128(s+i));
    _mm_sfence();
}
int main(int argc,char **argv)
{
    int w=argc==3?atoi(argv[1]):1280,h=argc==3?atoi(argv[2]):800;
    if (w<4 || h<1 || w%4) return 2;
    size_t bytes=(size_t)w*h*4,page=getpagesize();
    unsigned char *source=malloc(bytes);
    if (!source) return 1;
    memset(source,0x5a,bytes);
    for (int fresh=1;fresh>=0;fresh--) for (int streaming=0;streaming<2;streaming++) {
        double make=0,lock=0,touch=0,copy=0,unlock=0;
        enum { FRAMES=60 };
        IOSurfaceRef keep=fresh?NULL:surface(w,h);
        size_t row=0;
        if (!fresh) { IOSurfaceLock(keep,0,NULL); memset(IOSurfaceGetBaseAddress(keep),0,bytes); IOSurfaceUnlock(keep,0,NULL); }
        for (int i=0;i<FRAMES;i++) {
            double a=now();
            IOSurfaceRef s=fresh?surface(w,h):keep;
            if (!s) return 1;
            double b=now();
            if (IOSurfaceLock(s,0,NULL)) return 1;
            double c=now();
            unsigned char *base=IOSurfaceGetBaseAddress(s);
            row=IOSurfaceGetBytesPerRow(s);
            /* Fault every page first, so the copy below does not pay for it. */
            for (size_t at=0;at<row*h;at+=page) ((volatile unsigned char *)base)[at]=0;
            double d=now();
            if (row==(size_t)w*4) streaming?stream(base,source,bytes):(void)memcpy(base,source,bytes);
            else for (int y=0;y<h;y++) streaming?stream(base+y*row,source+(size_t)y*w*4,(size_t)w*4)
                                                  :(void)memcpy(base+y*row,source+(size_t)y*w*4,(size_t)w*4);
            double e=now();
            if (IOSurfaceUnlock(s,0,NULL)) return 1;
            double f=now();
            make+=b-a; lock+=c-b; touch+=d-c; copy+=e-d; unlock+=f-e;
            if (fresh) CFRelease(s);
        }
        if (!fresh) CFRelease(keep);
        printf("{\"size\":\"%dx%d\",\"surface\":\"%s\",\"copy\":\"%s\",\"row_bytes\":%zu,\"create_ms\":%.3f,"
               "\"lock_ms\":%.3f,\"first_touch_ms\":%.3f,\"copy_ms\":%.3f,\"unlock_ms\":%.3f}\n",
               w,h,fresh?"fresh":"reused",streaming?"streaming":"memcpy",row,make/FRAMES,lock/FRAMES,
               touch/FRAMES,copy/FRAMES,unlock/FRAMES);
    }
    free(source);
    return 0;
}

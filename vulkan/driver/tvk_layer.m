/* FIFO waits for a tick. Immediate leaves pacing to the app. Never infer release from the
 * frame count. A compositor can hold any of the previous IOSurfaces. */
#include "tvk_layer.h"
#include "tvk_pixels.h"
#ifdef TVK_CROSS
#include "tvk_layer_stubs.h"
#define WIDTH(r) ((r).w)
#define HEIGHT(r) ((r).h)
#else
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <IOSurface/IOSurface.h>
#import <CoreVideo/CoreVideo.h>
#define WIDTH(r) ((r).size.width)
#define HEIGHT(r) ((r).size.height)
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The Metal layer owns its presenter, so it builds this file with __weak here
 * to avoid a layer and its presenter keeping each other alive. */
#ifndef TVK_LAYER_REF
#define TVK_LAYER_REF
#endif

/* The window server held two of three often enough that half of the full screen
 * frames needed a fresh surface (506 of 1086, 2026-12-27). Four, never more. */
#define RING 4

@interface TVKGPUTick : NSObject {
@public unsigned count;
}
@end
@implementation TVKGPUTick
@end

@interface TVKGPUPresenter : NSObject {
@public
    TVK_LAYER_REF NSView *view;
    TVK_LAYER_REF CALayer *layer;
    TVKGPUTick *tick;
    CVDisplayLinkRef link;
    IOSurfaceRef ring[RING];
    unsigned lastTick, cursor;
    unsigned published;
    VkExtent2D extent;
    id shown; /* what the layer was last given, so that close can take it back */
}
@end
@implementation TVKGPUPresenter
- (void)dealloc
{
    if (link) {
        CVDisplayLinkStop(link);
        CVDisplayLinkRelease(link);
    }
    for (int i=0; i<RING; ++i) if (ring[i]) CFRelease(ring[i]);
}
@end

void *tvk_layer_open(const void *object, int is_view)
{
    if (![NSThread isMainThread]) return NULL;
    TVKGPUPresenter *p = [TVKGPUPresenter new];
    if (!p) return NULL;
    id target = (__bridge id)object;
    if (is_view) {
        if (![target isKindOfClass:[NSView class]]) return NULL;
        p->view = target;
        p->layer = p->view.layer;
    } else {
        if (![target isKindOfClass:[CALayer class]]) return NULL;
        p->layer = target;
        if ([p->layer.delegate isKindOfClass:[NSView class]])
            p->view = (NSView *)p->layer.delegate;
    }
    if (!p->layer || CVDisplayLinkCreateWithActiveCGDisplays(&p->link)) return NULL;
    TVKGPUTick *tick = p->tick = [TVKGPUTick new];
    if (!tick || CVDisplayLinkSetOutputHandler(p->link,
        ^CVReturn(CVDisplayLinkRef l, const CVTimeStamp *now, const CVTimeStamp *next,
                  CVOptionFlags flags, CVOptionFlags *out) {
            __atomic_add_fetch(&tick->count,1,__ATOMIC_RELEASE);
            return 0;
        }) || CVDisplayLinkStart(p->link)) return NULL;
    return (__bridge_retained void *)p;
}

void tvk_layer_close(void *handle)
{
    TVKGPUPresenter *p = (__bridge_transfer TVKGPUPresenter *)handle;
    if (p->shown && p->layer.contents == p->shown)
        p->layer.contents = nil;
}

VkResult tvk_layer_size(void *handle, VkExtent2D *size)
{
    if (![NSThread isMainThread]) return VK_ERROR_SURFACE_LOST_KHR;
    TVKGPUPresenter *p = (__bridge TVKGPUPresenter *)handle;
    if (p->view && (!p->view.window.isVisible || p->view.layer != p->layer))
        return VK_ERROR_SURFACE_LOST_KHR;
    NSRect r = p->view ? p->view.bounds : p->layer.bounds;
    if (!(WIDTH(r)>=0 && HEIGHT(r)>=0 && WIDTH(r)<=8192 && HEIGHT(r)<=8192))
        return VK_ERROR_OUT_OF_DATE_KHR;
    *size = (VkExtent2D){WIDTH(r),HEIGHT(r)};
    return VK_SUCCESS;
}

static IOSurfaceRef new_surface(VkExtent2D size)
{
    NSDictionary *props = @{
        (__bridge id)kIOSurfaceWidth: @(size.width),
        (__bridge id)kIOSurfaceHeight: @(size.height),
        (__bridge id)kIOSurfaceBytesPerElement: @4,
        (__bridge id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')
    };
    return IOSurfaceCreate((__bridge CFDictionaryRef)props);
}

/* Measured on the machine without a window (big/surface_bench.c, 2026-12-27),
 * 1280x800: a fresh surface costs 3.9 ms of page faults on top of a 2.2 ms copy;
 * a reused one costs 1.4 ms. A published surface is therefore written again once
 * the system says it is not in use. Thea watched the Metal cube this way
 * (2026-12-27, no tearing seen; full screen not yet watched). TVK_SURFACE=fresh
 * replaces each published surface instead, as before. */
static int reuse_surfaces(void)
{
    const char *s = getenv("TVK_SURFACE");
    return !s || strcmp(s,"fresh");
}

/* TVK_COPY_TIMING=1: where the row copy goes, printed when the program ends. */
static struct { unsigned frames, fresh, reused; double create, lock, touch, copy, unlock; size_t row, want; } split;
static void report_split(void)
{
    double n = split.frames;
    if (!n) return;
    printf("{\"surface_copy\":%u,\"fresh\":%u,\"reused\":%u,\"row_bytes\":%zu,\"picture_row\":%zu,"
           "\"create_ms\":%.3f,\"lock_ms\":%.3f,\"first_touch_ms\":%.3f,\"rows_ms\":%.3f,\"unlock_ms\":%.3f}\n",
           split.frames,split.fresh,split.reused,split.row,split.want,1000*split.create/n,1000*split.lock/n,
           1000*split.touch/n,1000*split.copy/n,1000*split.unlock/n);
    fflush(stdout);
}

static int prepare(TVKGPUPresenter *p, VkExtent2D size)
{
    if (p->extent.width == size.width && p->extent.height == size.height) return 1;
    p->extent = (VkExtent2D){0};
    p->published = 0;
    for (int i=0; i<RING; ++i) {
        if (p->ring[i]) CFRelease(p->ring[i]);
        p->ring[i] = new_surface(size);
        if (!p->ring[i]) return 0;
    }
    p->extent = size;
    return 1;
}

/* Hand a finished, unlocked surface to the layer, at most one per display tick.
 * `ready` is when the picture was complete; ns[3] and ns[4] are pace and commit. */
static VkResult show(TVKGPUPresenter *p, IOSurfaceRef surface, int immediate, double ready,
                     double *ended, uint64_t ns[5])
{
    /* Consume at most one slot per display interval. A tick during
     * render or copy is already usable. Never accumulate tick credits. */
    while (!immediate && __atomic_load_n(&p->tick->count,__ATOMIC_ACQUIRE) == p->lastTick) {
        if (CACurrentMediaTime()-ready > 1) return VK_ERROR_SURFACE_LOST_KHR;
        usleep(250);
    }
    double c = CACurrentMediaTime();
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (p->view && (WIDTH(p->layer.bounds) != WIDTH(p->view.bounds) ||
                    HEIGHT(p->layer.bounds) != HEIGHT(p->view.bounds)))
        p->layer.frame = p->view.bounds;
    p->layer.contents = (__bridge id)surface;
    p->shown = (__bridge id)surface;
    [CATransaction commit];
    [CATransaction flush];
    p->lastTick = __atomic_load_n(&p->tick->count,__ATOMIC_ACQUIRE);
    *ended = CACurrentMediaTime();
    ns[3] = (c-ready)*1e9;
    ns[4] = (*ended-c)*1e9;
    return VK_SUCCESS;
}

/* The Metal layer shares this: its picture may differ in size from the layer,
 * which Core Animation then scales. ns gets copy, other, prepare, pace, commit. */
VkResult tvk_layer_publish(void *handle, VkExtent2D size, const unsigned char *map, size_t pitch,
                           int immediate, int bgra, uint64_t ns[5])
{
    @autoreleasepool {
        TVKGPUPresenter *p = (__bridge TVKGPUPresenter *)handle;
        double start = CACurrentMediaTime();
        if (!prepare(p,size)) return VK_ERROR_OUT_OF_HOST_MEMORY;
        /* A delayed CA commit may not be counted by IOSurfaceIsInUse yet, so
         * only the two published longest ago are ever considered. CA owns any
         * longer lifetime. */
        unsigned i = p->cursor % RING;
        static int timing = -1;
        if (timing < 0) {
            timing = getenv("TVK_COPY_TIMING") != NULL;
            if (timing) atexit(report_split);
        }
        int again = 0;
        if ((p->published & (1u << i)) && reuse_surfaces()) {
            unsigned next = (i + 1) % RING;
            if (!IOSurfaceIsInUse(p->ring[i])) again = 1;
            else if ((p->published & (1u << next)) && !IOSurfaceIsInUse(p->ring[next])) {
                /* Swap places so that the order of age stays the order of the ring. */
                IOSurfaceRef held = p->ring[i];
                p->ring[i] = p->ring[next];
                p->ring[next] = held;
                again = 1;
            }
        }
        if (timing) { split.frames++; again ? split.reused++ : split.fresh++; }
        if ((p->published & (1u << i)) && !again) {
            IOSurfaceRef next = new_surface(size);
            if (!next) return VK_ERROR_OUT_OF_HOST_MEMORY;
            CFRelease(p->ring[i]);
            p->ring[i] = next;
        }
        IOSurfaceRef surface = p->ring[i];
        double made = CACurrentMediaTime();
        if (IOSurfaceIsInUse(surface) || IOSurfaceLock(surface,0,NULL))
            return VK_ERROR_SURFACE_LOST_KHR;
        p->published |= 1u << i;
        double a = CACurrentMediaTime();
        double touched = a;
        if (timing) {
            /* Fault the pages first so that the copy does not pay for them. */
            volatile unsigned char *base = IOSurfaceGetBaseAddress(surface);
            size_t end = IOSurfaceGetBytesPerRow(surface) * size.height;
            for (size_t at = 0; at < end; at += 4096) base[at] = 0;
            touched = CACurrentMediaTime();
            split.row = IOSurfaceGetBytesPerRow(surface);
            split.want = (size_t)size.width * 4;
        }
        int ok = (bgra ? tvk_copy_bgra : tvk_copy_opaque)(IOSurfaceGetBaseAddress(surface),IOSurfaceGetBytesPerRow(surface),
                                 IOSurfaceGetAllocSize(surface),map,pitch,size.width,size.height);
        double rows = CACurrentMediaTime();
        if (IOSurfaceUnlock(surface,0,NULL) || !ok) return VK_ERROR_SURFACE_LOST_KHR;
        double b = CACurrentMediaTime();
        if (timing) {
            split.create += made - start;
            split.lock += a - made;
            split.touch += touched - a;
            split.copy += rows - touched;
            split.unlock += b - rows;
        }
        double endTime;
        VkResult r = show(p,surface,immediate,b,&endTime,ns);
        if (r) return r;
        /* Failed attempts do not age a surface. Otherwise three failures
         * can select the still-visible picture while CA delays its use count. */
        ++p->cursor;
        ns[0] = (b-a)*1e9;
        ns[1] = ((endTime-b)+(a-start))*1e9;
        ns[2] = (a-start)*1e9;
        return VK_SUCCESS;
    }
}

static void report_timing(const uint64_t ns[5])
{
    /* Preserve the two-word wire format for the earlier app. */
    const char *fd = getenv("TVK_TIMING_V2_FD");
    int detailed = fd != NULL;
    if (!fd) fd = getenv("TVK_TIMING_FD");
    if (fd) {
        char *end;
        long n = strtol(fd,&end,10);
        if (!*end && n>=3 && n<=INT32_MAX) (void)write((int)n,ns,(detailed ? 5 : 2)*sizeof(*ns));
    }
}

static VkResult same_size(void *handle, VkExtent2D size)
{
    VkExtent2D current;
    VkResult r = tvk_layer_size(handle,&current);
    if (r) return r;
    return current.width != size.width || current.height != size.height ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUCCESS;
}

void *tvk_surface_new(VkExtent2D size, size_t pitch, size_t bytes, void **base)
{
    @autoreleasepool {
        NSDictionary *props = @{
            (__bridge id)kIOSurfaceWidth: @(size.width),
            (__bridge id)kIOSurfaceHeight: @(size.height),
            (__bridge id)kIOSurfaceBytesPerElement: @4,
            (__bridge id)kIOSurfaceBytesPerRow: @((uint32_t)pitch),
            (__bridge id)kIOSurfaceAllocSize: @((uint32_t)bytes),
            (__bridge id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')
        };
        IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
        if (!surface) return NULL;
        void *at = IOSurfaceGetBaseAddress(surface);
        if (IOSurfaceGetBytesPerRow(surface) != pitch || IOSurfaceGetAllocSize(surface) < bytes ||
            !at || ((uintptr_t)at & 4095)) {
            CFRelease(surface);
            return NULL;
        }
        *base = at;
        return surface;
    }
}

int tvk_surface_in_use(void *surface)
{
    return IOSurfaceIsInUse((IOSurfaceRef)surface) != 0;
}

void tvk_surface_free(void *surface)
{
    if (surface) CFRelease((IOSurfaceRef)surface);
}

/* The chip has already written the picture. Locking and unlocking without
 * touching it moves the surface's seed, which tells readers that it changed. */
VkResult tvk_layer_present_surface(void *handle, VkExtent2D size, void *surface, int immediate)
{
    @autoreleasepool {
        VkResult r = same_size(handle,size);
        if (r) return r;
        TVKGPUPresenter *p = (__bridge TVKGPUPresenter *)handle;
        double start = CACurrentMediaTime();
        if (IOSurfaceLock((IOSurfaceRef)surface,0,NULL) || IOSurfaceUnlock((IOSurfaceRef)surface,0,NULL))
            return VK_ERROR_SURFACE_LOST_KHR;
        double ready = CACurrentMediaTime(), ended;
        uint64_t ns[5];
        r = show(p,(IOSurfaceRef)surface,immediate,ready,&ended,ns);
        if (r) return r;
        ns[0] = 0; /* no copy */
        ns[2] = (ready-start)*1e9;
        ns[1] = ((ended-ready)+(ready-start))*1e9;
        report_timing(ns);
        return VK_SUCCESS;
    }
}

VkResult tvk_layer_present(void *handle, VkExtent2D size, const unsigned char *map, size_t pitch, int immediate,int bgra)
{
    @autoreleasepool {
        VkResult r = same_size(handle,size);
        if (r) return r;
        uint64_t ns[5];
        r = tvk_layer_publish(handle,size,map,pitch,immediate,bgra,ns);
        if (r) return r;
        report_timing(ns);
        return VK_SUCCESS;
    }
}

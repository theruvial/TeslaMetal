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
    IOSurfaceRef ring[3];
    unsigned lastTick, cursor;
    unsigned published;
    VkExtent2D extent;
}
@end
@implementation TVKGPUPresenter
- (void)dealloc
{
    if (link) {
        CVDisplayLinkStop(link);
        CVDisplayLinkRelease(link);
    }
    for (int i=0; i<3; ++i) if (ring[i]) CFRelease(ring[i]);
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
    for (int i=0; i<3; ++i)
        if (p->ring[i] && p->layer.contents == (__bridge id)p->ring[i])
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
 * a reused one costs 1.4 ms. TVK_SURFACE=reuse writes a published surface again
 * once the system says it is not in use. Off by default: a commit the window
 * server has not counted yet would show as a torn frame. */
static int reuse_surfaces(void)
{
    const char *s = getenv("TVK_SURFACE");
    return s && !strcmp(s,"reuse");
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
    for (int i=0; i<3; ++i) {
        if (p->ring[i]) CFRelease(p->ring[i]);
        p->ring[i] = new_surface(size);
        if (!p->ring[i]) return 0;
    }
    p->extent = size;
    return 1;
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
        /* A delayed CA commit may not be counted by IOSurfaceIsInUse yet.
         * Rotate three retained frames, replacing each published allocation
         * instead of ever writing it again. CA owns any longer lifetime. */
        unsigned i = p->cursor++ % 3;
        static int timing = -1;
        if (timing < 0) {
            timing = getenv("TVK_COPY_TIMING") != NULL;
            if (timing) atexit(report_split);
        }
        int again = (p->published & (1u << i)) && reuse_surfaces() && !IOSurfaceIsInUse(p->ring[i]);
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
        /* Consume at most one slot per display interval. A tick during
         * render or copy is already usable. Never accumulate tick credits. */
        while (!immediate && __atomic_load_n(&p->tick->count,__ATOMIC_ACQUIRE) == p->lastTick) {
            if (CACurrentMediaTime()-b > 1) return VK_ERROR_SURFACE_LOST_KHR;
            usleep(250);
        }
        double c = CACurrentMediaTime();
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (p->view && (WIDTH(p->layer.bounds) != WIDTH(p->view.bounds) ||
                        HEIGHT(p->layer.bounds) != HEIGHT(p->view.bounds)))
            p->layer.frame = p->view.bounds;
        p->layer.contents = (__bridge id)surface;
        [CATransaction commit];
        [CATransaction flush];
        p->lastTick = __atomic_load_n(&p->tick->count,__ATOMIC_ACQUIRE);
        double endTime = CACurrentMediaTime();
        ns[0] = (b-a)*1e9;
        ns[1] = ((endTime-b)+(a-start))*1e9;
        ns[2] = (a-start)*1e9;
        ns[3] = (c-b)*1e9;
        ns[4] = (endTime-c)*1e9;
        return VK_SUCCESS;
    }
}

VkResult tvk_layer_present(void *handle, VkExtent2D size, const unsigned char *map, size_t pitch, int immediate,int bgra)
{
    @autoreleasepool {
        VkExtent2D current;
        VkResult r = tvk_layer_size(handle,&current);
        if (r) return r;
        if (current.width != size.width || current.height != size.height)
            return VK_ERROR_OUT_OF_DATE_KHR;
        uint64_t ns[5];
        r = tvk_layer_publish(handle,size,map,pitch,immediate,bgra,ns);
        if (r) return r;
        /* Preserve the two-word wire format for the earlier app. */
        const char *fd = getenv("TVK_TIMING_V2_FD");
        int detailed = fd != NULL;
        if (!fd) fd = getenv("TVK_TIMING_FD");
        if (fd) {
            char *end;
            long n = strtol(fd,&end,10);
            if (!*end && n>=3 && n<=INT32_MAX) (void)write((int)n,ns,detailed ? sizeof ns : 2*sizeof(*ns));
        }
        return VK_SUCCESS;
    }
}

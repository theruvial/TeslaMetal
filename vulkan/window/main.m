/* One immutable surface keeps the compositor independent of GPU lifetimes.
   The GUI user never needs to open a privileged TVKGPU connection. */
#include "frame.h"
#ifdef TVK_WINDOW_OFFLINE
#include "standins.h"
#else
#import <AppKit/AppKit.h>
#import <IOSurface/IOSurface.h>
#import <QuartzCore/QuartzCore.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static int report(const char *error)
{
    if (error)
        printf("{\"step\":12,\"pass\":false,\"error\":\"%s\"}\n", error);
    else
        printf("{\"step\":12,\"pass\":true,\"surface_pixels\":65536,"
               "\"window_visible\":true,\"panel_verified\":false}\n");
    return error != NULL;
}

static int load_frame(uint8_t *pixels)
{
    int fd = open("build/triangle.rgba", O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    struct stat info;
    int ok = !fstat(fd, &info) && S_ISREG(info.st_mode) &&
             info.st_size == TVK_BYTES && read(fd, pixels, TVK_BYTES) == TVK_BYTES;
    return !close(fd) && ok;
}

static const char *fill_surface(IOSurfaceRef surface, const uint8_t *pixels)
{
    size_t stride = IOSurfaceGetBytesPerRow(surface);
    size_t size = IOSurfaceGetAllocSize(surface);
    if (IOSurfaceLock(surface, 0, NULL))
        return "write-lock";
    int ok = tvk_copy_frame(pixels, TVK_BYTES, IOSurfaceGetBaseAddress(surface),
                            stride, size);
    if (IOSurfaceUnlock(surface, 0, NULL) || !ok)
        return "write";
    if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL))
        return "read-lock";
    ok = tvk_verify_frame(IOSurfaceGetBaseAddress(surface), stride, size);
    if (IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL) || !ok)
        return "triangle-readback";
    return NULL;
}

static const char *show(IOSurfaceRef surface)
{
    NSApplication *app = [NSApplication sharedApplication];
    if (![app setActivationPolicy:NSApplicationActivationPolicyRegular])
        return "activation";
    [app finishLaunching];
    NSRect rect = NSMakeRect(0, 0, TVK_SIDE * 2, TVK_SIDE * 2);
    NSWindow *window = [[NSWindow alloc] initWithContentRect:rect
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    NSView *view = [[NSView alloc] initWithFrame:rect];
    CALayer *layer = [CALayer layer];
    if (!window || !view || !layer)
        return "window";
    window.releasedWhenClosed = NO;
    window.title = @"TVKGPU   /   Vulkan triangle   /   256 x 256";
    window.contentView = view;
    /* Host the layer ourselves, so AppKit never draws over its contents. */
    layer.frame = view.bounds;
    layer.magnificationFilter = kCAFilterNearest;
    layer.contents = (__bridge id)surface;
    view.layer = layer;
    view.wantsLayer = YES;
    [window center];
    [window makeKeyAndOrderFront:nil];
    [app activateIgnoringOtherApps:YES];
    [CATransaction flush];

    /* Pump events for at most five seconds, allowing early close. */
    double deadline = CACurrentMediaTime() + 5.0;
    int visible = 0;
    while (window.isVisible && CACurrentMediaTime() < deadline) {
        @autoreleasepool {
            NSEvent *event = [app nextEventMatchingMask:NSEventMaskAny
                untilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]
                inMode:NSDefaultRunLoopMode dequeue:YES];
            if (event)
                [app sendEvent:event];
            [app updateWindows];
            if ((window.occlusionState & NSWindowOcclusionStateVisible) &&
                view.layer == layer && layer.contents == (__bridge id)surface)
                visible = 1;
        }
    }
    [window orderOut:nil];
    layer.contents = nil;
    return visible ? NULL : "no-visible-layer";
}

int main(void)
{
    @autoreleasepool {
        if (geteuid() == 0)
            return report("run-as-gui-user");
        static uint8_t pixels[TVK_BYTES];
        if (!load_frame(pixels))
            return report("build/triangle.rgba");
        NSDictionary *props = @{
            (__bridge id)kIOSurfaceWidth: @(TVK_SIDE),
            (__bridge id)kIOSurfaceHeight: @(TVK_SIDE),
            (__bridge id)kIOSurfaceBytesPerElement: @4,
            (__bridge id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')
        };
        IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
        if (!surface)
            return report("surface-create");
        const char *error = fill_surface(surface, pixels);
        if (!error)
            error = show(surface);
        CFRelease(surface);
        return report(error);
    }
}

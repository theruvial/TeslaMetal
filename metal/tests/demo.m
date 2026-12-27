/* SPDX-License-Identifier: MIT
 * Use only Metal for rendering. The host application supplies the window
 * surface, as it would for a CAMetalLayer-backed renderer. */
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <mach/mach.h>
#include <unistd.h>
#include "render.h"

extern CALayer *create_surface(id<MTLDevice> device);
extern id<CAMetalDrawable> acquire(CALayer *layer,unsigned width,unsigned height);
#define NEED(expr,op) do { if (!(expr)) { printf("{\"first_error\":\"%s\"}\n",op); return 1; } } while (0)

static unsigned long long resident(void)
{
    mach_task_basic_info_data_t m;
    mach_msg_type_number_t n=MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&m,&n)) return 0;
    return m.resident_size;
}

static int capture(id<MTLTexture> texture,const char *name,unsigned w,unsigned h)
{
    size_t n=(size_t)w*h;
    unsigned char *bytes=calloc(n,4);
    if (!bytes) return 0;
    [texture getBytes:bytes bytesPerRow:w*4 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
    for (size_t i=0;i<n;i++) {
        unsigned char b=bytes[i*4];
        bytes[i*4]=bytes[i*4+2];
        bytes[i*4+2]=b;
        if (!bytes[i*4+3]) { free(bytes); return 0; }
    }
    FILE *file=fopen(name,"wbx");
    int written=file && fwrite(bytes,4,n,file)==n;
    if (file && fclose(file)) written=0;
    free(bytes);
    return written;
}

int main(int argc,char **argv)
{
    @autoreleasepool {
        struct options opt;
        NEED(options(&opt,argc,argv),"usage tvk-metal-cube [--seconds N] [--size WxH] [--capture FILE] [--fps N] [--resize-test] [--soak]");
        NEED(geteuid()==0,"run as root in GUI session");
        setenv("TVK_METAL_TIMING","1",0);
        NSApplication *app=[NSApplication sharedApplication];
        NEED([app setActivationPolicy:NSApplicationActivationPolicyRegular],"activation");
        [app finishLaunching];
        id<MTLDevice> d=MTLCreateSystemDefaultDevice();
        NEED(d,"device - run with interposer");
        id<MTLCommandQueue> q=[d newCommandQueue];
        id<MTLRenderPipelineState> p=pipeline(d,MTLPixelFormatBGRA8Unorm,1,0,0);
        id<MTLDepthStencilState> z=depth_state(d);
        struct scene scene;
        geometry(&scene);
        id<MTLBuffer> vb=shared(d,scene.vertices,sizeof scene.vertices);
        id<MTLBuffer> ib=shared(d,scene.indices,sizeof scene.indices);
        NEED(p && q && z && vb && ib,"resources");

        NSRect rect=NSMakeRect(0,0,opt.w,opt.h);
        NSWindow *window=[[NSWindow alloc] initWithContentRect:rect
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        NSView *view=[[NSView alloc] initWithFrame:rect];
        CALayer *layer=create_surface(d);
        NEED(window && view && layer,"window");
        window.releasedWhenClosed=NO;
        window.title=@"TVKGPU   /   Metal cube";
        window.contentView=view;
        layer.frame=view.bounds;
        view.layer=layer;
        view.wantsLayer=YES;
        [window center];
        [window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        [CATransaction flush];
        NEED(window.isVisible,"desktop");

        id<MTLTexture> depth=nil;
        unsigned frames=0,resizes=0;
        unsigned long long initial=resident();
        double start=CACurrentMediaTime(),due=start,sample=10;
        while (window.isVisible) @autoreleasepool {
            double now=CACurrentMediaTime();
            if (opt.soak && sample_due(now-start,&sample)) {
                printf("{\"soak_s\":%.3f,\"frames\":%u,\"rss_start\":%llu,\"rss_bytes\":%llu}\n",
                       now-start,frames,initial,resident());
                fflush(stdout);
            }
            if (now-start>=opt.seconds) break;
            for (int i=0;i<32 && window.isVisible;i++) {
                NSEvent *event=[app nextEventMatchingMask:NSEventMaskAny
                    untilDate:[NSDate dateWithTimeIntervalSinceNow:0]
                    inMode:NSDefaultRunLoopMode dequeue:YES];
                if (!event) break;
                [app sendEvent:event];
            }
            [app updateWindows];
            if (!window.isVisible) break;
            now=CACurrentMediaTime();
            if (now<due) { usleep((unsigned)fmin(10000,(due-now)*1e6+1)); continue; }
            int checking=opt.resize && frames && resizes<N_RESIZES;
            struct dimensions size={0};
            if (checking) {
                size=script[resizes];
                if (depth.width==size.w && depth.height==size.h) size=(struct dimensions){480,320};
                [window setContentSize:NSMakeSize(size.w,size.h)];
                [app updateWindows];
                [CATransaction flush];
            }
            unsigned w=view.bounds.size.width,h=view.bounds.size.height;
            NEED(!checking || (w==size.w && h==size.h),"resize");
            if (!w || !h) { usleep(10000); continue; }
            if (!depth || depth.width!=w || depth.height!=h) {
                depth=nil;
                depth=image2d(d,MTLPixelFormatDepth32Float,w,h,MTLTextureUsageRenderTarget);
                NEED(depth,"depth");
            }
            id<CAMetalDrawable> drawable=acquire(layer,w,h);
            id<MTLTexture> color=drawable.texture;
            NEED(color && color.width==w && color.height==h,"drawable");
            id<MTLCommandBuffer> cmd=[q commandBuffer];
            MTLRenderPassDescriptor *rp=pass(color,depth);
            rp.colorAttachments[0].clearColor=MTLClearColorMake(.025,.035,.065,1);
            id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
            NEED(e,"encoder");
            [e setRenderPipelineState:p];
            draw_cube(e,vb,ib,z,w,h,now-start,1);
            [e endEncoding];
            [cmd presentDrawable:drawable];
            NEED(submit(cmd),"submit");
            frames++;
            if (opt.capture) {
                NEED(capture(color,opt.capture,w,h),"capture");
                opt.capture=NULL;
            }
            if (checking) {
                printf("{\"resize\":%u,\"width\":%u,\"height\":%u,\"frame\":%u}\n",
                       ++resizes,w,h,frames);
                fflush(stdout);
            }
            due=next_frame(due,CACurrentMediaTime(),opt.fps);
        }
        double elapsed=CACurrentMediaTime()-start;
        NEED(frames && !opt.capture && (!opt.resize || resizes==N_RESIZES),"incomplete run");
        printf("{\"frames\":%u,\"elapsed_ms\":%.3f,\"fps\":%.3f,\"fps_limit\":%u,"
               "\"resizes\":%u,\"rss_start\":%llu,\"rss_end\":%llu,\"first_error\":null}\n",
               frames,1000*elapsed,frames/elapsed,opt.fps,resizes,initial,resident());
        [window orderOut:nil];
    }
    return 0;
}

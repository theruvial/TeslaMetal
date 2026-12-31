// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// The 2026-12-24 refusal crash requires keeping a pre-init object alive.
// Based on NullMoth Systems' NVMTLDevice.m (2026), GPL-3.0-only.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
#import <IOKit/IOKitLib.h>
#import <objc/runtime.h>
#import <os/log.h>
#import <stdlib.h>
#import <libproc.h>
#import <unistd.h>
#import <string.h>
#import <dlfcn.h>
#import <objc/message.h>
#import "../Gate.h"

extern void TVKInstallAnswers(Class device);
extern NSMethodSignature *TVKSignature(id receiver, SEL selector);
extern void TVKZeroInvocation(id receiver, NSInvocation *call);

static void trace(SEL sel) {
    static unsigned lines;
    if (sel && __atomic_load_n(&lines, __ATOMIC_RELAXED) < 64 &&
        __atomic_fetch_add(&lines, 1u, __ATOMIC_RELAXED) < 64)
        os_log(OS_LOG_DEFAULT, "TVKAccelMetal process=%{public}s selector=%{public}s",
               getprogname() ?: "?", sel_getName(sel));
}

static id refuse(id obj) {
    (void)CFBridgingRetain(obj);
    os_log(OS_LOG_DEFAULT, "TVKAccelMetal refused before super");
    return nil;
}

static BOOL allowed(io_service_t port) {
    if (!port) return NO;
    id on = CFBridgingRelease(IORegistryEntryCreateCFProperty(
        port, CFSTR("TVKDesktop"), kCFAllocatorDefault, 0));
    int desktop = [on isEqual:@YES];
    int sharing=0;
    if (!tvkProbe(getprogname(),desktop)) {
        if (!tvkProbeShared(getprogname(),desktop,1)) return NO;
        io_service_t gpu=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("TVKGPU"));
        if (!gpu) return NO;
        CFTypeRef flag=IORegistryEntryCreateCFProperty(gpu,CFSTR("TVKShare"),kCFAllocatorDefault,0);
        sharing=flag==kCFBooleanTrue;
        if (flag) CFRelease(flag);
        IOObjectRelease(gpu);
        if (!sharing) return NO;
    }
    char path[PROC_PIDPATHINFO_MAXSIZE] = {};
    if (proc_pidpath(getpid(), path, sizeof path) <= 0) return NO;
    const char *leaf = strrchr(path, '/');
    if (!leaf || !tvkProbeShared(leaf + 1, desktop,sharing) || (sharing && !tvkEqual(leaf+1,getprogname())) || !IOObjectConformsTo(port, "TVKAccel")) return NO;
    id cls = CFBridgingRelease(IORegistryEntryCreateCFProperty(
        port, CFSTR("MetalPluginClassName"), kCFAllocatorDefault, 0));
    return [cls isEqual:@"TVKAccelDevice"];
}

@interface MTLIOAccelDevice : NSObject
- (instancetype)initWithAcceleratorPort:(mach_port_t)port;
- (uint64_t)registryID;
- (BOOL)isLowPower;
- (BOOL)isHeadless;
- (BOOL)isRemovable;
@end

// Metal asserts on the protocol when it adds a device (seen 2026-12-28).
@protocol MTLDeviceSPI <NSObject>
@end
@interface TVKAccelDevice : MTLIOAccelDevice <MTLDevice, MTLDeviceSPI>
@end

// The TVK Metal layer does the work. Apple's base class answers many of the same
// calls itself, so every method the layer implements is overridden here and sent
// on. Identity (port, registryID) stays with Apple's class.
static id<MTLDevice> inner;
static void (*panelStore)(void);
static void (*setFace)(id<MTLDevice>);
extern void tvkInstallConstants(Class);
static void openLayer(Class cls) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        id<MTLDevice> (*create)(void) = dlsym(RTLD_DEFAULT, "TVKMetalCreateDevice");
        panelStore = dlsym(RTLD_DEFAULT, "TVKMetalDelayPanelSchedule");
        setFace = dlsym(RTLD_DEFAULT, "TVKMetalSetPublicDevice");
        if (!create) {
            void *lib = dlopen("/Library/GPUBundles/tvk/libTVKMetal.dylib", RTLD_NOW | RTLD_LOCAL);
            if (!lib) os_log(OS_LOG_DEFAULT, "TVKAccelMetal layer: %{public}s", dlerror());
            create = lib ? dlsym(lib, "TVKMetalCreateDevice") : NULL;
            panelStore = lib ? dlsym(lib, "TVKMetalDelayPanelSchedule") : NULL;
            setFace = lib ? dlsym(lib, "TVKMetalSetPublicDevice") : NULL;
        }
        inner = create ? create() : nil;
        os_log(OS_LOG_DEFAULT, "TVKAccelMetal layer ready=%d", inner != nil);
        if (!inner) { TVKInstallAnswers(cls); return; }
        unsigned count = 0;
        Method *list = class_copyMethodList(object_getClass(inner), &count);
        for (unsigned i = 0; i < count; ++i) {
            SEL sel = method_getName(list[i]);
            const char *types = method_getTypeEncoding(list[i]);
            if (sel_getName(sel)[0] == '.' || sel_isEqual(sel, sel_registerName("dealloc"))) continue;
            NSUInteger size = 0;
            NSGetSizeAndAlignment(types, &size, NULL);
            IMP to = types[0] == '{' && size > 16 ? (IMP)_objc_msgForward_stret : (IMP)_objc_msgForward;
            class_addMethod(cls, sel, to, types); // keeps what this class defines itself
        }
        free(list);
        tvkInstallConstants(objc_getClass("TVLibrary"));
        TVKInstallAnswers(cls); // After forwarding so real layer methods win.
    });
}

@implementation TVKAccelDevice
- (id)forwardingTargetForSelector:(SEL)sel {
    if ([(id)inner respondsToSelector:sel]) return inner;
    return nil;
}
// While a new shader is being built, Core Animation draws with one "generic" shader that can do everything. Ours
// is 15,123 instructions, takes 20 s to build, and on 2026-12-30 the shapes drawn meanwhile were missing: button
// fills, titles, Dock icons. A window drawn only once kept the holes. With this set it should wait for the right shader
// (the name comes from github.com/x86sim/x86sim/pull/886). Set before any device exists. A value already there wins.
+ (void)load {
    trace(_cmd);
    if (!tvkEqual(getprogname(), "WindowServer")) return;
    setenv("CA_DISABLE_GENERIC_SHADERS", "1", 0);
    setenv("TVK_LAZY_STORE", "1", 0); // metal/Lazy.inc: pictures that are never shown stay on the chip
}
- (instancetype)init { trace(_cmd); return refuse(self); }
- (instancetype)initWithAcceleratorPort:(mach_port_t)port {
    trace(_cmd);
    if (!allowed(port)) return refuse(self);
    if (tvkEqual(getprogname(), "WindowServer")) {
        id late = CFBridgingRelease(IORegistryEntryCreateCFProperty(
            port, CFSTR("TVKShowLate"), kCFAllocatorDefault, 0));
        if ([late isEqual:@YES]) setenv("TVK_SHOW_LATE", "1", 0);
    }
    openLayer([TVKAccelDevice class]);
    // The probe may look at a device that cannot draw. Nothing else may.
    if (!inner && !tvkEqual(getprogname(), "tvkaccelprobe")) return refuse(self);
    os_log(OS_LOG_DEFAULT, "TVKAccelMetal passing accelerator port %u to super", port);
    self = [super initWithAcceleratorPort:port];
    os_log(OS_LOG_DEFAULT, "TVKAccelMetal super succeeded=%d", self != nil);
    if (self && setFace) setFace(self);
    if (self && tvkEqual(getprogname(), "WindowServer")) {
        id delay = CFBridgingRelease(IORegistryEntryCreateCFProperty(
            port, CFSTR("TVKPanelStore"), kCFAllocatorDefault, 0));
        if ([delay isEqual:@YES]) {
            if (panelStore) panelStore();
            os_log(OS_LOG_DEFAULT, "TVKAccelMetal staged panel delay=%d", panelStore != NULL);
        }
    }
    return self;
}
- (NSString *)name { trace(_cmd); return inner ? inner.name : @"TVKAccel discovery probe"; }
- (uint64_t)registryID { trace(_cmd); return [super registryID]; }
- (BOOL)isLowPower { trace(_cmd); return [super isLowPower]; }
- (BOOL)isHeadless {
    trace(_cmd);
    BOOL headless = [super isHeadless];
    static unsigned said; // the value decides whether WindowServer uses us for a screen
    if (__atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 4)
        os_log(OS_LOG_DEFAULT, "TVKAccelMetal process=%{public}s isHeadless=%d", getprogname() ?: "?", headless);
    return headless;
}
- (BOOL)isRemovable { trace(_cmd); return [super isRemovable]; }
// Metal reads these while filling its limits table. 10000 is the lowest macOS
// feature set; the 320M must not promise more until each limit is checked.
- (NSUInteger)featureProfile { trace(_cmd); return 10000; }
- (NSUInteger)doubleFPConfig { trace(_cmd); return 0; }
- (NSUInteger)halfFPConfig { trace(_cmd); return 0; }
- (BOOL)metalAssertionsEnabled { trace(_cmd); return NO; }
- (BOOL)supportsFamily:(MTLGPUFamily)family { trace(_cmd); (void)family; return NO; }
- (BOOL)supportsFeatureSet:(MTLFeatureSet)set { trace(_cmd); return set == 10000; }
// Which pictures WindowServer draws into: the screen's buffers must be among them.
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d iosurface:(IOSurfaceRef)s plane:(NSUInteger)plane {
    id<MTLTexture> t = [inner newTextureWithDescriptor:d iosurface:s plane:plane];
    if (d.width >= 640) os_log(OS_LOG_DEFAULT, "TVKAccelMetal picture 0x%x %lux%lu format %lu usage %lu code 0x%x made=%d",
        s ? IOSurfaceGetID(s) : 0, (unsigned long)d.width, (unsigned long)d.height, (unsigned long)d.pixelFormat,
        (unsigned long)d.usage, s ? IOSurfaceGetPixelFormat(s) : 0, t != nil);
    return t;
}
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d {
    id<MTLTexture> t = [inner newTextureWithDescriptor:d];
    if (d.width >= 640) os_log(OS_LOG_DEFAULT, "TVKAccelMetal texture %lux%lu format %lu usage %lu made=%d",
        (unsigned long)d.width, (unsigned long)d.height, (unsigned long)d.pixelFormat, (unsigned long)d.usage, t != nil);
    return t;
}
- (BOOL)respondsToSelector:(SEL)sel {
    trace(sel);
    return [super respondsToSelector:sel];
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)sel {
    return TVKSignature(self, sel);
}
- (void)forwardInvocation:(NSInvocation *)call {
    TVKZeroInvocation(self, call);
}
@end

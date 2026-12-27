// SPDX-License-Identifier: MIT
// No constructor or driver registration. Only dyld injection opts a process in.
//
// 2026-12-27: dyld rebinds these calls in every image of the process,
// including Apple's own frameworks. Those would get a device that lacks what
// they expect from a real one, so callers under the system directories keep the
// system's answer. Programs we launch live elsewhere.
#import "TVKMetal.h"
#include <dlfcn.h>
#include <string.h>
static BOOL fromSystem(const void *caller){
    Dl_info info;
    return dladdr(caller,&info)&&info.dli_fname&&
        (!strncmp(info.dli_fname,"/System/",8)||!strncmp(info.dli_fname,"/usr/lib/",9));
}
static id<MTLDevice> defaultDevice(void) __attribute__((ns_returns_retained));
static id<MTLDevice> defaultDevice(void){
    if(fromSystem(__builtin_return_address(0)))return MTLCreateSystemDefaultDevice();
    return TVKMetalCreateDevice();
}
static NSArray<id<MTLDevice>> *allDevices(void) __attribute__((ns_returns_retained));
static NSArray<id<MTLDevice>> *allDevices(void){
    if(fromSystem(__builtin_return_address(0)))return MTLCopyAllDevices();
    id<MTLDevice> d=TVKMetalCreateDevice();
    return d?@[d]:@[];
}
__attribute__((used,section("__DATA,__interpose")))
static const struct { const void *replacement,*original; } hooks[]={
    {(const void *)defaultDevice,(const void *)MTLCreateSystemDefaultDevice},
    {(const void *)allDevices,(const void *)MTLCopyAllDevices}
};

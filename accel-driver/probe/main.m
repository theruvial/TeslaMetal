// Preserve the discovery result. Never load the bundle directly or create work.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOKit/IOKitLib.h>
#import <objc/runtime.h>
#import <stdio.h>

int main(void) {
    @autoreleasepool {
        io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault,
                                                           IOServiceMatching("TVKAccel"));
        uint64_t entry = 0;
        if (service && IORegistryEntryGetRegistryEntryID(service, &entry) != KERN_SUCCESS)
            entry = 0;
        printf("TVKAccel service=%s registryID=%llu\n", service ? "yes" : "no",
               (unsigned long long)entry);
        fflush(stdout);
        NSArray<id<MTLDevice>> *devices = MTLCopyAllDevices();
        Class plugin = objc_lookUpClass("TVKAccelDevice");
        printf("TVKAccelDevice loaded=%s devices=%lu\n", plugin ? "yes" : "no",
               (unsigned long)devices.count);
        BOOL matched = NO;
        for (id<MTLDevice> device in devices) {
            BOOL answers = [device respondsToSelector:NSSelectorFromString(@"acceleratorPort")];
            uint64_t ident = device.registryID;
            printf("name=%s class=%s registryID=%llu acceleratorPort=%s "
                   "isLowPower=%d isHeadless=%d isRemovable=%d\n",
                   device.name.UTF8String ?: "(nil)", object_getClassName(device),
                   (unsigned long long)ident, answers ? "yes" : "no",
                   device.isLowPower, device.isHeadless, device.isRemovable);
            if (entry && ident == entry && plugin && [device isKindOfClass:plugin] && answers)
                matched = YES;
        }
        if (service) IOObjectRelease(service);
        return matched ? 0 : entry ? 2 : 1;
    }
}

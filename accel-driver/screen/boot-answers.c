// What the public display calls say today. Reads only. SPDX-License-Identifier: GPL-3.0-only
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
int main(void) {
    CGDirectDisplayID d = CGMainDisplayID();
    printf("display %u builtin %d vendor 0x%x model 0x%x serial 0x%x unit %u\n", d, CGDisplayIsBuiltin(d),
           CGDisplayVendorNumber(d), CGDisplayModelNumber(d), CGDisplaySerialNumber(d), CGDisplayUnitNumber(d));
    printf("pixels %zux%zu size %.1fx%.1f mm gamma entries %u\n", CGDisplayPixelsWide(d), CGDisplayPixelsHigh(d),
           CGDisplayScreenSize(d).width, CGDisplayScreenSize(d).height, CGDisplayGammaTableCapacity(d));
    CFArrayRef all = CGDisplayCopyAllDisplayModes(d, NULL);
    CGDisplayModeRef now = CGDisplayCopyDisplayMode(d);
    for (CFIndex i = -1; all && i < CFArrayGetCount(all); ++i) {
        CGDisplayModeRef m = i < 0 ? now : (CGDisplayModeRef)CFArrayGetValueAtIndex(all, i);
        if (!m) continue;
        printf("%s %zux%zu refresh %.3f ioflags 0x%x id %d\n", i < 0 ? "current" : "mode", CGDisplayModeGetPixelWidth(m),
               CGDisplayModeGetPixelHeight(m), CGDisplayModeGetRefreshRate(m), CGDisplayModeGetIOFlags(m),
               CGDisplayModeGetIODisplayModeID(m));
    }
    return 0;
}

// tvkacceldesktop on|off: let WindowServer use the accelerator until the next restart.
// tvkacceldesktop pipe: connect the screen (needs tvkaccelpipe; lasts until a restart).
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    int pipe = argc == 2 && !strcmp(argv[1], "pipe");
    int on = pipe || (argc == 2 && !strcmp(argv[1], "on"));
    if (!on && (argc != 2 || strcmp(argv[1], "off"))) { fprintf(stderr, "usage: sudo tvkacceldesktop on|off|pipe\n"); return 2; }
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("TVKAccel"));
    if (!s) { fprintf(stderr, "no accelerator\n"); return 1; }
    const void *k = pipe ? CFSTR("TVKPipe") : CFSTR("TVKDesktop"), *v = on ? kCFBooleanTrue : kCFBooleanFalse;
    CFDictionaryRef d = CFDictionaryCreate(NULL, &k, &v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    kern_return_t r = IORegistryEntrySetCFProperties(s, d);
    printf("%s %s: 0x%x\n", pipe ? "screen" : "desktop", argv[1], r);
    return r ? 1 : 0;
}

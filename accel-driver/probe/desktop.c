// tvkacceldesktop on|off: let WindowServer use the accelerator until the next restart.
// tvkacceldesktop fill|nofill: put the newest frame into each buffer WindowServer locks, or don't (to compare).
// tvkacceldesktop beam|nobeam: let each copy to the panel wait for the right moment in the refresh, or not.
// tvkacceldesktop trace N: describe the next N frames in the kernel log.
// tvkacceldesktop pipe: connect the screen (needs tvkaccelpipe; lasts until a restart).
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    int trial = argc == 2 && !strcmp(argv[1], "pipeonce") ? 1 :
                argc == 2 && !strcmp(argv[1], "machineonce") ? 2 :
                argc == 2 && !strcmp(argv[1], "cancel") ? 0 : -1;
    int pipe = argc == 2 && !strcmp(argv[1], "pipe");
    int fill = argc == 2 && (!strcmp(argv[1], "fill") || !strcmp(argv[1], "nofill"));
    int beam = argc == 2 && (!strcmp(argv[1], "beam") || !strcmp(argv[1], "nobeam"));
    int on = pipe || (argc == 2 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "fill") || !strcmp(argv[1], "beam")));
    if (trial < 0 && !on && !fill && !beam && !(argc == 3 && !strcmp(argv[1], "trace") && atoi(argv[2]) > 0) && (argc != 2 || strcmp(argv[1], "off"))) { fprintf(stderr, "usage: sudo tvkacceldesktop on|off|pipe|fill|nofill|beam|nobeam|pipeonce|machineonce|cancel|trace N\n"); return 2; }
    int trace = argc == 3 && !strcmp(argv[1], "trace") ? atoi(argv[2]) : 0;
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("TVKAccel"));
    if (!s) { fprintf(stderr, "no accelerator\n"); return 1; }
    const void *k = pipe ? CFSTR("TVKPipe") : beam ? CFSTR("TVKBeam") : fill ? CFSTR("TVKForward") : CFSTR("TVKDesktop"), *v = on ? kCFBooleanTrue : kCFBooleanFalse;
    if (trial >= 0) {
        k = CFSTR("TVKPanelTrial");
        v = CFNumberCreate(NULL, kCFNumberIntType, &trial);
        if (!v) return 1;
    }
    if (trace) { k = CFSTR("TVKTrace"); v = CFNumberCreate(NULL, kCFNumberIntType, &trace); }
    CFDictionaryRef d = CFDictionaryCreate(NULL, &k, &v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    kern_return_t r = IORegistryEntrySetCFProperties(s, d);
    printf("%s %s: 0x%x\n", pipe ? "screen" : beam ? "beam" : fill ? "buffers" : trace ? "trace" : "desktop", argv[1], r);
    return r ? 1 : 0;
}

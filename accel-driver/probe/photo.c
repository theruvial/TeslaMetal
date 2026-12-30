// tvkphoto OUT.bgra: what the panel really shows, 1280x800 BGRA, 5120 bytes a row. Root only.
// macOS's screenshots are taken before our copy to the panel, so they looked clean while the panel was wrong (2026-12-30).
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    enum { SIZE = 1280 * 800 * 4 };
    if (argc != 2) { fprintf(stderr, "usage: sudo tvkphoto OUT.bgra\n"); return 2; }
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("TVKAccel"));
    if (!s) { fprintf(stderr, "no accelerator\n"); return 1; }
    void *p = malloc(SIZE);
    if (!p) return 1;
    memset(p, 0, SIZE);
    long long at = (long long)p;
    const void *k = CFSTR("TVKPhoto"), *v = CFNumberCreate(NULL, kCFNumberLongLongType, &at);
    CFDictionaryRef d = CFDictionaryCreate(NULL, &k, &v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    kern_return_t r = IORegistryEntrySetCFProperties(s, d);
    if (r) { fprintf(stderr, "photo: 0x%x\n", r); return 1; }
    FILE *f = fopen(argv[1], "wb");
    if (!f || fwrite(p, 1, SIZE, f) != SIZE || fclose(f)) { perror(argv[1]); return 1; }
    return 0;
}

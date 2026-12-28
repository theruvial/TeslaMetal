// Only the public backend API crosses from this client to the separate TVK1 build.
#include "tvk_platform.h"
#include <stdio.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include "fake_sdk.h"
extern int start_trial(void);
extern int finish_trial(void);
static uint8_t pci[] = {0xde,0x10,0xa0,0x08,0,0,1,0,0};
uint32_t mach_task_self(void) { return 99; }
void *IOServiceMatching(const char *s) { return strcmp(s,"TVKGPU") ? NULL : pci; }
int IOServiceGetMatchingServices(uint32_t p,void *d,uint32_t *it) { *it = 22; return d != pci; }
uint32_t IOIteratorNext(uint32_t it) { static int seen; return seen++ ? 0 : 17; }
int IORegistryEntryGetRegistryEntryID(uint32_t s,uint64_t *id) { *id = 15; return s != 17; }
const void *IORegistryEntryCreateCFProperty(uint32_t s,const char *k,void *a,uint32_t n) {
    return strcmp(k,"TVKPCI") ? NULL : pci;
}
unsigned CFGetTypeID(const void *d) { return d == pci; }
unsigned CFDataGetTypeID(void) { return 1; }
long CFDataGetLength(const void *d) { return sizeof pci; }
const uint8_t *CFDataGetBytePtr(const void *d) { return d; }
void CFRelease(const void *d) {}
int IOObjectRelease(uint32_t o) { return 0; }
int IOServiceOpen(uint32_t s,uint32_t t,uint32_t n,uint32_t *p) {
    *p = 42;
    return s != 17 || t != 99 || n || start_trial();
}
int IOServiceClose(uint32_t port) { assert(port == 42 && !finish_trial()); return 0; }
uint64_t clock_gettime_nsec_np(int clock) {
    static uint64_t ticks;
    return ticks += 10000000000ull;
}
int main(void) {
    tvk_dev_t fd;
    assert(!tvk_platform_open("tvk:000000000000000f", &fd));
    uint64_t bytes;
    assert(!tvk_platform_getparam(fd, TVK_PARAM_FB_SIZE, &bytes) && bytes == 15*1024*1024);
    bytes = UINT64_MAX;
#ifdef TVK_CURRENT_KERNEL
    assert(!tvk_platform_getparam(fd, TVK_PARAM_SYSTEM_SIZE, &bytes) && !bytes);
#else
    assert(tvk_platform_getparam(fd, TVK_PARAM_SYSTEM_SIZE, &bytes)==-EINVAL && !bytes);
#endif
    struct tvk_channel channel;
    struct tvk_bo src, dst;
    assert(!tvk_channel_new(fd, &channel));
    assert(!tvk_bo_new(fd, 4096, 4096, TVK_DOMAIN_GART, 0, 0, &src));
    assert(!tvk_bo_new(fd, 4096, 4096, TVK_DOMAIN_VRAM, 0, 0, &dst));
    assert(!tvk_bo_map(fd, &src) && !tvk_bo_map(fd, &dst));
    struct tvk_push_entry push = { &src, 0, 640 * 4 };
    struct tvk_submit_bo output = { &dst, true };
    for (unsigned f = 1; f <= 32; f++) {
        // Halfway through, use a private read-only swap image mapping.
        if (f == 17) {
            tvk_bo_unmap(&dst);
            assert(!tvk_bo_map_read(fd, &dst));
            assert(tvk_bo_map(fd, &dst) != 0);
        }
        if (!src.map) assert(!tvk_bo_map(fd, &src));
        uint32_t *s = src.map, *d = dst.map;
        for (unsigned i = 0; i < 640; ++i) s[i] = f * 65536 + i;
        // Every other frame, publish CPU writes by unmapping before PUT.
        if (f & 1) {
            tvk_bo_unmap(&src);
            assert(!src.map);
        }
        assert(!tvk_channel_submit(&channel, &push, 1, &output, 1));
        if (f <= 16) d[1023] = f;
        assert(!tvk_bo_wait(fd, &dst, false, false));
        for (unsigned i = 0; i < 640; ++i) assert(d[i] == f * 65536 + i);
        assert(d[640] == 0 && d[1023] == (f <= 16 ? f : 16));
    }
    tvk_bo_free(fd, &src);
    tvk_bo_free(fd, &dst);
    tvk_channel_free(&channel);
    assert(!src.handle && !dst.handle && !channel.id);
    tvk_platform_close(fd);
}

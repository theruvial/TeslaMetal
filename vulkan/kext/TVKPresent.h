// Kernel to kernel only: the accelerator asks the chip driver to copy a finished picture into one of the
// pictures the screen can be switched to. All pointers are borrowed for this synchronous call.
#ifndef TVK_PRESENT_H
#define TVK_PRESENT_H
#include <stdint.h>
struct TVKPresent {
    uint32_t size, action, surface, seed, stride, slot;
    void *identity; // the surface's memory descriptor
};
enum { TVK_PRESENT_SHOW = 1, // copy into slot
       TVK_PRESENT_CPU,      // the processor will read this surface: bring its memory up to date
       TVK_PRESENT_CLOSE };  // the same for every surface
enum { TVK_PRESENT_BASE = 0x1000000, TVK_PRESENT_BYTES = 0x640000, TVK_PRESENT_SLOTS = 4 };
#endif

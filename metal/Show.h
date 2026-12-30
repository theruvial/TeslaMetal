// SPDX-License-Identifier: MIT
// Keep lazy IOSurface ownership rules testable without an Objective-C runtime.
// A fresh external seed means normal memory wins even if our timer still owes it.
#ifndef TVK_METAL_SHOW_H
#define TVK_METAL_SHOW_H
#include <stdint.h>
static inline int tvShowMustStore(int owed,int valid,uint32_t saved,uint32_t current){
    return owed&&valid&&saved==current;
}
// CPU access and aliases are barriers even with an unchanged seed. Only the
// same root texture can safely keep using the tiled mirror directly.
static inline int tvShowNeedsBarrier(int reader,int same,int valid,uint32_t saved,uint32_t current){
    return reader||!same||!valid||saved!=current;
}
#endif

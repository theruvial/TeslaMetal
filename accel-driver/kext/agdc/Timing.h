// The timing we report for the built-in panel. The firmware set the real one and
// we neither read nor change it: this is a standard reduced-blanking 60 Hz timing
// for the same picture size, so WindowServer gets a consistent answer.
#pragma once
#include "nvrm-agdc-k5.h"

// All zero, which nvk5_answer refuses, when the size makes no sense.
static inline void tvkTiming(uint32_t *t, uint32_t w, uint32_t h) {
    for (unsigned i = 0; i < NVK5_TIMING_WORDS; ++i) t[i] = 0;
    if (w < 640 || h < 480 || w > 8192 || h > 8192) return;
    t[NVK5_T_TAG] = NVK5_TIMING_TAG;
    t[NVK5_T_HVIS] = w;
    t[NVK5_T_HSS] = w + 48;
    t[NVK5_T_HSE] = w + 80;
    t[NVK5_T_HTOT] = w + 160;
    t[NVK5_T_VVIS] = h;
    t[NVK5_T_VSS] = h + 3;
    t[NVK5_T_VSE] = h + 9;
    t[NVK5_T_VTOT] = h + 23;
    t[NVK5_T_PCLK] = (w + 160) * (h + 23) * 60;
    t[NVK5_T_REFRESH_MHZ] = 60000;
    t[NVK5_T_HSYNCPOS] = 1;
}

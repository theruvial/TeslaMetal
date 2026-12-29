// Whether one finished frame may be copied onto the boot picture. No I/O, so the
// PC tests run the same code the kext runs.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#define TVK_BGRA 0x42475241u // 'BGRA'

// nullptr when the copy is safe, otherwise the reason for the log. Sizes must be
// equal: we never scale, and never change the screen mode to fit a frame.
static inline const char *tvkFrameProblem(unsigned format,
        unsigned long long w, unsigned long long h, unsigned long long pitch, unsigned long long bytes,
        unsigned long long dw, unsigned long long dh, unsigned long long dpitch,
        unsigned long long dbits, unsigned long long dbytes) {
    if (format != TVK_BGRA) return "source is not BGRA";
    if (dbits != 32) return "screen is not 32 bits a pixel";
    if (!w || !h || w > 16384 || h > 16384) return "bad source size";
    if (w != dw || h != dh) return "source and screen sizes differ";
    if (pitch < 4 * w || pitch > 65536 || dpitch < 4 * w || dpitch > 65536) return "bad row pitch";
    if ((h - 1) * pitch + 4 * w > bytes) return "source memory is too short";
    if ((h - 1) * dpitch + 4 * w > dbytes) return "screen memory is too short";
    return nullptr;
}

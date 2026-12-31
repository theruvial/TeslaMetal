// CoreGraphics' table (floats 0..1) as the words TVKScreen takes: red, green, blue, 256 each, 14 bits. Pure; the login
// program and the PC test use it. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { TVK_FOLLOW_ENTRIES = 256, TVK_FOLLOW_WORDS = 3 * TVK_FOLLOW_ENTRIES, TVK_FOLLOW_FULL = 16383 };

// count entries per channel, spread over 256. False for a table too short to mean anything.
static inline bool tvkFollowTable(const float *red, const float *green, const float *blue, unsigned count, uint16_t *out) {
    if (!red || !green || !blue || !out || count < 2) return false;
    const float *in[3] = { red, green, blue };
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < TVK_FOLLOW_ENTRIES; ++i) {
            const float at = (float)i * (float)(count - 1) / (float)(TVK_FOLLOW_ENTRIES - 1);
            const unsigned lo = (unsigned)at, hi = lo + 1 < count ? lo + 1 : lo;
            float v = in[c][lo] + (in[c][hi] - in[c][lo]) * (at - (float)lo);
            if (!(v > 0)) v = 0; // also not-a-number
            if (v > 1) v = 1;
            out[c * TVK_FOLLOW_ENTRIES + i] = (uint16_t)(v * TVK_FOLLOW_FULL + 0.5f);
        }
    return true;
}

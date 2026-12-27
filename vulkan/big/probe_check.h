/* What the quad path must leave in memory, apart from the code that draws it so
 * it can be tested on the host. The source is RGBA8; the destination has to
 * hold the same picture as B,G,R,A with every other byte untouched: row padding,
 * spare rows and the end of the allocation. SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define PROBE_UNTOUCHED 0xa5

/* Different in x, y and round, so flips, shifts, swaps and stale pictures show.
 * Alpha is not 255: the path must carry it, not invent it. */
static inline void probe_source(uint8_t rgba[4], unsigned x, unsigned y, unsigned round)
{
    rgba[0] = (uint8_t)(x + 11 * round);
    rgba[1] = (uint8_t)(y * 3 + 101 + round);
    rgba[2] = (uint8_t)(((x >> 8) | (y >> 8 << 4)) ^ (round * 37 + 200));
    rgba[3] = (uint8_t)(x + 5 * y + 17 * round);
}

/* Returns 0 and writes why when the destination is not exactly right. */
static inline int probe_matches(const uint8_t *dst, size_t bytes, size_t pitch,
                                unsigned w, unsigned h, unsigned round, char *why, size_t n)
{
    for (size_t i = 0; i < bytes; i++) {
        size_t y = i / pitch, x = i % pitch / 4, c = i % 4;
        uint8_t want = PROBE_UNTOUCHED;
        if (y < h && x < w) {
            uint8_t rgba[4];
            probe_source(rgba, (unsigned)x, (unsigned)y, round);
            want = c == 0 ? rgba[2] : c == 2 ? rgba[0] : rgba[c];
        }
        if (dst[i] != want) {
            snprintf(why, n, "%s byte at x %zu y %zu channel %zu: %02x, expected %02x (round %u)",
                     y < h && x < w ? "picture" : "guard", x, y, c, dst[i], want, round);
            return 0;
        }
    }
    return 1;
}

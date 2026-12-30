// Where a pixel lies in a picture the screen can show, which place may be drawn next, and when to switch. Pure, so
// tests run it on the PC. Layout of the test Mac's screen (0x610b24 = 0x8003): blocks of 64 bytes by 32 rows, 8192 bytes a row.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
// Inside a block the pixels' order was measured on the test Mac (2026-12-30, a window of noise, all 512 positions): the address
// bits take x and y in turns. Plain rows of 64 bytes, my first guess, scrambled the pointer.
static inline uint32_t tvkPlaceAt(unsigned x, unsigned y) { // 32-bit pixels
    const unsigned in = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 12) << 2 | (y & 28) << 4;
    return (y / 32) * 32 * 8192 + (x / 16) * 64 * 32 + in * 4;
}
// Four places: one on the screen, one waiting for the next refresh, one the screen has just left, one free. The panel may
// read the one it left for another refresh after a switch. Drawing into it at once tore the picture at 56 a second
// (2026-12-30, seen on the screen). -1 means the firmware's own picture or none.
static inline int tvkFreePlace(int showing, int queued, int left) {
    for (int p = 0; p < 4; ++p) if (p != showing && p != queued && p != left) return p;
    return -1; // not reachable: three are taken at most
}
enum { TVK_LEFT_NS = 18000000 }; // a refresh takes 16.7 ms
// Microseconds until the panel is between two pictures, 0 if it is now. Lines 43 to 842 are the picture, of about 908
// in 16.7 ms. The first blank lines are the best time; the last few are left out, a switch takes up to 0.15 ms.
static inline unsigned tvkUntilBlank(unsigned line) {
    const unsigned total = 908, last = 842, late = 30;
    if (line > last || line <= late) return 0;
    return (last + 1 - line) * 16667u / total;
}

// Is the picture on the panel where the chip's start needs it to be? Only the arithmetic, no I/O (Console.inc has that).
// Our own code, MIT like the rest of this kext. SPDX-License-Identifier: MIT
#pragma once

// Its display check can't resolve the panel's base address on the test Mac. Until now only a picture that changed at stolen
// memory + 0x10000 proved it. The console that the firmware handed over says the same without waiting for a change.
struct TVKConsole {
    unsigned long long base, width, height, row, depth;
    unsigned long long bar[2], barLength[2]; // BAR1 and BAR3, 0 when absent
};
enum { TVK_AT_NOWHERE, TVK_AT_STOLEN, TVK_AT_BAR1, TVK_AT_BAR3 };
#define TVK_CONSOLE_OFFSET 0x10000ull
#define TVK_CONSOLE_STOLEN 0xaf000000ull
#define TVK_CONSOLE_BYTES (8192ull * 800)

static inline int tvkConsoleAt(const struct TVKConsole *c, const char **why) {
    *why = "console mode is not 1280x800x32 with rows of 8192 bytes";
    if (c->width != 1280 || c->height != 800 || c->depth != 32 || c->row != 8192) return TVK_AT_NOWHERE;
    *why = 0;
    if (c->base == TVK_CONSOLE_STOLEN + TVK_CONSOLE_OFFSET) return TVK_AT_STOLEN;
    for (int i = 0; i < 2; ++i)
        if (c->bar[i] && c->base == c->bar[i] + TVK_CONSOLE_OFFSET &&
            c->barLength[i] >= TVK_CONSOLE_OFFSET + TVK_CONSOLE_BYTES) return i ? TVK_AT_BAR3 : TVK_AT_BAR1;
    *why = "console is not at stolen memory or a window of the card, plus 0x10000";
    return TVK_AT_NOWHERE;
}

// A window address goes through the card's own page table, so it alone doesn't say which memory is behind it. The
// window shows rows, the memory behind it blocks of 64 bytes by 4 << (storage & 15) rows. Pixel order inside a block:
// measured on the test Mac for storage 0x8003, and the same rule for other block heights.
static inline unsigned tvkBlockAt(unsigned x, unsigned y, unsigned storage) {
    const unsigned rows = 4u << (storage & 15), in = y % rows;
    return y / rows * rows * 8192 + x / 16 * 64 * rows +
           4 * ((x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 12) << 2 | (in & ~3u) << 4);
}
// The largest block is 32 groups of four rows (display.h refuses more too). The height comes unchecked from a register,
// and from 10 on tvkBlockAt would point past the mapped picture (review 2027-01-01).
static inline bool tvkStorageFits(unsigned storage) { return (storage & 15) <= 5; }
// 256 pixels in the middle of the screen, where the firmware and macOS draw their logo.
enum { TVK_LOOKS = 256 };
static inline unsigned tvkLookX(unsigned i) { return 517 + i % 16 * 17; }
static inline unsigned tvkLookY(unsigned i) { return 273 + i / 16 * 17; }
struct TVKLook { unsigned steady, same, colours; };
// before and after come from the memory, window from between the two: a pixel being drawn just then says nothing.
static inline void tvkLookAt(struct TVKLook *l, unsigned *first, unsigned before, unsigned window, unsigned after) {
    if ((before ^ after) & 0xffffff) return;
    if (!l->steady++) { *first = before; l->colours = 1; }
    else if ((before ^ *first) & 0xffffff) l->colours = 2;
    l->same += !((before ^ window) & 0xffffff);
}
// The top byte is no colour. One pixel in 64 may differ, for a picture that moves.
static inline int tvkLookFits(const struct TVKLook *l) {
    return l->steady >= TVK_LOOKS / 2 && l->same + l->steady / 64 >= l->steady;
}

// Strokes: parts of the screen that WindowServer paints through a small surface. For changes over a blurred area it
// shapes a surface to just the changed parts, draws them, pointer included, swaps, and at once shapes it to 1x1. What it
// painted must stay on the screen. We dropped those swaps, so old pointers stayed instead (2026-12-29, seen with a
// blurred test window). Laying the surface over the full frame was wrong too: when it shrank, the old picture came back.
// No I/O, so the PC tests run the same code the kext runs. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

// IOAccelBounds and IOAccelDeviceRegion of the public IOKit/graphics/IOAccelTypes.h: a count, the outer box, the parts.
struct TVKRect { int16_t x, y, w, h; };
enum { TVK_PARTS = 64 }; // most parts we keep; a region with more is refused, because showing its box would cover others
struct TVKRegion { unsigned count; TVKRect box, part[TVK_PARTS]; };

// False when the bytes are not a whole region. An empty one (1x1, as WindowServer leaves a surface) is count 0.
static inline bool tvkReadRegion(const void *from, unsigned long long bytes, TVKRegion *to) {
    to->count = 0;
    if (!from || bytes < 12) return false;
    auto p = static_cast<const uint8_t *>(from);
    uint32_t count;
    __builtin_memcpy(&count, p, 4);
    __builtin_memcpy(&to->box, p + 4, 8);
    if (count > TVK_PARTS || bytes < 12 + 8ull * count) return false;
    if (to->box.w <= 0 || to->box.h <= 0 || (to->box.w == 1 && to->box.h == 1)) return true;
    __builtin_memcpy(to->part, p + 12, 8 * count);
    to->count = count;
    return true;
}

// Whether a locked buffer of w by h holds the whole screen. Its size alone doesn't tell: a surface keeps the largest buffer
// it ever had, so after one large update even a 4x4 one arrives in a buffer of 1280x800 (2026-12-30, a photo of the panel: every
// hover showed an old screen). A surface that was never shaped (box 0x0) counts as whole.
static inline bool tvkWhole(const TVKRegion &r, unsigned w, unsigned h, unsigned sw, unsigned sh) {
    if (w != sw || h != sh) return false;
    if (!r.box.w && !r.box.h) return true;
    const TVKRect &p = r.part[0];
    return r.count == 1 && !p.x && !p.y && unsigned(p.w) == sw && unsigned(p.h) == sh && !r.box.x && !r.box.y;
}

// Calls row(to, from, pixels) for every visible run of the surface, w by h, on a screen of sw by sh. The surface's first
// pixel is the box's corner. Every part is cut to the box, the surface and the screen.
template <typename Row> static inline void tvkStrokeRows(const TVKRegion &r, unsigned w, unsigned h, unsigned sw, unsigned sh, Row row) {
    const int right = r.box.x + int(r.box.w < int(w) ? r.box.w : int(w)), bottom = r.box.y + int(r.box.h < int(h) ? r.box.h : int(h));
    for (unsigned i = 0; i < r.count; ++i) {
        const TVKRect &p = r.part[i];
        int x0 = p.x > r.box.x ? p.x : r.box.x, y0 = p.y > r.box.y ? p.y : r.box.y;
        int x1 = p.x + p.w < right ? p.x + p.w : right, y1 = p.y + p.h < bottom ? p.y + p.h : bottom;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > int(sw)) x1 = int(sw);
        if (y1 > int(sh)) y1 = int(sh);
        if (x1 <= x0) continue;
        for (int y = y0; y < y1; ++y)
            row(unsigned(y) * sw + unsigned(x0), unsigned(y - r.box.y) * w + unsigned(x0 - r.box.x), unsigned(x1 - x0));
    }
}

// A spare may have missed several swaps. Track the union until it catches up.
struct TVKDamage {
    uint32_t bits[25]; // 800 panel rows
    void all() { for (auto &word : bits) word = ~0u; }
    void mark(unsigned y) { bits[y / 32] |= 1u << (y % 32); }
    bool has(unsigned y) const { return bits[y / 32] & (1u << (y % 32)); }
    void add(const TVKDamage &more) {
        for (unsigned i = 0; i < 25; ++i) bits[i] |= more.bits[i];
    }
};

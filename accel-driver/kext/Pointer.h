// The mouse pointer, laid over each picture on its way to the panel. Pure, so screen/checks.cpp runs it on the PC.
// Why (2026-12-30): with the chip composing, every picture covers the pointer macOS's own framebuffer code draws, so the
// screen driver (TVKScreen) says it has a hardware pointer and hands image and place to the accelerator through this.
// The idea and the conversion call follow NullMoth's nvrm-fb.cpp:2965. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

enum { TVK_POINTER = 128 }; // largest image each way; macOS draws bigger ones itself

// Straight alpha, rows of w pixels. image(nullptr, 0, 0) takes the image away.
struct TVKPointerSink {
    void (*image)(const uint32_t *pixels, unsigned w, unsigned h);
    void (*move)(int x, int y, bool visible);
};

struct TVKPart {
    int l, t, r, b;
    bool empty() const { return l >= r || t >= b; }
    bool same(const TVKPart &o) const { return l == o.l && t == o.t && r == o.r && b == o.b; }
    bool meets(const TVKPart &o) const { return !empty() && !o.empty() && l < o.r && o.l < r && t < o.b && o.t < b; }
};
static inline TVKPart tvkUnion(const TVKPart &a, const TVKPart &b) {
    return { a.l < b.l ? a.l : b.l, a.t < b.t ? a.t : b.t, a.r > b.r ? a.r : b.r, a.b > b.b ? a.b : b.b };
}

struct TVKPointerView { const uint32_t *pixels; int w, h, x, y; bool visible; };
static inline TVKPart tvkPointerRect(const TVKPointerView &v, int width, int height) {
    if (!v.visible || !v.pixels || v.x >= width || v.y >= height || v.x <= -v.w || v.y <= -v.h) return { 0, 0, 0, 0 };
    return { v.x < 0 ? 0 : v.x, v.y < 0 ? 0 : v.y,
             v.x + v.w > width ? width : v.x + v.w, v.y + v.h > height ? height : v.y + v.h };
}

static inline uint32_t tvkOver(uint32_t under, uint32_t p) {
    const uint32_t a = p >> 24;
    if (!a) return under;
    if (a == 255) return p;
    uint32_t out = under & 0xff000000u;
    for (unsigned s = 0; s < 24; s += 8)
        out |= ((((p >> s) & 255) * a + ((under >> s) & 255) * (255 - a) + 127) / 255) << s;
    return out;
}
// Lays the pointer's part of picture row y over line, which holds the picture's pixels l to r.
static inline void tvkPointerRow(uint32_t *line, int y, int l, int r, const TVKPointerView &v) {
    if (!v.visible || !v.pixels || y < v.y || y >= v.y + v.h) return;
    const uint32_t *from = v.pixels + (y - v.y) * v.w;
    for (int x = l > v.x ? l : v.x, end = r < v.x + v.w ? r : v.x + v.w; x < end; ++x)
        line[x - l] = tvkOver(line[x - l], from[x - v.x]);
}

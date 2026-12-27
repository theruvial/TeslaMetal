/* Closed-form expected masks in pixel coordinates. No driver, mesh, shader,
 * descriptor, row pitch or texture upload data is consulted. */
#pragma once
#include <stdint.h>

enum probe { LARGE, ATTR, BLEND, REPEAT, PAIR, UNIFORM, INDEXED, TILED, IMAGE_COPY, DEPTH, TEXTURE, COUNT };

static uint32_t expected(enum probe p, unsigned frame, unsigned x, unsigned y)
{
    const uint32_t red=0xff0000ff, green=0xff00ff00, blue=0xffff0000;
    if (p==TEXTURE) {
        if (y<128) return x<128 ? red : green;
        return x<128 ? blue : 0xffffffff;
    }
    if (p==DEPTH) return x<128 ? red : green;
    if (x >= ((p==LARGE || p==IMAGE_COPY) ? 320u : 128u)) return frame%2 ? 0xffffffff : blue;
    /* The line 2*x+y=256 separates cyan and magenta. Pixel centers
     * are half-integral so none can lie on it. */
    if (p==ATTR) return 2*x+y<=254 ? 0xffffff00 : 0xffff00ff;
    if (p==UNIFORM) return 0xff00ffff;
    if (p==BLEND) return 0xffaa0055; /* red at 1/3 over blue */
    return red;
}

static unsigned compare(enum probe p, unsigned frame, const uint32_t *pixels,
                        unsigned *first)
{
    unsigned w=(p==LARGE || p==IMAGE_COPY) ? 640 : 256, h=(p==LARGE || p==IMAGE_COPY) ? 480 : 256, bad=0;
    for (unsigned i=0; i<w*h; ++i) {
        if (pixels[i]!=expected(p,frame,i%w,i/w) && !bad++) *first=i;
    }
    return bad;
}

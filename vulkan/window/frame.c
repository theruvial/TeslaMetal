/* Keep the conversion and surface readback test runnable without AppKit. */
#include "frame.h"

static int fits(size_t stride, size_t capacity)
{
    return stride >= TVK_ROW && stride <= capacity / TVK_SIDE;
}

int tvk_copy_frame(const uint8_t *rgba, size_t length, uint8_t *bgra,
                   size_t stride, size_t capacity)
{
    if (!rgba || !bgra || length != TVK_BYTES || !fits(stride, capacity))
        return 0;
    for (int y = 0; y < TVK_SIDE; ++y) {
        uint8_t *dst = bgra + y * stride;
        for (int x = 0; x < TVK_ROW; x += 4, rgba += 4) {
            dst[x] = rgba[2];
            dst[x + 1] = rgba[1];
            dst[x + 2] = rgba[0];
            dst[x + 3] = rgba[3];
        }
    }
    return 1;
}

int tvk_verify_frame(const uint8_t *bgra, size_t stride, size_t capacity)
{
    if (!bgra || !fits(stride, capacity))
        return 0;
    /* At height y the triangle has half-width (224-y)/2, starting at y=32.
       Double pixel centres to evaluate both edges with integer arithmetic. */
    for (int y = 0; y < TVK_SIDE; ++y) {
        const uint8_t *px = bgra + y * stride;
        for (int x = 0; x < TVK_SIDE; ++x, px += 4) {
            int dx = 2 * x + 1 - 256;
            int red = y >= 32 && 2 * (dx < 0 ? -dx : dx) < 448 - (2 * y + 1);
            if (px[0] != (red ? 0 : 255) || px[1] ||
                px[2] != (red ? 255 : 0) || px[3] != 255)
                return 0;
        }
    }
    return 1;
}

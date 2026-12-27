/* The GPU readback is packed RGBA. IOSurface supplies its own stride. */
#ifndef TVK_WINDOW_FRAME_H
#define TVK_WINDOW_FRAME_H
#include <stddef.h>
#include <stdint.h>

enum { TVK_SIDE = 256, TVK_ROW = TVK_SIDE * 4, TVK_BYTES = TVK_SIDE * TVK_ROW };
int tvk_copy_frame(const uint8_t *rgba, size_t length, uint8_t *bgra,
                   size_t stride, size_t capacity);
int tvk_verify_frame(const uint8_t *bgra, size_t stride, size_t capacity);
#endif

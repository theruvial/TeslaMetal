/* Vulkan's linear row pitch and IOSurface stride can both include padding. */
#pragma once
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif
static inline int tvk_copy_opaque(uint8_t *dst, size_t stride, size_t bytes,
                                  const uint8_t *src, size_t pitch, size_t w, size_t h)
{
    if (!dst || !src || !w || !h || w > stride/4 || w > pitch/4 ||
        h > bytes/stride || h > SIZE_MAX/pitch) return 0;
    for (size_t y=0; y<h; ++y) {
        size_t x = 0;
#if defined(__SSSE3__)
        /* Core 2 user space. Use ordinary unaligned loads, including for
         * the optional uncached mapping. No kernel vector state needed. */
        const __m128i swap = _mm_setr_epi8(2,1,0,-1, 6,5,4,-1,
                                          10,9,8,-1, 14,13,12,-1);
        const __m128i opaque = _mm_set1_epi32(-16777216);
        for (; x+4<=w; x+=4) {
            __m128i rgba = _mm_loadu_si128((const __m128i *)(src+y*pitch+4*x));
            __m128i bgra = _mm_or_si128(_mm_shuffle_epi8(rgba,swap),opaque);
            _mm_storeu_si128((__m128i *)(dst+y*stride+4*x),bgra);
        }
#endif
        for (; x<w; ++x) {
            const uint8_t *p = src + y*pitch + 4*x;
            uint8_t *q = dst + y*stride + 4*x;
            q[0]=p[2]; q[1]=p[1]; q[2]=p[0]; q[3]=255;
        }
    }
    return 1;
}

/* The opaque cube clears and writes alpha one. Both pitches may have padding. */
static inline int tvk_copy_bgra(uint8_t *dst, size_t stride, size_t bytes,
                                const uint8_t *src, size_t pitch, size_t w, size_t h)
{
    if (!dst || !src || !w || !h || w > stride/4 || w > pitch/4 ||
        h > bytes/stride || h > SIZE_MAX/pitch) return 0;
    if (stride==w*4 && pitch==stride) memcpy(dst,src,stride*h);
    else for (size_t y=0;y<h;y++) memcpy(dst+y*stride,src+y*pitch,w*4);
    return 1;
}

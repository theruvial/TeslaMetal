/* Exact sample-centre oracle for linear RGBA8, including alpha and every edge.
 * A slope of two keeps all pixel centres strictly away from triangle edges. */
#include <stdint.h>

enum { SIDE = 256, PIXELS = SIDE * SIDE };
static uint32_t expected_pixel(unsigned i, int draw)
{
    int x = 2 * (int)(i % SIDE) + 1 - 256;
    int y = 2 * (int)(i / SIDE) + 1;
    int d = x < 0 ? -x : x;
    return draw && y > 64 && y + 2*d < 448 ? 0xff0000ffu : 0xffff0000u;
}

static uint32_t copy_pattern(unsigned i)
{
    return 0x31415926u + i * 0x9e3779b9u;
}

/* Only the opt-in, opaque cube uses a pitch-linear BGRA blit destination.
 * The untested path stays hidden by default. See big/present.inc for the guard. */
#pragma once
#include <stdlib.h>
#include <string.h>
static inline int tvk_quad_enabled(void)
{
    const char *s = getenv("TVK_PRESENT");
    return s && !strcmp(s,"quad");
}

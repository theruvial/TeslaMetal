/* Only the opt-in, opaque cube uses a pitch-linear BGRA blit destination.
 * The experimental path stays hidden by default. See big/present.inc for the guard.
 * TVK_PRESENT=direct is the same blit, but into the window's IOSurface itself
 * (TVKGPU 1.3.0, tvkimport=1). It needs the probe to have set TVK_DIRECT_PROBED. */
#pragma once
#include <stdlib.h>
#include <string.h>
static inline int tvk_quad_enabled(void)
{
    const char *s = getenv("TVK_PRESENT");
    return s && (!strcmp(s,"quad") || !strcmp(s,"direct"));
}
static inline int tvk_direct_wanted(void)
{
    const char *s = getenv("TVK_PRESENT");
    return s && !strcmp(s,"direct");
}
static inline int tvk_direct_enabled(void)
{
    return tvk_direct_wanted() && getenv("TVK_DIRECT_PROBED");
}

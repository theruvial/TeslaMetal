/* The MCP89's three video engines (MSVLD, MSPDEC, MSPPP): power and firmware. */
#ifndef TVK_VIDEO_H
#define TVK_VIDEO_H
#include "tvk_hw.h"
#ifdef __cplusplus
extern "C" {
#endif

/* One self-bootstrapping image per engine, in order nvaf_fuc084, 085, 086.
 * The files are NVIDIA's; the caller brings them (see fetch-video-firmware.py). */
struct gpu_video_fw {
    const uint32_t *image;
    uint32_t bytes;
};

enum {
    GPU_VIDEO_OK = 0,
    GPU_VIDEO_NO_FIRMWARE,  /* an image is missing; nothing was touched */
    GPU_VIDEO_BAD_FIRMWARE, /* wrong size; nothing was touched */
    GPU_VIDEO_NOT_READY,    /* graphics side down or lost */
    GPU_VIDEO_ENGINE,       /* an engine did not come up; the chip is as before */
    GPU_VIDEO_ALREADY_ON,   /* started before and left running */
    GPU_VIDEO_OFF_UNTIL_RESTART, /* hung engine; kext latch, reboot only */
};

/* The engines as a channel sees them, in the order MSVLD, MSPDEC, MSPPP. id is the engine's
 * number in nouveau's g98 run list; ectx is its context pointer block in the channel
 * (fifo/g84.c); sub and dmas are how Mesa's nv98_video.c attaches them. */
struct gpu_video_unit {
    uint32_t oclass, base, id, ectx, sub, dmas;
};
static const struct gpu_video_unit gpu_video_units[3] = {
    { TVK_CLASS_MSVLD, 0x084000, 6, 0x80, 5, 5 },
    { TVK_CLASS_MSPDEC, 0x085000, 4, 0x40, 6, 6 },
    { TVK_CLASS_MSPPP, 0x086000, 2, 0x60, 7, 5 },
};
/* Which unit a class is, or -1. */
static inline int gpu_video_unit(uint32_t oclass)
{
    for (int e = 0; e < 3; e++)
        if (gpu_video_units[e].oclass == oclass) return e;
    return -1;
}
/* Bit e is set when the bound channel holds unit e. A channel holds video or graphics. */
static inline uint32_t gpu_video_bound(const struct gpu *g)
{
    uint32_t mask = 0;
    for (uint32_t i = 0; g->s.bound && i < g->binding_count; i++) {
        const int e = gpu_video_unit(g->bindings[i].oclass);
        if (e >= 0) mask |= 1u << e;
    }
    return mask;
}

int gpu_video_start(struct gpu *, const struct gpu_video_fw fw[3]);
/* 0 when the engines are off (also when they never started). */
int gpu_video_stop(struct gpu *); /* refused while a video batch is running */
/* Power the engines off now, running batch or not: for one that hung. */
void gpu_video_kill(struct gpu *);

#ifdef __cplusplus
}
#endif
#endif

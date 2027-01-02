/*
 * Power and firmware for the MCP89 video engines. Their channel is in channel.c and submit.c.
 * Adapted from Linux 6.12 nouveau nvkm/engine/falcon.c, engine/{msvld,mspdec,msppp}/g98.c
 * and subdev/mc/gt215.c (MIT). Decoded H.264 on the test Mac on 2026-12-31.
 *
 * Nothing here marks the GPU lost: a video engine that will not start must leave the
 * desktop drawing, so this file polls for itself instead of using gpu_wait.
 */
#include "video.h"

#define MC 0x200u
/* MSVLD, MSPDEC, MSPPP, two bits each (nouveau mc/gt215.c). One guessed bit per engine
 * left MSPPP off on the test Mac: the guess, 0x1, was already set at boot (2026-12-31). */
#define VIDEO_UNITS (0x04008000u | 0x01020000u | 0x00400002u)
/* Behind the graphics context in bank zero's private megabyte; 130 KiB of 168. */
#define IMAGES (GPU_CTX + 0x56000u)

static const uint32_t size[3] = { 66048, 50688, 16128 }; /* driver 325.15 */

static uint32_t place(unsigned e)
{
    uint32_t at = IMAGES;
    for (unsigned i = 0; i < e; i++) at += (size[i] + 0xffu) & ~0xffu;
    return at;
}
_Static_assert(IMAGES + 0x10200 + 0xc600 + 0x3f00 <= GPU_USER, "video images fit");

/* 1 when the bits read as expected within about 100 ms. */
static int reached(struct gpu *g, uint32_t reg, uint32_t mask, uint32_t expected)
{
    for (unsigned n = 0; n < 10000; n++) {
        if ((rd(g, reg) & mask) == expected) return 1;
        delay_us(g, 10);
    }
    return 0;
}

static int faulted(struct gpu *g)
{
    return (rd(g, 0x100c90) & 0x80000000u) || (rd(g, 0x1100) & 8);
}

static int load(struct gpu *g, unsigned e, const struct gpu_video_fw *fw)
{
    const uint32_t base = gpu_video_units[e].base, at = place(e);
    const uint32_t caps = rd(g, base + 0x12c), version = caps & 0xf, secret = (caps >> 4) & 3;
    const uint32_t limits = rd(g, base + 0x108), data_words = ((limits & 0x0003fe00) >> 1) / 4;

    /* A falcon that is off or absent reads zero everywhere and would seem to start. */
    g->video_seen[e][0] = caps;
    g->video_seen[e][1] = limits;
    if (!caps || !limits) return -1;

    /* A secret falcon runs its boot ROM first and halts when done. */
    if (secret && version < 4) {
        if (version) reached(g, base + 0x180, 0x80000000u, 0);
        else reached(g, base + 0x008, 0x10, 0x10);
        wr(g, base + 0x004, 0x10);
    }
    wr(g, base + 0x014, 0xffffffff);

    for (uint32_t i = 0; i < fw->bytes / 4; i++) st(g, at + 4 * i, fw->image[i]);
    wr(g, 0x70000, 1); /* flush the writes to memory, as gpu_flush does */
    if (!reached(g, 0x70000, 2, 0)) return -1;
    for (uint32_t i = 0; i < fw->bytes / 4; i++)
        if (ld(g, at + 4 * i) != fw->image[i]) return -1;

    /* The image loads itself: point the falcon at it. */
    wr(g, base + 0x618, 0x04000000);
    wr(g, base + 0x11c, 0);
    wr(g, base + 0x110, at >> 8);
    wr(g, base + 0x114, 0);
    wr(g, base + 0x118, 0x6610);

    wr(g, base + (version < 3 ? 0xff8 : 0x1c0), version < 3 ? 0 : 0x01000000);
    for (uint32_t i = 0; i < data_words; i++) wr(g, base + (version < 3 ? 0xff4 : 0x1c4), 0);

    wr(g, base + 0x10c, 1); /* block on FIFO */
    wr(g, base + 0x104, 0); /* entry */
    wr(g, base + 0x100, 2); /* go */
    wr(g, base + 0x048, 3); /* FIFO and channel switching */
    wr(g, base + 0x010, 0xffd2);
    wr(g, base + 0x01c, 0xfff2);
    delay_us(g, 1000);
    g->video_seen[e][2] = rd(g, base + 0x008);
    g->video_seen[e][3] = rd(g, 0x100c90);
    g->video_idle[e] = rd(g, base + 0x04c);
    return (rd(g, base + 0x008) & 0x10) || faulted(g) ? -1 : 0;
}

static void power_down(struct gpu *g, uint32_t mc)
{
    for (unsigned e = 0; e < 3; e++) {
        wr(g, gpu_video_units[e].base + 0x048, 0);
        wr(g, gpu_video_units[e].base + 0x014, 0xffffffff);
    }
    wr(g, MC, mc);
    reached(g, MC, ~0u, mc);
}

int gpu_video_start(struct gpu *g, const struct gpu_video_fw fw[3])
{
    for (unsigned e = 0; e < 3; e++)
        if (!fw || !fw[e].image || !fw[e].bytes) return GPU_VIDEO_NO_FIRMWARE;
    for (unsigned e = 0; e < 3; e++)
        if (fw[e].bytes != size[e]) return GPU_VIDEO_BAD_FIRMWARE;
    if (!g->s.up || g->s.lost) return GPU_VIDEO_NOT_READY;
    if (g->video_mc) return GPU_VIDEO_ALREADY_ON;

    const uint32_t mc = rd(g, MC);
    for (unsigned e = 0; e < 3; e++)
        for (unsigned i = 0; i < 4; i++) g->video_seen[e][i] = 0;
    /* Off and on again, as nouveau resets an engine before using it. */
    wr(g, MC, mc & ~VIDEO_UNITS);
    delay_us(g, 1000);
    wr(g, MC, mc | VIDEO_UNITS);
    int ok = reached(g, MC, VIDEO_UNITS, VIDEO_UNITS);
    for (unsigned e = 0; ok && e < 3; e++) ok = !load(g, e, &fw[e]);
    if (!ok) {
        power_down(g, mc);
        return GPU_VIDEO_ENGINE;
    }
    /* Read only, for the log: what nouveau's clk/gt215.c needs for the video clock. */
    static const uint32_t clock[6] = { 0x41a4, 0x471c, 0xe820, 0xe824, 0xe8a0, 0xe8a4 };
    for (unsigned i = 0; i < 6; i++) g->video_clock[i] = rd(g, clock[i]);
    g->video_mc = mc;
    return GPU_VIDEO_OK;
}

int gpu_video_stop(struct gpu *g)
{
    if (!g->video_mc) return 0;
    if (g->pending && gpu_video_bound(g)) return -1;
    const unsigned other = gpu_beside(g);
    if (other < GPU_OWNERS && g->share.owner[other].chid == 2 && g->share.owner[other].pending) return -1;
    power_down(g, g->video_mc);
    if (rd(g, MC) != g->video_mc) return -1;
    g->video_mc = 0;
    return 0;
}

void gpu_video_kill(struct gpu *g)
{
    if (!g->video_mc) return;
    power_down(g, g->video_mc);
    g->video_mc = 0;
}

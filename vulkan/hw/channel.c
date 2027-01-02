/*
 * Copyright 2012 Red Hat Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Authors: Ben Skeggs
 */
/*
 * Only CHID 1 has run on this MCP89 (2026-12-24). Keep a single instance
 * and never recycle it until the previous GR context was evicted.
 * Adapted from Linux 6.12 nouveau nvkm/engine/fifo/{g84,nv50}.c,
 * engine/gr/nv50.c, engine/dma/usernv50.c and core/ramht.c (MIT).
 */
#include "video.h"

enum {
    DESC = GPU_INST + 0x20, FC = GPU_INST + 0x4200,
    CACHE = GPU_INST + 0x4400, HT = GPU_INST + 0x6000,
    VCTX = GPU_INST + 0xf000, /* three 256-byte engine contexts */
    PUSH_DMA = 0xe000, VM_DMA = 0xe020, NOTIFY = 0xe040, ENGINE = 0xe060,
    MASK = 0x2520, EVICT = 0x32fc
};
_Static_assert(GPU_IB + 1024u * 8 <= GPU_PUSH, "ring overlaps fence push");
_Static_assert(ENGINE + TVK_MAX_CHANNEL_OBJECTS * 16 <= 0x10000, "instance full");

/* Both the experiment and tvk_platform.h names refer to the same DMA objects. */
struct dma_name { uint32_t name, offset; };
static const struct dma_name dma[] = {
    {1, VM_DMA}, {2, NOTIFY}, {0xbeef0201, VM_DMA},
    {0xbeef0202, VM_DMA}, {0xbeef0301, NOTIFY}
};
#define DMA_COUNT (sizeof(dma) / sizeof(dma[0]))

static int valid_names(const struct tvk_engine_object *o, uint32_t n)
{
    if (n > TVK_MAX_CHANNEL_OBJECTS || (!o && n)) return 0;
    uint32_t video = 0;
    for (uint32_t i = 0; i < n; ++i) video += gpu_video_unit(o[i].oclass) >= 0;
    if (video && video != n) return 0; /* video or graphics, not both */
    for (uint32_t i = 0; i < n; ++i) {
        if (!o[i].handle) return 0;
        for (uint32_t j = 0; j < DMA_COUNT; ++j)
            if (dma[j].name == o[i].handle) return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (o[j].handle == o[i].handle) return 0;
        switch (o[i].oclass) {
        case TVK_CLASS_M2MF: case TVK_CLASS_2D:
        case TVK_CLASS_COMPUTE: case TVK_CLASS_3D:
        case TVK_CLASS_MSVLD: case TVK_CLASS_MSPDEC: case TVK_CLASS_MSPPP: break;
        default: return 0;
        }
    }
    return 1;
}

static void write_objects(struct gpu *g, const struct tvk_engine_object *o, uint32_t n)
{
    /* 4096 slots, 12-bit XOR with hash channel 0. Full search wraps.
     * Keep the occupied indices locally so probing never reads posted stores.
     * At most 13 entries can exist. After i collisions a hole is guaranteed. */
    uint32_t used[DMA_COUNT + TVK_MAX_CHANNEL_OBJECTS];
    for (uint32_t i = 0; i < DMA_COUNT + n; ++i) {
        uint32_t h, ctx;
        if (i < DMA_COUNT) {
            h = dma[i].name;
            ctx = dma[i].offset >> 4;
        } else {
            uint32_t j = i - DMA_COUNT;
            uint32_t offset = ENGINE + j * 16;
            st(g, gpu_private(g, GPU_INST) + offset, o[j].oclass);
            h = o[j].handle;
            const int e = gpu_video_unit(o[j].oclass);
            ctx = ((e < 0 ? 1u : gpu_video_units[e].id) << 20) | (offset >> 4); /* GR is id 1 */
        }
        uint32_t slot = (h ^ (h >> 12) ^ (h >> 24)) & 0xfffu;
        for (uint32_t probe = 0; probe < i; ++probe) {
            uint32_t j = 0;
            while (j < i && used[j] != slot) ++j;
            if (j == i) break;
            slot = (slot + 1u) & 0xfffu;
        }
        used[i] = slot;
        st(g, gpu_private(g, HT) + 8 * slot, h);
        st(g, gpu_private(g, HT) + 8 * slot + 4, ctx);
    }
}

static void write_instance(struct gpu *g, const struct tvk_engine_object *o, uint32_t n)
{
    /* Keep the live client's page directory at +200..+41ff. */
    zero_mem(g, gpu_private(g, GPU_INST), 0x200);
    zero_mem(g, gpu_private(g, FC), VCTX - FC);
    /* Like the graphics context, the video ones stay across a switch between programs. */
    if (!g->restoring) zero_mem(g, gpu_private(g, VCTX), 0x1000);
    zero_mem(g, gpu_private(g, GPU_IB), 8192);
    zero_mem(g, gpu_private(g, GPU_PUSH), 4096);
    zero_mem(g, gpu_private(g, GPU_SEM), 4096);
    zero_mem(g, gpu_private(g, GPU_NOTE), 4096);

    st(g, gpu_private(g, DESC), 0x190000);
    st(g, gpu_private(g, DESC) + 4, gpu_private(g, GPU_CTX) + 0x56000 - 1);
    st(g, gpu_private(g, DESC) + 8, gpu_private(g, GPU_CTX));
    st(g, gpu_private(g, DESC) + 12, gpu_private(g, GPU_CTX)); /* g84_ectx_bind repeats the low address */

    st(g, gpu_private(g, FC) + 0x3c, 0x403f6078);
    st(g, gpu_private(g, FC) + 0x44, 0x01003fff);
    st(g, gpu_private(g, FC) + 0x48, PUSH_DMA >> 4);
    st(g, gpu_private(g, FC) + 0x50, gpu_private(g,GPU_IB));
    st(g, gpu_private(g, FC) + 0x54, 10u << 16); /* log2 entries, room for prefix and fence */
    st(g, gpu_private(g, FC) + 0x60, 0x7fffffff);
    st(g, gpu_private(g, FC) + 0x7c, 0x30000001);
    st(g, gpu_private(g, FC) + 0x80, (3u << 27) | (4u << 24) | ((gpu_private(g, HT) - gpu_private(g, GPU_INST)) >> 4));
    st(g, gpu_private(g, FC) + 0x88, gpu_private(g, CACHE) >> 10);
    st(g, gpu_private(g, FC) + 0x98, gpu_private(g, GPU_INST) >> 12);

    /* Zero-bias VM objects. The sole direct DMA object covers 32 bytes
     * in the private notifier page, following first-work. */
    st(g, gpu_private(g, GPU_INST) + PUSH_DMA, 0x7fc00002);
    st(g, gpu_private(g, GPU_INST) + PUSH_DMA + 4, g->limit - 1);
    st(g, gpu_private(g, GPU_INST) + VM_DMA, 0x7fc0003d);
    st(g, gpu_private(g, GPU_INST) + VM_DMA + 4, gpu_vm_end(g) - 1);
    st(g, gpu_private(g, GPU_INST) + NOTIFY, 0x19003d);
    st(g, gpu_private(g, GPU_INST) + NOTIFY + 4, gpu_private(g, GPU_NOTE) + 31);
    st(g, gpu_private(g, GPU_INST) + NOTIFY + 8, gpu_private(g, GPU_NOTE));
    st(g, gpu_private(g, GPU_INST) + NOTIFY + 20, 0x10000);
    for (uint32_t i = 0; i < n; ++i) {
        const int e = gpu_video_unit(o[i].oclass);
        if (e < 0) continue;
        const uint32_t ptr = gpu_private(g, GPU_INST) + gpu_video_units[e].ectx;
        const uint32_t ctx = gpu_private(g, VCTX) + 0x100u * (uint32_t)e;
        st(g, ptr, 0x190000);
        st(g, ptr + 4, ctx + 255);
        st(g, ptr + 8, ctx);
        st(g, ptr + 12, ctx);
    }
    write_objects(g, o, n);
    st(g, GPU_LIST, 1);
    if (g->share.side) {
        st(g, GPU_LIST + 4, 2);
        st(g, GPU_LIST + 0x1000, 2);
    }
}

/* Who is on the run list: this channel or not, and the one beside it. The lists never change, only which one is shown:
 * nobody, 1, or 1 and 2 on the first page, 2 alone on the second. So the chip cannot read a half-written one. */
static int commit_list(struct gpu *g, uint32_t mine)
{
    const unsigned other = gpu_beside(g);
    const uint32_t beside = other < GPU_OWNERS ? g->share.owner[other].chid : 0;
    const uint32_t count = mine + !!beside;
    const int second = count == 1 && (mine ? g->chid : beside) == 2;
    wr(g, 0x32f4, (GPU_LIST + (second ? 0x1000u : 0u)) >> 12);
    wr(g, 0x32ec, count);
    return gpu_wait(g, 0x32ec, 0x100, 0);
}

static int unhealthy(struct gpu *g)
{
    if (g->s.lost) return 1;
    uint32_t mc = rd(g, 0x200);
    if (mc == ~0u || (mc & 0x201100) != 0x201100) return 1;
    return rd(g, 0x1540) != 0xf7030003u || rd(g, 0x400110) || rd(g, 0x2600) || (rd(g, 0x32ec) & 0x100) ||
        rd(g, 0x140) || rd(g, 0x1140) || rd(g, 0x2140) ||
        rd(g, 0x400138) || rd(g, 0x40013c) || rd(g, 0x2100) ||
        rd(g, 0x400100) || rd(g, 0x400108) || (rd(g, 0x406800) & 0x7fffffff) ||
        (rd(g, 0x3228) & 0xe0000000u) || (rd(g, 0x100c90) & 0x80000000u) ||
        (rd(g, 0x1100) & 8);
}

static int busy(struct gpu *g)
{
    return gpu_wait(g, 0x400380, ~0u, 0) || gpu_wait(g, 0x400384, ~0u, 0) ||
           gpu_wait(g, 0x400388, ~0u, 0) || gpu_wait(g, 0x400700, ~0u, 0);
}

int gpu_channel_create(void *ctx, uint32_t client, uint64_t ref,
                       const struct tvk_engine_object *objects,
                       uint32_t count, uint64_t *cookie)
{
    struct gpu *g = ctx;
    if (!g || !cookie || !client || !ref || g->s.level != 3 || !g->s.up ||
        g->s.active != client || g->s.bound || g->s.lost || g->pending ||
        !valid_names(objects, count)) return -1;
    const int video = count && gpu_video_unit(objects[0].oclass) >= 0;
    const uint32_t chid = g->share.side && video && gpu_role(g) == GPU_PLAYER ? 2 : 1;
    const unsigned other = gpu_beside(g);
    if (other < GPU_OWNERS) {
        /* One channel for each number, and the video engines for one owner at a time. */
        const struct gpu_owner *o = &g->share.owner[other];
        const int same = o->chid == chid || (video && o->count && gpu_video_unit(o->objects[0].oclass) >= 0);
        /* A new video channel waits for GR's job, as its checks want GR idle. One that draws does not wait for the
         * decoder: nouveau changes the run list and GR's owner while the video engines work. */
        if (same ? gpu_retire_beside(g) : chid == 2 && gpu_drain_beside(g)) return -1;
    }
    const uint32_t SLOT = 0x2600 + 4 * chid, IB_GET = 0xc00088 + 0x2000 * chid;
    if (unhealthy(g) || !gpu_slot_is(g, SLOT, 0) || busy(g) || unhealthy(g))
        return gpu_fault(g, 0xc001);

    write_instance(g, objects, count);
    if (gpu_context(g) || gpu_flush(g) || gpu_tlb(g) ||
        ld(g, GPU_LIST) != 1 || ld(g, gpu_private(g, FC) + 0x98) != gpu_private(g, GPU_INST) >> 12 ||
        ld(g, gpu_private(g, GPU_SEM)) || unhealthy(g))
        return gpu_fault(g, 0xc002);

    g->chid = chid; /* not earlier: waiting for the other channel above clears it */
    wr(g, SLOT, gpu_private(g, FC) >> 8);
    if (gpu_wait(g, SLOT, GPU_SLOT_OURS, gpu_private(g, FC) >> 8) || unhealthy(g))
        return gpu_fault(g, 0xc003);
    g->s.bound = 1; /* until proven stopped, including partial enable */
    wr(g, SLOT, (0x80000000u | (gpu_private(g, FC) >> 8)));
    if (commit_list(g, 1) || !gpu_slot_is(g, SLOT, 0x80000000u | (gpu_private(g, FC) >> 8)) ||
        rd(g, IB_GET) || unhealthy(g))
        return gpu_fault(g, 0xc003);
    g->s.put = 0;
    g->first = 1;
    g->fence = 0;
    g->deadline = 0;
    g->rebind = 0;
    g->binding_count = count;
    for (uint32_t i = 0; i < count; ++i) g->bindings[i] = objects[i];
    g->ref = *cookie = ref;
    return 0;
}

int gpu_channel_stop(void *ctx, uint64_t cookie)
{
    struct gpu *g = ctx;
    if (!g || !cookie || cookie != g->ref || !g->s.bound ||
        g->s.lost || g->s.level != 3 || !g->s.up) return 0;
    const uint32_t SLOT = gpu_slot(g), IB_GET = gpu_ib_get(g);

    uint32_t reason = 0xc004;
    if (gpu_drain(g) || (g->chid == 2 && gpu_drain_beside(g)) || busy(g) || rd(g, IB_GET) != g->s.put ||
        !gpu_slot_is(g, SLOT, 0x80000000u | (gpu_private(g, FC) >> 8)) || (rd(g, MASK) & 0x3f) != 0x3f ||
        unhealthy(g)) goto retain;

    reason = 0xc005;
    wr(g, SLOT, gpu_private(g, FC) >> 8);
    if (commit_list(g, 0) || !gpu_slot_is(g, SLOT, gpu_private(g, FC) >> 8) || unhealthy(g)) goto retain;

    reason = 0xc006;
    uint32_t mask = rd(g, MASK);
    if ((mask & 0x3f) != 0x3f) goto retain;
    if (g->chid != 2) { /* number 2 never had GR, which may hold the desktop */
        wr(g, MASK, (mask & ~0x3fu) | 1u); /* GR only for eviction */
        wr(g, EVICT, gpu_private(g, GPU_INST) >> 12);
        /* As on the test Mac, bit 31 clear implies nouveau's != 0xffffffff. */
        if (gpu_wait(g, EVICT, 0x80000000u, 0) || unhealthy(g)) goto retain;
        wr(g, MASK, mask);
    }

    /* g84_ectx_bind's unbind, for each video engine on this channel. Engines that are
     * already powered off have nothing to give back. */
    reason = 0xc009;
    for (uint32_t e = 0, held = g->video_mc ? gpu_video_bound(g) : 0; e < 3; ++e) {
        if (!(held & 1u << e)) continue;
        wr(g, MASK, (mask & ~0x3fu) | 1u << (gpu_video_units[e].id - 1));
        wr(g, EVICT, gpu_private(g, GPU_INST) >> 12);
        if (gpu_wait(g, EVICT, 0x80000000u, 0) || unhealthy(g)) goto retain;
        wr(g, MASK, mask);
    }

    reason = 0xc007;
    wr(g, SLOT, 0);
    if (!gpu_slot_is(g, SLOT, 0) || (rd(g, MASK) & 0x3f) != 0x3f ||
        busy(g) || unhealthy(g)) goto retain;

    reason = 0xc008;
    zero_mem(g, gpu_private(g, DESC), 24);
    zero_mem(g, gpu_private(g, GPU_INST) + 0x40, 0x60);
    if (gpu_flush(g)) goto retain;
    for (uint32_t i = 0; i < 24; i += 4)
        if (ld(g, gpu_private(g, DESC) + i)) goto retain;
    if (busy(g) || unhealthy(g)) goto retain;
    if (g->pending) g->s.completed = g->pending;
    g->pending = g->deadline = g->ref = 0;
    g->s.bound = 0;
    g->chid = 0;
    return 1;

retain:
    gpu_fault(g, reason);
    return 0;
}

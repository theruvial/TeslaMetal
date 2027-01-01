/* Serialize one measured hardware channel across successive address spaces.
 * The outer lock spans calls. Device loss is sticky through client death. */
#include "tvk_hw.h"

static void wipe(void *p, size_t n) {
    uint8_t *b = p;
    while (n--) *b++ = 0;
}

int gpu_wait(struct gpu *g, uint32_t reg, uint32_t mask, uint32_t expected) {
#ifdef TVK_SHARE_TEST
    extern unsigned waits;
    ++waits;
#endif
    uint64_t start = now_ns(g);
    for (unsigned n = 0; n < 10000 && !g->s.lost; ++n) {
        if ((rd(g, reg) & mask) == expected) return 0;
        if (now_ns(g) - start >= 100000000ull) break;
        delay_us(g, 10);
    }
    return gpu_fault(g, reg);
}

int gpu_flush(struct gpu *g) {
    if (g->s.lost) return -1;
    wr(g, 0x70000, 1);
    return gpu_wait(g, 0x70000, 2, 0);
}

static int start(struct gpu *g, uint32_t client) {
    if (g->s.up) return g->s.active == client ? 0 : -1;
    if (g->shutdown || g->s.lost || g->s.level < 2) return -1;
    if (g->io.safe(g->io.ctx)) {
        /* No MMIO after a failed ownership check. Allow later retry. */
        g->s.reason = 0xd001;
        return -1;
    }
    g->s.reason = 0;
    if (gpu_preflight(g)) return gpu_fault(g, 0xd002);
    g->s.active = client;
    /* Upper pages are cleared at allocation. Never touch a retired direct
     * grant through a later client's blanket clear. */
    zero_mem(g, GPU_BASE, (g->limit > GPU_DIRECT_END ? GPU_USER : GPU_END) - GPU_BASE);
    if (gpu_vm(g) || gpu_flush(g) || gpu_up(g)) return gpu_fault(g, 0xd003);
    g->s.up = 1;
    return 0;
}

static int stop(struct gpu *g) {
    if (g->s.lost) return -1;
    if (g->s.up && (g->s.bound || g->pending || gpu_down(g)))
        return gpu_fault(g, 0xd004);
    g->s.up = g->s.active = 0;
    return 0;
}

#include "share.inc"

/* Only fully validated create requests may trigger activation. */
static int alloc_cb(void *p, uint32_t client, uint64_t n, uint32_t align,
                    uint32_t domain, uint32_t kind, uint32_t flags,
                    uint64_t *cookie, uint64_t *va) {
    struct gpu *g=p;
    /* Promotion may have consumed room after the initial quota check. */
    if (gpu_guest(g) && !(flags & TVK_BUF_SYSTEM)) {
        uint64_t charge=kind ? (n+GPU_CHUNK-1)&~(uint64_t)(GPU_CHUNK-1) : n;
        if (gpu_media(g)) {
            if (!media_fits(g,app_bytes(g,(client&65535u)-1),charge)) return TVK_ALLOC_FULL;
        } else {
            /* Small buffers may go a little further. Patina filled its share on
             * YouTube, was refused 4 KiB, and Apple's OpenGL aborted (2026-12-31). */
            uint64_t spare=!kind && n<=256u<<10 ? 8u<<20 : 0;
            if (charge+app_bytes(g,(client&65535u)-1)>app_room(g,spare)) return TVK_ALLOC_FULL;
        }
    }
    if (gpu_guest(g) && (flags & TVK_BUF_SYSTEM)) {
        struct tvk_client *c=&g->clients[(client&65535u)-1];
        uint64_t cap=gpu_media(g) ? MEDIA_SYSTEM : app_system(g);
        if (c->system_used>=cap || n>cap-c->system_used) return -1;
    }
    if (start(p, client)) return -1;
    return gpu_alloc(p, client, n, align, domain, kind, flags, cookie, va);
}

static int channel_cb(void *p, uint32_t client, uint64_t ref,
                      const struct tvk_engine_object *obj, uint32_t n, uint64_t *cookie) {
    struct gpu *g=p;
    /* The shared request already refused these; hold the line here too, so
     * no path hands the media process a graphics engine. */
    if (gpu_media(g) && !media_objects(obj,n)) return -1;
    return start(p, client) || gpu_channel_create(p, client, ref, obj, n, cookie);
}

static int relocate_cb(void *p, uint32_t client, uint64_t cookie, int to_system,
                       uint64_t *new_cookie, uint64_t *new_va) {
    if (start(p, client)) return -1;
    struct gpu *g=p;
    if (gpu_guest(g)) {
        if (cookie<GPU_MOVE_BASE || cookie>=GPU_MOVE_END) return -1;
        unsigned index=(client&65535u)-1;
        uint64_t bytes=(uint64_t)g->move[(cookie-GPU_MOVE_BASE)/GPU_CHUNK].pages*TVK_PAGE_SIZE;
        /* The media process's buffers are never movable pictures. */
        if (gpu_media(g)) return -1;
        if (to_system ? bytes+g->clients[index].moved_used>g->core.move_limit/2 :
            ((bytes+65535)&~65535ull)+app_bytes(g,index)>app_arena(g)) return -1;
    }
    return gpu_relocate(p, client, cookie, to_system, new_cookie, new_va);
}

static int import_cb(void *p, uint32_t client, uint64_t address, uint64_t size,
                     uint64_t *cookie, uint64_t *va) {
    struct gpu *g = p;
    if (!g->wire_user || gpu_media(g)) return -1; /* before the chip is brought up for nothing */
    return start(g, client) || gpu_import(g, client, address, size, cookie, va);
}

/* Only validated, resolved batches can trigger writes to the aperture. */
static int submit_cb(void *ctx, uint64_t channel, uint64_t seq,
                     const struct tvk_resolved_buffer *buffers, uint32_t count,
                     const struct tvk_resolved_push *push, uint32_t n) {
    struct gpu *g = ctx;
    if (g->rebind) {
        g->rebind = 2; /* resolved, no shadow transfer and no PUT */
        return -1;
    }
    if (g->prepare_submit) g->prepare_submit(g->io.ctx, buffers, count);
    return gpu_submit(ctx, channel, seq, buffers, count, push, n);
}

int gpu_init(struct gpu *g, const struct gpu_io *io, uint32_t level) {
    return gpu_init_limit(g, io, level, GPU_END);
}

int gpu_init_limit(struct gpu *g, const struct gpu_io *io, uint32_t level, uint32_t limit) {
    if (limit != GPU_END && limit != GPU_DIRECT_END &&
        limit != GPU_SHORT_END && limit != GPU_96_END &&
        limit != GPU_128_END && limit != GPU_MAX_END) return TVK_E_INVALID;
    static const struct tvk_ops ops = {
        alloc_cb, gpu_release, channel_cb, gpu_channel_stop, submit_cb, import_cb, relocate_cb
    };
    /* Stay within the short table until the system probe succeeds. */
    const uint32_t effective = limit > GPU_SHORT_END ? GPU_DIRECT_END : limit;
    const uint64_t pool = effective - GPU_USER;
    const struct tvk_config cfg = {
        0xaf, 0xf7030003, TVK_DOMAIN_VRAM | TVK_DOMAIN_GART,
        pool, pool, pool, pool, pool, pool, 1024, 1, 1, 0xfffff
    };
    if (!g || !level || level > 3 || !io || !io->rd || !io->wr || !io->load ||
        !io->store || !io->zero || !io->now || !io->delay || !io->safe)
        return TVK_E_INVALID;
    wipe(g, sizeof(*g));
    g->io = *io;
    g->requested_limit = limit;
    g->limit = effective;
    g->scatter_mode = 1;
    g->s.boot0 = rd(g, 0);
    if (g->s.boot0 != 0x0af000a2) return TVK_E_DEVICE;
    g->s.level = level;
    return tvk_core_init(&g->core, &cfg, &ops, g, g->clients, 4, g->objects, 1024);
}

/* Reserve a full 512 MiB VA table only when DMA is available. */
void gpu_enable_system(struct gpu *g, uint32_t mb,
                       struct gpu_system *(*wire)(void *,uint32_t),
                       int (*unwire)(struct gpu_system *)) {
    if (!mb || mb > 256 || g->s.level != 3 || g->s.up || g->core.system_limit ||
        !wire || !unwire) return;
    if (g->requested_limit > GPU_96_END && mb > (GPU_HIGH_SCATTER-GPU_SYS)>>20)
        mb = (GPU_HIGH_SCATTER-GPU_SYS)>>20;
    g->limit = g->requested_limit;
    g->wire = wire;
    g->unwire = unwire;
    g->core.system_limit = (uint64_t)mb << 20;
    struct tvk_config *k = &g->core.config;
    k->vram_size = k->gart_size = k->bar_size = k->max_buffer_size =
        k->vram_quota = k->gart_quota = g->limit - GPU_USER - GPU_FULL_PT;
}

/* Needs the system page table, so only after gpu_enable_system. */
void gpu_enable_import(struct gpu *g, struct gpu_system *(*wire)(void *,uint64_t,uint32_t)) {
    if (g->s.up || !g->core.system_limit || !wire) return;
    g->wire_user = wire;
}

int gpu_open(struct gpu *g, uint32_t *client) {
    if (!g->s.level || g->shutdown) return TVK_E_DEVICE;
    return tvk_client_open(&g->core, client);
}

int gpu_close(struct gpu *g, uint32_t client) {
    int rc = tvk_client_death(&g->core, client);
    if (rc) return rc;
    if (client == g->s.active && stop(g)) return TVK_E_DEVICE;
    return TVK_OK;
}

int gpu_shutdown(struct gpu *g) {
    g->shutdown = 1;
    if (g->s.active) return gpu_fault(g, 0xd005);
    return stop(g);
}

int gpu_request(struct gpu *g, uint32_t client, const void *in, size_t n,
                void *out, size_t m) {
    const struct tvk_hdr *q = in;
    if (m > sizeof(struct gpu_status) || (m && (!out || ((uintptr_t)out & 7))))
        return TVK_E_INVALID;
    wipe(out, m);
    if (!in || ((uintptr_t)in & 7) || n < sizeof(*q) || q->size != n || q->reserved)
        return TVK_E_INVALID;
    if (q->magic != TVK_MAGIC || q->version != TVK_ABI_VERSION) return TVK_E_VERSION;
    if (q->op == TVK_OP_STATUS || q->op == TVK_OP_CYCLE || q->op == TVK_OP_SYSTEM) {
        if (n != sizeof(*q) || m != (q->op == TVK_OP_STATUS ? sizeof(g->s) :
                                  q->op == TVK_OP_SYSTEM ? sizeof(struct tvk_system_reply) : 0))
            return TVK_E_INVALID;
        /* Use the core's generation check even on diagnostic connections. */
        _Alignas(8) struct tvk_hdr probe = *q;
        struct tvk_info_reply info;
        probe.op = TVK_OP_GET_INFO;
        int rc = tvk_request(&g->core, client, &probe, sizeof(probe), &info, sizeof(info));
        if (rc) return rc;
        if (q->op == TVK_OP_SYSTEM) {
            if (g->s.lost || g->shutdown) return TVK_E_DEVICE;
            ((struct tvk_system_reply *)out)->bytes = g->system_lost ? 0 : g->core.system_limit;
            return TVK_OK;
        }
        if (q->op == TVK_OP_STATUS) {
            *(struct gpu_status *)out = g->s;
            return TVK_OK;
        }
        if (g->s.level < 2) return TVK_E_PERM;
        if (g->s.lost || g->shutdown) return TVK_E_DEVICE;
        if (g->s.active) return TVK_E_BUSY;
        return start(g, client) || stop(g) ? TVK_E_DEVICE : TVK_OK;
    }
    if (!q->op || (q->op > TVK_OP_SUBMIT && q->op != TVK_OP_IMPORT)) return TVK_E_INVALID;
    if (g->shutdown || g->s.lost) return TVK_E_DEVICE;
    if (q->op == TVK_OP_IMPORT && !g->wire_user) return TVK_E_PERM; /* tvkimport absent */
    if (q->op != TVK_OP_GET_INFO) {
        if (g->s.level < 3) return TVK_E_PERM;
        /* Only the core may return BUSY for WAIT. It first validates the
         * deadline, flags and handle in this connection's namespace. */
        if (q->op == TVK_OP_WAIT)
            return tvk_request(&g->core, client, in, n, out, m);
        if (g->s.active && g->s.active != client) return TVK_E_BUSY;
        switch (q->op) {
        case TVK_OP_BUFFER_CREATE: case TVK_OP_BUFFER_CLOSE:
        case TVK_OP_CHANNEL_CREATE: case TVK_OP_CHANNEL_DESTROY: case TVK_OP_SUBMIT:
        case TVK_OP_IMPORT:
            if (g->pending && gpu_sync(g)) return TVK_E_DEVICE;
        }
    }
    int rc = tvk_request(&g->core, client, in, n, out, m);
    if (g->rebind == 2 && (!g->share.mode || client == g->s.active)) {
        g->rebind = 0;
        return TVK_E_REBIND;
    }
    if (!rc && (q->op == TVK_OP_BUFFER_CREATE || q->op == TVK_OP_BUFFER_INFO || q->op == TVK_OP_IMPORT)) {
        struct tvk_buffer_reply *r = out;
        if (r->flags & TVK_BUF_SYSTEM)
            for (struct gpu_system *s = g->system; s; s = s->next)
                if (s->va == r->gpu_va && s->scatter) r->flags |= TVK_BUF_SCATTER;
    }
    if (g->s.lost || (g->s.reason == 0xd001 && rc == TVK_E_NOMEM)) {
        wipe(out, m);
        return TVK_E_DEVICE;
    }
    return rc;
}

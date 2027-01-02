/*
 * One CHID and one outstanding batch let us reserve the entire ring before
 * publishing any work. A failed PUT cannot be replayed (2026-12-24 runs).
 * Register encodings checked against Linux 6.12 nouveau_dma.c, nv84_fence.c,
 * regsnv04.h, cl006c.h and cl826f.h.
 * SPDX-License-Identifier: MIT
 */
#include "video.h"

enum {
    IB_GET = 0xc02088, IB_PUT = 0xc0208c, /* of number 1; gpu_ib_get has the bound one's */ IB_COUNT = 1024,
    FIFO_ON = 0x100, GR_ON = 0x201000,
    SKIP = 128, SUFFIX = GPU_PUSH + SKIP,
    WATCHDOG_NS = 1000000000, POLL_US = 1000, SOON_US = 100, LOOK_NS = 1000000
};
_Static_assert(TVK_MAX_PUSHES + 2 < IB_COUNT, "reserve one empty IB slot");
_Static_assert(GPU_IB + 8 * IB_COUNT <= GPU_PUSH, "IB overlaps fence commands");

/* First failure only. Leave interrupts and all state intact; of the MMU only the record selector moves.
 * Holes have zero address. Two offsets above BAR0 denote stolen words.
 * Unit gates follow the step runner. Never probe an engine in reset. */
/* Bit 7 of 0x400108: a shader processor stopped. nouveau's nv50_gr_tp_trap and nv50_gr_mp_trap name the reason and the
 * instruction. They take the places of queue and unit registers that say nothing about a shader. Reads only.
 * Added for Apple's box filter, which faulted with nothing here to explain it (2026-12-29). */
static void mp_trap(struct gpu *g)
{
    static const uint8_t room[] = { 12, 13, 14, 15, 16, 17, 18, 19, 26, 27, 28, 4, 5 };
    static const uint8_t detail[] = { 0x14, 0x24, 0x70, 0x74 };
    if (!(rd(g, 0x400108) & 0x80)) return;
    uint32_t units = rd(g, 0x1540);
    unsigned n = 0;
    for (uint32_t tp = 0; tp < 16; ++tp) {
        uint32_t a = 0x40831c + (tp << 11), cause;
        if (!(units & 1u << tp) || !((cause = rd(g, a)) & 0x7fffffff)) continue;
        if (n == sizeof room) return;
        g->s.reg[room[n]] = a;
        g->s.value[room[n++]] = cause;
        for (uint32_t mp = 0; mp < 4; ++mp) {
            uint32_t base = 0x408100 + (tp << 11) + (mp << 7);
            if (!(units & 1u << (24 + mp)) || !rd(g, base + 0x14)) continue;
            for (unsigned i = 0; i < sizeof detail && n < sizeof room; ++i) {
                g->s.reg[room[n]] = base + detail[i];
                g->s.value[room[n++]] = rd(g, base + detail[i]);
            }
        }
    }
}

/* A page fault leaves six words behind 0x100c94, picked by bits 24-26 of 0x100c90 (nouveau nv50_fb_intr): the
 * channel's instance in words 1 and 2, the address in 3 to 5. Bit 31 is left set; only gpu_restart acknowledges. */
void gpu_vm_record(struct gpu *g)
{
    uint32_t at=rd(g,0x100c90);
    if (at==UINT32_MAX || !(at&0x80000000)) return;
    at&=0x00ffffff;
    for (unsigned i=0; i<6; ++i) {
        wr(g,0x100c90,at|i<<24);
        g->vm_fault[i]=rd(g,0x100c94);
    }
    wr(g,0x100c90,at);
}

int gpu_fault(struct gpu *g, uint32_t reason)
{
    static const uint32_t regs[] = {
        0x200, 0x1100, 0x100c90, 0x100c94, 0x100c80, 0x70000,
        0x2100, 0x2604, 0x3204, 0x3210, 0x3270, 0x3228, 0x3240, 0x3244,
        0x32ec, 0x32fc, 0x3330, 0x3334, IB_GET, IB_PUT,
        0x400100, 0x400108, 0x400110, 0x406800, 0x40032c, 0x400330,
        0x400380, 0x400384, 0x400388, 0x400700, GPU_SEM, SUFFIX + 20
    };
    _Static_assert(sizeof regs == sizeof g->s.reg, "snapshot size");
    if (g->s.lost) return -1;
    for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; ++i)
        g->s.reg[i] = g->s.value[i] = 0;
    g->s.lost = 1;
    g->s.reason = reason;
    for (unsigned i = 0; i < 6; ++i) g->vm_fault[i] = 0;
    uint32_t mc = rd(g, 0x200);
    for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; ++i) {
        uint32_t a = regs[i];
        if (a == 0x2604) a = gpu_slot(g);
        if (a == IB_GET || a == IB_PUT) a += gpu_ib_get(g) - IB_GET;
        if (i && mc == UINT32_MAX) break;
        if (a >= GPU_BASE) {
            if (!g->s.bound) continue;
            g->s.value[i] = ld(g, gpu_private(g, a));
        } else {
            if (((a >= 0x2000 && a < 0x4000) || a >= 0xc00000) && !(mc & FIFO_ON))
                continue;
            if (a >= 0x400000 && a < 0x410000 && (mc & GR_ON) != GR_ON)
                continue;
            g->s.value[i] = i ? rd(g, a) : mc;
        }
        g->s.reg[i] = a;
    }
    if (mc != UINT32_MAX && (mc & GR_ON) == GR_ON) mp_trap(g);
    /* Bit 1 of 0x400108: M2MF. nv50_gr_trap_handler prints these four. */
    for (unsigned i = 0; (g->s.value[21] & 2) && i < 4; ++i) {
        g->s.reg[12 + i] = 0x406804 + 4 * i;
        g->s.value[12 + i] = rd(g, 0x406804 + 4 * i);
    }
    if (mc != UINT32_MAX) gpu_vm_record(g);
    return -1;
}

/* Valid only with a live channel after the GR boot traps have been cleared. */
static int healthy(struct gpu *g)
{
    uint32_t mc = rd(g, 0x200);
    if (mc == UINT32_MAX || (mc & (FIFO_ON | GR_ON)) != (FIFO_ON | GR_ON))
        return gpu_fault(g, 0x200);
    if (rd(g, 0x1100) & 8) return gpu_fault(g, 0x1100);
    if (rd(g, 0x100c90) & 0x80000000u) return gpu_fault(g, 0x100c90);
    if (rd(g, 0x2100)) return gpu_fault(g, 0x2100);
    if (rd(g, 0x3228) & 0xe0000000u) return gpu_fault(g, 0x3228);
    if (!gpu_slot_is(g, gpu_slot(g), 0x80000000u | ((gpu_private(g, GPU_INST) + 0x4200) >> 8)))
        return gpu_fault(g, 0x2604);
    if (rd(g, 0x400100)) return gpu_fault(g, 0x400100);
    if (rd(g, 0x400108)) return gpu_fault(g, 0x400108);
    if (rd(g, 0x400110)) return gpu_fault(g, 0x400110);
    if (rd(g, 0x406800) & 0x7fffffffu) return gpu_fault(g, 0x406800);
    return 0;
}

/* The trap bits of 0x400108 for units that read or write memory: M2MF, VFETCH, CCACHE, TEXTURE, MP, PROP. */
enum { MEMORY_TRAPS = 0x002 | 0x004 | 0x010 | 0x040 | 0x080 | 0x100 };

/* Which losses are a bad memory access by the channel that was running, and safe to reset around. One batch is
 * outstanding and owners switch only when idle, so that channel's owner sent it. Anything else stays fatal. */
static int recoverable(struct gpu *g)
{
    uint32_t stat = g->s.value[20], trap = g->s.value[21];
    if ((stat & ~0x00200000u) || (trap & ~(uint32_t)MEMORY_TRAPS)) return 0;
    if (g->s.reason == 0x100c90) {
        /* The record must name this channel: instance address >> 12. */
        uint32_t inst = g->vm_fault[2] << 16 | (g->vm_fault[1] & 0xffff);
        return inst == gpu_private(g, GPU_INST) >> 12;
    }
    return (g->s.reason == 0x400100 || g->s.reason == 0x400108) && trap;
}

static int hung(uint32_t reason)
{
    return reason==IB_GET || reason==0x3270 || reason==0x400380 || reason==0x400384 || reason==0x400388 || reason==0x400700;
}

/* Two channels are on the chip and one is to blame. The fault record names its channel. For a stopped queue and a
 * marker that never came, the snapshot says whom the queue held; a video job is then the likelier one if it held nobody.
 * Any other trap, and a unit of GR that stays busy, is the drawing channel's: a player's video channel has no GR. */
static int beside_is_to_blame(struct gpu *g, unsigned other)
{
    const struct gpu_owner *o = &g->share.owner[other];
    const uint32_t why = g->s.reason;
    if (why == 0x100c90) {
        uint32_t inst = g->vm_fault[2] << 16 | (g->vm_fault[1] & 0xffff);
        return inst == (GPU_INST + other * g->share.stride) >> 12;
    }
    if (why != IB_GET && why != 0x3270 && why != GPU_SEM) return g->chid == 2;
    uint32_t held = g->s.value[9] != g->s.value[10] ? g->s.value[8] & 0x7f : 0; /* 0x3210, 0x3270, 0x3204 */
    if (!held) held = why != GPU_SEM && (g->chid == 2 ? g->pending : o->pending) ? 2 : g->chid;
    return held == o->chid && o->pending;
}

/* Child virtual addresses all fit 32 bits. Length is bytes, bit 31 is
 * NO_PREFETCH, and the IB cursor counts 8-byte entries, not dwords. */
static uint32_t descriptor(struct gpu *g, uint32_t slot, uint32_t va, uint32_t bytes)
{
    st(g, gpu_private(g, GPU_IB) + 8 * slot, va);
    st(g, gpu_private(g, GPU_IB) + 8 * slot + 4, bytes << 8);
    return (slot + 1) & (IB_COUNT - 1);
}

/* A zero sequence is reserved for a synchronous kernel-only copy. It
 * advances the hardware semaphore but no user fence or core reference. */
static int kick(struct gpu *g, uint32_t slot, uint64_t seq)
{
    /* Use a private counter for the hardware's 32-bit payload. Never accept
     * zero or reuse the previous value, even at a 64-bit core sequence wrap
     * of the low word. Host subchannel 0, VM DMA object 1, RELEASE, no IRQ. */
    uint32_t fence = g->fence == UINT32_MAX ? 1 : g->fence + 1;
    const uint32_t release[] = { (1u << 18) | 0x60, 1, (4u << 18) | 0x10,
                                 0, gpu_private(g,GPU_SEM), fence, 2 };
    for (unsigned i = 0; i < sizeof release / sizeof release[0]; ++i)
        st(g, gpu_private(g, SUFFIX) + i * 4, release[i]);
    slot = descriptor(g, slot, gpu_private(g,SUFFIX), sizeof release);
    if (gpu_flush(g)) return gpu_fault(g, 0x70000);
    if (ld(g, gpu_private(g, SUFFIX) + 20) != fence) return gpu_fault(g, SUFFIX + 20);
    if (healthy(g)) return -1;

    g->first = 0;
    g->s.put = slot;
    g->fence = fence;
    if (seq) g->pending = g->s.submitted = seq;
    g->deadline = now_ns(g) + WATCHDOG_NS;
    g->looked = 0;
    wr(g, gpu_ib_get(g) + 4, slot);
    return 0;
}

/* Commands ahead of the first batch on a new channel. A switch builds the
 * channel anew (2). That forgets the engine on each subchannel, and attaching
 * M2MF again left it without its memory objects (on the test Mac, 2026-12-31: 0x2100,
 * then a page fault in M2MF). The driver sets both once, when it starts, so
 * repeat what it set there. Numbers from tvk_private.h and tvk_device.c. */
static uint32_t prefix(struct gpu *g, uint32_t slot)
{
#define SET(sub, method, count) (((count) << 18) | ((sub) << 13) | (method))
    static const uint32_t copy[] = { SET(5u,0x180u,3u), 2, 1, 1, SET(5u,0x200u,1u), 1, SET(5u,0x21cu,1u), 1 },
        flat[] = { SET(4u,0x180u,4u), 2, 1, 1, 1 },
        compute[] = { SET(6u,0x1a0u,1u), 1, SET(6u,0x1b8u,6u), 1, 1, 1, 1, 1, 1 };
    _Static_assert(4 * 8 + sizeof copy + sizeof flat + sizeof compute <= SKIP, "fits ahead of the fence");
    uint32_t at = gpu_private(g, GPU_PUSH), seen = 0;
    zero_mem(g, at, SKIP);
    for (unsigned i = 0; g->first == 2 && i < g->binding_count; ++i) {
        const struct tvk_engine_object *o = g->bindings + i;
        const uint32_t *more = 0;
        uint32_t sub = 3, n = 0;
        const int e = gpu_video_unit(o->oclass);
        if (e >= 0) {
            /* nv98_video.c: bind, then every memory handle is the VM object. */
            const struct gpu_video_unit *u = gpu_video_units + e;
            /* A second name for the same engine. One binding each fits in SKIP, eight objects' worth did not
             * (review 2027-01-01). */
            if (seen & 1u << u->sub) continue;
            seen |= 1u << u->sub;
            st(g, at, SET(u->sub, 0u, 1u));
            st(g, at + 4, o->handle);
            st(g, at + 8, SET(u->sub, 0x180u, u->dmas));
            for (uint32_t j = 0; j < u->dmas; ++j) st(g, at + 12 + 4 * j, 0xbeef0201u);
            at += 12 + 4 * u->dmas;
            continue;
        }
        if (o->oclass == TVK_CLASS_2D) sub = 4, more = flat, n = sizeof flat / 4;
        else if (o->oclass == TVK_CLASS_M2MF) sub = 5, more = copy, n = sizeof copy / 4;
        else if (o->oclass == TVK_CLASS_COMPUTE) sub = 6, more = compute, n = sizeof compute / 4;
        if (seen & 1u << sub) continue; /* a second name for the same engine */
        seen |= 1u << sub;
        st(g, at, SET(sub, 0u, 1u));
        st(g, at + 4, o->handle);
        at += 8;
        for (uint32_t j = 0; j < n; ++j, at += 4) st(g, at, more[j]);
    }
#undef SET
    return descriptor(g, slot, gpu_private(g, GPU_PUSH), SKIP);
}

int gpu_submit(void *ctx, uint64_t cookie, uint64_t seq,
               const struct tvk_resolved_buffer *buffers, uint32_t count,
               const struct tvk_resolved_push *push, uint32_t n)
{
    struct gpu *g = ctx;
    if (g->shutdown || g->s.lost || g->s.level != 3 || !g->s.up || !g->s.bound ||
        g->pending || !cookie || cookie != g->ref || !seq ||
        !buffers || !count || count > TVK_MAX_SUBMIT_BUFFERS ||
        !push || !n || n > TVK_MAX_PUSHES)
        return -1;
    if (gpu_video_bound(g) && !g->video_mc) return -1; /* the engines are off */
    /* Core resolved the client's handles, access flags and buffer bounds.
     * Enforce hardware limits again before touching even an unpublished IB. */
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t va = push[i].gpu_va;
        uint32_t bytes = push[i].length;
        if ((va | bytes) & 3u || !bytes || bytes > TVK_MAX_PUSH_BYTES ||
            va < GPU_USER || va >= g->limit || bytes > g->limit - va)
            return -1;
    }
    if (healthy(g)) return -1;
    uint32_t slot = g->s.put;
    if (slot >= IB_COUNT || rd(g, gpu_ib_get(g)) != slot) return gpu_fault(g, IB_GET);
    if (ld(g, gpu_private(g, GPU_SEM)) != g->fence) {
        if (!gpu_app(g)) return gpu_fault(g,GPU_SEM);
        g->share.owner[gpu_role(g)].failed=1;
        return -1;
    }

    if (g->first) slot = prefix(g, slot);
    for (uint32_t i = 0; i < n; ++i)
        slot = descriptor(g, slot, (uint32_t)push[i].gpu_va, push[i].length);

    return kick(g, slot, seq);
}

/* A semaphore is client-GPU writable. Never release on the semaphore alone.
 * Require empty CACHE1 and the four idle words from first-work I-drain. This
 * is progress evidence, not a security boundary against hostile GPU methods. */
static uint32_t waiting_for(struct gpu *g)
{
    static const uint32_t idle[] = { 0x400380, 0x400384, 0x400388, 0x400700 };
    if (rd(g, gpu_ib_get(g)) != g->s.put) return IB_GET;
    int wrong = ld(g, gpu_private(g, GPU_SEM)) != g->fence;
    if (wrong && !gpu_app(g)) return GPU_SEM;
    /* With two channels on the chip these two positions belong to the one the queue holds (0x3204). */
    if ((gpu_beside(g) == GPU_OWNERS || (rd(g, 0x3204) & 0x7f) == (g->chid == 2 ? 2u : 1u)) &&
        rd(g, 0x3210) != rd(g, 0x3270)) return 0x3270;
    for (unsigned i = 0; g->chid != 2 && i < sizeof idle / sizeof idle[0]; ++i)
        if (rd(g, idle[i])) return idle[i];
    /* The marker passes once the queue has taken the methods; a video engine may still be at work. */
    for (uint32_t e = 0, held = g->video_mc ? gpu_video_bound(g) : 0; e < 3; ++e)
        if (held & 1u << e && rd(g, gpu_video_units[e].base + 0x04c) != g->video_idle[e])
            return gpu_video_units[e].base + 0x04c;
    return wrong ? GPU_SEM : 0;
}

/* Return 1 if still busy, 0 when quiescent, -1 on loss. The watchdog starts
 * at PUT. No user WAIT or spurious wakeup may reset it. */
static int sample(struct gpu *g)
{
    if (g->s.lost) return -1;
    if (!g->s.up || !g->s.bound)
        return g->pending ? gpu_fault(g, 0x2604) : 0;
    /* Without its fence a batch is not done, and one word of memory says so.
     * Faults and the watchdog are looked at once a millisecond, as when the
     * timer ran at that rate. With the fence, everything below decides. */
    if (g->pending && ld(g, gpu_private(g, GPU_SEM)) != g->fence) {
        uint64_t now = now_ns(g);
        if (g->looked && now - g->looked < LOOK_NS) return 1;
        g->looked = now;
    }
    if (healthy(g)) return -1;
    if (!g->pending) return 0;
    uint32_t reason = waiting_for(g);
    if (!reason) return healthy(g);
    /* Unsigned subtraction tolerates rollover of the monotonic clock. */
    if (now_ns(g) - (g->deadline - WATCHDOG_NS) >= WATCHDOG_NS) {
        /* Only the client's payload is missing. GET, CACHE1 and GR are idle. */
        if (gpu_app(g) && reason==GPU_SEM) {
            g->share.owner[gpu_role(g)].failed=1;
            return 0;
        }
        /* A hung video engine: switch the engines off and fail only the app that used them.
         * A stalled queue still needs the channel reset, which gpu_poll does for these. */
        if (gpu_app(g) && g->video_mc && gpu_video_bound(g)) {
            gpu_video_kill(g);
            if (reason != IB_GET && reason != 0x3270) {
                g->share.owner[gpu_role(g)].failed=1;
                return 0;
            }
        }
        return gpu_fault(g, reason);
    }
    return 1;
}

/* Safe from a callback. Leave the pending reference for gpu_poll or stop. */
int gpu_drain(struct gpu *g)
{
    /* A screen copy waits here for the picture before it, which is usually
     * all but finished. Sleeping 1 ms at once made such pictures up to 1 ms
     * late (found by the code read, 2026-12-30), so look ten times first. */
    enum { SOON = 10, TURNS = WATCHDOG_NS / (1000 * POLL_US) + SOON };
    for (unsigned i = 0; i <= TURNS; ++i) {
        int rc = sample(g);
        if (rc <= 0) return rc;
        if (i == TURNS)
            return gpu_fault(g, 0x200); /* monotonic clock failed to advance */
        delay_us(g, i < SOON ? SOON_US : POLL_US);
    }
    return -1;
}

/* The one to blame has the turn and the other channel is on the chip too. The reset stops both, so both jobs are lost.
 * The player's engines go off and its place is over; the one that draws gets a new channel and hears that it has to
 * set it up again. The same limit of three resets a minute as below. */
static int recover_both(struct gpu *g)
{
    const uint64_t now = now_ns(g);
    const unsigned slot = g->resets % 3, guilty = gpu_role(g);
    /* The desktop too, as in gpu_poll below: its job may have no number, a screen copy has none. */
    if (!g->recover || g->reset_failed || (!g->pending && guilty != GPU_DESKTOP) ||
        (!hung(g->s.reason) && g->s.reason != GPU_SEM && !recoverable(g)) ||
        (g->resets >= 3 && now - g->reset_time[slot] < 60000000000ull))
        return -1;
    gpu_video_kill(g);
    if (g->chid == 2) gpu_turn(g, gpu_beside(g));
    const unsigned drawer = gpu_role(g), player = gpu_beside(g);
    struct gpu_owner *p = &g->share.owner[player], *o = &g->share.owner[drawer];
    const uint64_t lost = p->pending, seq = g->pending;
    p->live = 0;
    p->chid = 0;
    p->pending = 0;
    p->failed = 1;
    ++p->resets;
    if (gpu_restart(g, g->ref)) {
        g->reset_failed = 1;
        g->pending = seq;
        g->s.lost = 1;
        return -1;
    }
    if (guilty == drawer && drawer != GPU_DESKTOP) o->failed = 1;
    g->reset_time[slot] = now;
    ++g->resets;
    ++o->resets;
    if (seq) {
        g->s.completed = seq;
        if (tvk_failed(&g->core, g->ref, seq)) return gpu_fault(g, IB_GET);
    } else g->rebind = 1; /* no job of its own to fail, but what it had set up is gone */
    if (lost) {
        gpu_turn(g, player);
        g->s.completed = lost;
        const int bad = tvk_failed(&g->core, p->ref, lost);
        gpu_turn(g, drawer);
        if (bad) return gpu_fault(g, IB_GET);
    }
    return g->s.lost ? -1 : 0;
}

/* Only the outer event loop may enter this path. Clear pending before
 * completion as reap can immediately drop pages and invalidate the VM. */
int gpu_poll(struct gpu *g)
{
    int rc = sample(g);
    if (rc < 0) {
        const unsigned other = gpu_beside(g);
        if (other < GPU_OWNERS) {
            const unsigned had = gpu_role(g);
            if (beside_is_to_blame(g, other)) gpu_turn(g, other);
            rc = recover_both(g);
            gpu_turn(g, had);
            return rc;
        }
        uint64_t seq = g->pending, now = now_ns(g);
        unsigned slot = g->resets % 3;
        int app=gpu_app(g);
        /* The desktop too: its hang used to take the chip until a restart. Its usual reason is the fence (an app's
         * missing fence alone never comes this far). A screen copy has no batch number (review 2027-01-02). */
        int hang=hung(g->s.reason) || (!app && g->s.reason==GPU_SEM);
        if (!g->recover || g->reset_failed || (!seq && app) || !g->s.bound ||
            (!hang && !recoverable(g)) ||
            (g->resets >= 3 && now - g->reset_time[slot] < 60000000000ull))
            return -1;
        /* gpu_restart starts by stopping the video engines, and gpu_video_stop refuses while a batch of a video
         * channel is pending, which it always is here. So a fault that was meant to be recovered never was. The
         * batch is given up anyway: switch the engines off as the hang path does (review 2027-01-01). */
        if (g->video_mc && gpu_video_bound(g)) gpu_video_kill(g);
        if (gpu_restart(g, g->ref)) {
            g->reset_failed = 1; /* never retry a partial reset */
            g->pending = seq;
            g->s.lost = 1;
            return -1;
        }
        if (app) g->share.owner[gpu_role(g)].failed=1;
        g->reset_time[slot] = now;
        ++g->resets;
        ++g->share.owner[gpu_role(g)].resets;
        if (seq) {
            g->s.completed = seq;
            if (tvk_failed(&g->core, g->ref, seq)) return gpu_fault(g, IB_GET);
        } else g->rebind = 1; /* no batch to fail, but what the desktop had set up is gone */
        return g->s.lost ? -1 : 0;
    }
    if (!rc && g->pending) {
        uint64_t seq = g->pending;
        g->pending = 0;
        g->s.completed = seq;
        if ((gpu_app(g) && g->share.owner[gpu_role(g)].failed ? tvk_failed : tvk_completed)(&g->core, g->ref, seq)) return gpu_fault(g, IB_GET);
    }
    return g->s.lost ? -1 : 0;
}

/* With two jobs on the chip, has either of them raised a fault? The same words as healthy(), which makes it final. */
int gpu_trouble(struct gpu *g)
{
    if (!g->share.side || g->s.lost || !gpu_busy(g)) return 0;
    return (rd(g, 0x1100) & 8) || (rd(g, 0x100c90) & 0x80000000u) || rd(g, 0x2100) || (rd(g, 0x3228) & 0xe0000000u) ||
           rd(g, 0x400100) || rd(g, 0x400108) || rd(g, 0x400110) || (rd(g, 0x406800) & 0x7fffffffu);
}
/* Before a request touches the chip: a fault of a job that is still running is recovered like one that gpu_poll finds.
 * Otherwise the request would trip over it, and that is final (review 2027-01-02). One that is raised while the request
 * itself works, for some microseconds, still is. */
int gpu_look(struct gpu *g)
{
    if (!gpu_trouble(g)) return 0;
    const unsigned had = gpu_role(g);
    if (!g->pending) gpu_turn(g, gpu_beside(g));
    g->looked = 0; /* now, not at the next millisecond */
    gpu_poll(g);
    gpu_turn(g, had);
    return g->s.lost ? -1 : 0;
}

int gpu_sync(struct gpu *g)
{
    gpu_drain(g);
    /* An app whose marker never came is given up in there. Look again in full, or gpu_poll says "still busy" and the
     * fault below takes the chip from everybody (review 2027-01-02). */
    g->looked = 0;
    if (gpu_poll(g)) return -1;
    return g->pending ? gpu_fault(g, IB_GET) : 0;
}

/* Match tvk_device.c initial state and tvk_cmd_meta.c eng2d_surface.
 * NV50_2D tiled WIDTH sets the pitch, BLIT width limits visible pixels.
 * Do not trust inherited clipping, conditional rendering or DMA selection. */
#define M2(method,count) (((count) << 18) | (4u << 13) | (method))
#define SERIALIZE ((1u << 18) | (3u << 13) | 0x110u), 0
#define SHOW_PUSH (GPU_PUSH + 256u)
static uint32_t show_copy(struct gpu *g, uint32_t at, uint32_t src, uint32_t tile,
                          uint32_t width, uint32_t dst, uint32_t panel)
{
    const uint32_t words[] = {
        SERIALIZE,
        M2(0x88c,1), 0,                  /* point sampling */
        M2(0x230,5), 0xcf, 0, tile, 1, 0,
        M2(0x248,4), width, 800, 0, src,
        M2(0x200,5), 0xcf, 0, panel, 1, 0,
        M2(0x218,4), 2048, 800, 0, dst,
        M2(0x8b0,4), 0, 0, 1280, 800,
        M2(0x8c0,4), 0, 1, 0, 1,
        M2(0x8d0,4), 0, 0, 0, 0,
        SERIALIZE
    };
    _Static_assert(sizeof words <= 256, "copy packet");
    for (unsigned i = 0; i < sizeof words / 4; ++i) st(g, at + i*4, words[i]);
    return at + sizeof words;
}

/* The service has already resolved the generation and handle. Recheck
 * the entire padded footprint against a live allocation in this VM. */
static int show_source(struct gpu *g, uint64_t src, uint32_t tile)
{
    if ((tile != 0x30 && tile != 0x40) || (src & 255) || src < GPU_USER ||
        src >= GPU_VA_END || (src >= g->limit && !gpu_is_scatter(g,src))) return 0;
    uint32_t bytes = 5120u * (tile == 0x30 ? 800u : 832u);
    for (unsigned i = 0; i < g->core.object_count; ++i) {
        struct tvk_object *o = g->objects + i;
        if (o->used && o->open && o->client + 1 == (g->s.active & 65535) &&
            o->domain == TVK_DOMAIN_VRAM && o->kind == 0x70 &&
            !(o->flags & TVK_BUF_SYSTEM) && src >= o->gpu_va &&
            bytes <= o->size && src - o->gpu_va <= o->size - bytes)
            return 1;
    }
    return 0;
}

int gpu_show(struct gpu *g, uint64_t src, uint32_t tile, uint32_t slot)
{
    /* Rebind the two known classes before issuing methods on their
     * subchannels. No user-supplied packet, pitch or destination. */
    const uint32_t setup[] = {
        (1u << 18) | (3u << 13), 0xbeef5097,
        M2(0,1), 0xbeef502d,
        M2(0x180,4), 2, 1, 1, 1,
        M2(0x2ac,1), 3, M2(0x290,1), 0, M2(0x29c,1), 0,
        M2(0x888,1), 1, M2(0x26c,1), 1
    };
    _Static_assert(SHOW_PUSH + sizeof setup + 512 <= GPU_PUSH + TVK_PAGE_SIZE,
                   "display commands fit read-only private page");
    if (gpu_app(g) || g->shutdown || g->s.lost || !g->s.up || !g->s.bound || !g->ref ||
        g->s.level != 3 || (g->first && !g->share.mode) || g->pending || g->rebind ||
        slot >= g->show_slots ||
        !show_source(g, src, tile)) return -1;
    unsigned bound = 0;
    for (unsigned i = 0; i < g->binding_count; ++i) {
        const struct tvk_engine_object *o = g->bindings + i;
        if (o->handle == 0xbeef502d && o->oclass == TVK_CLASS_2D) bound |= 1;
        if (o->handle == 0xbeef5097 && o->oclass == TVK_CLASS_3D) bound |= 2;
    }
    if (bound != 3 || g->s.put >= IB_COUNT) return -1;
    /* A fault that is already there, or a fence that no longer matches, goes the same way as a copy that fails.
     * Anything else still busy is no fault: the copy is just not made (review 2027-01-02). */
    if (healthy(g)) goto failed;
    const uint32_t busy = waiting_for(g);
    if (busy == GPU_SEM) { gpu_fault(g, busy); goto failed; }
    if (busy) return -1;
    for (unsigned i = 0; i < sizeof setup / 4; ++i) st(g, SHOW_PUSH + i*4, setup[i]);
    /* Panel: tiles of 32 rows, 8192 bytes a row (0x610b24 = 0x8003 on the test Mac). */
    uint32_t end = show_copy(g, SHOW_PUSH + sizeof setup, (uint32_t)src, tile, 1280,
                             GPU_SHOW_BASE + slot * GPU_SHOW_BYTES, 0x30);
    /* A display copy can be the first PUT after rebinding WindowServer. */
    uint32_t put=g->s.put;
    if (g->first) put = prefix(g, put);
    if (kick(g, descriptor(g, put, SHOW_PUSH, end - SHOW_PUSH), 0)) goto failed;

    /* Synchronous CHID 1. Hardware makes progress without the timer.
     */
    for (unsigned i = 0; i <= WATCHDOG_NS / 10000u; ++i) {
        if (healthy(g)) break;
        uint32_t reason = waiting_for(g);
        if (!reason) { if (healthy(g)) { gpu_fault(g, IB_GET); break; } return 0; }
        if (now_ns(g) - (g->deadline - WATCHDOG_NS) >= WATCHDOG_NS) { gpu_fault(g, reason); break; }
        /* Alone on the chip a copy is soon done. Behind a picture of the player's it can take milliseconds, so
         * look less often then. It made no measurable difference on the test Mac with tvkflip=1 (2027-01-02). */
        delay_us(g, i < 40 ? 10 : SOON_US);
    }
failed:
    /* The copy failed. The chip is restarted if that is allowed, and the caller still hears of the copy. */
    if (!g->s.lost) gpu_fault(g, IB_GET);
    gpu_poll(g);
    return -1;
}

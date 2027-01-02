/*
 * Only the measured MCP89 configuration may consume this context program.
 * The 2026-12-24 failure on the test Mac happened even with an empty runlist:
 * an uncleared slot let the idle FIFO load junk. In particular CHID 0
 * must be cleared despite looking enabled at boot. Never bind it.
 * Adapted from MIT nouveau nv50_fifo_init, nv50_gr_init and first-work.
 * Source hashes and notices accompany the generated data below.
 */
#include "tvk_hw.h"
#include "video.h"
#include "chip-nvaf.inc"

#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define MC 0x200u
#define GR 0x201000u
#define FIFO 0x100u
#define UNITS 0xf7030003u
#define ALL 0xffffffffu
#define FW_SLOT 0x800fda42u

_Static_assert(COUNT(program) == 152 && COUNT(context) == 1544, "NVAF image");
_Static_assert(GPU_CTX + 0x56000 <= GPU_USER, "GR context reserved");

static int idle(struct gpu *g)
{
    static const uint32_t status[] = {0x400380,0x400384,0x400388,0x400700};
    for (unsigned i=0; i<COUNT(status); ++i)
        if (gpu_wait(g,status[i],ALL,0)) return -1;
    return 0;
}

static int fifo_faults(struct gpu *g)
{
    return rd(g,0x140) || rd(g,0x1140) || rd(g,0x2140) || rd(g,0x2100)
        || (rd(g,0x3228) & 0xe0000000)
        || (rd(g,0x32ec) & 0x100) || rd(g,0x1540)!=UNITS;
}

static int faults(struct gpu *g)
{
    return fifo_faults(g) || (rd(g,0x100c90) & 0x80000000);
}

/* nouveau nv50_gr_trap_handler's acknowledgements, for the units that touch memory. Switching GR off does not
 * clear them all: an M2MF fault outlived a restart (2026-12-31). The engine is not resumed; the reset follows. */
static void trap_ack(struct gpu *g)
{
    uint32_t trap=rd(g,0x400108), units=rd(g,0x1540);
    if (!trap) return;
    wr(g,0x400500,0);
    if (trap&0x002) {
        wr(g,0x400040,2);
        wr(g,0x400040,0);
        wr(g,0x406800,0xc0000000);
    }
    if (trap&0x004) wr(g,0x400c04,0xc0000000);
    if (trap&0x010) wr(g,0x405018,0xc0000000);
    for (unsigned tp=0; tp<16; ++tp) {
        if (!(units&1u<<tp)) continue;
        if (trap&0x040) wr(g,0x408600+(tp<<11),0xc0000000);
        if (trap&0x080) {
            for (unsigned mp=0; mp<4; ++mp)
                if (units&1u<<(24+mp)) wr(g,0x408114+(tp<<11)+(mp<<7),0);
            wr(g,0x40831c+(tp<<11),0xc0000000);
        }
        if (trap&0x100) wr(g,0x408708+(tp<<11),0xc0000000);
    }
    wr(g,0x400108,trap);
    wr(g,0x400100,rd(g,0x400100));
}

/* Called under exclusive ownership after display verification, BEFORE
 * touching any arena byte. No GR reads until both power bits are set. */
int gpu_preflight(struct gpu *g)
{
    if (g->s.level<2 || g->s.lost || g->s.up || g->s.bound || g->pending) return -1;
    if (rd(g,0)!=0x0af000a2 || rd(g,MC)!=0xc0912111 ||
        rd(g,0x100e10)!=GPU_PHYS>>12 || rd(g,0x100e14)!=0x10000)
        return gpu_fault(g,0x100);
    uint32_t slot=rd(g,0x2600), list=rd(g,0x32f4);
    if (faults(g) || (slot && slot!=FW_SLOT) || (rd(g,0x2500)&1) ||
        (list && list!=GPU_LIST>>12) ||
        (rd(g,0x32ec) & ~0x1000u) || /* 0x1000 stays after an empty fetch, seen on a wake (2026-12-31) */
        rd(g,0x100c08) || rd(g,0x100c14))
        return gpu_fault(g,0x101);
    /* Ignore noise only in disabled entries. After our own eviction
     * DMA GET/PUT may retain old values, but no slot is enabled. */
    for (unsigned i=1; i<128; ++i)
        if (rd(g,0x2600+4*i)&0x80000000) return gpu_fault(g,0x102);
    if (slot==FW_SLOT) {
        if (list || rd(g,0x3204) || rd(g,0x3240) || rd(g,0x3244) ||
            rd(g,0x3320) || rd(g,0x3328) || rd(g,0x3330) || rd(g,0x3334))
            return gpu_fault(g,0x103);
        /* The inherited sticky bus fault was present before first-work.
         * A new one after this single acknowledgement must remain visible. */
        if (rd(g,0x1100)&8) {
            wr(g,0x1100,8);
            delay_us(g,1000);
        }
    }
    return (rd(g,0x1100)&8) ? gpu_fault(g,0x104) : 0;
}

static int gr_ok(struct gpu *g, int initialized)
{
    if (faults(g) || rd(g,0x400100)) return 0;
    uint32_t trap=rd(g,0x400108), dispatch=rd(g,0x406800)&0x7fffffff;
    /* GR power-on residue: 6 measured by graphics-on.step, 4 on both starts
     * after the panic of 2026-12-30. Trap 2 with 2 is an M2MF fault that
     * outlived a restart and kept the desktop off (2026-12-31). upload() acknowledges these like nouveau
     * and the check after it accepts none. */
    if ((trap || dispatch) && (initialized || !trap || trap>3 || dispatch>7)) return 0;
    if (initialized && (rd(g,0x400138) || rd(g,0x40013c))) return 0;
    return !(rd(g,0x1100)&8);
}

static int fifo_init(struct gpu *g)
{
    wr(g,0x400138,0);
    wr(g,0x40013c,0);
    wr(g,0x100c90,0x089d1fff); /* fault reporting as in C-fifo */
    wr(g,0x2500,0);
    wr(g,MC,rd(g,MC)&~FIFO);
    if (gpu_wait(g,MC,FIFO,0)) return gpu_fault(g,0x110);
    delay_us(g,1000);
    wr(g,MC,rd(g,MC)|FIFO);
    if (gpu_wait(g,MC,FIFO,FIFO)) return gpu_fault(g,0x111);
    wr(g,0x250c,0x6f3cfc34);
    wr(g,0x2044,0x01003fff);
    wr(g,0x2100,ALL);
    wr(g,0x2140,0); /* Poll only, including on the first reset. */
    for (unsigned i=0; i<128; i++) wr(g,0x2600+4*i,0);
    for (unsigned i=0; i<128; i++)
        if (rd(g,0x2600+4*i)) return gpu_fault(g,0x112);
    wr(g,0x32f4,GPU_LIST>>12);
    wr(g,0x32ec,0);
    if (gpu_wait(g,0x32ec,0x100,0) || !gr_ok(g,0)) return gpu_fault(g,0x113);
    wr(g,0x3200,1);
    wr(g,0x3250,1);
    wr(g,0x2500,1);
    delay_us(g,10000);
    if (rd(g,0x3210) || rd(g,0x3270) || !gpu_slot_is(g,0x2604,0) || !gr_ok(g,0))
        return gpu_fault(g,0x114);
    return 0;
}

int gpu_fifo_clean(struct gpu *g)
{
    if (!g->s.up || g->s.lost || g->pending || g->s.bound) return gpu_fault(g,0xd008);
    return fifo_init(g);
}

static int upload(struct gpu *g)
{
    static const uint32_t traps[] = {
        0x400804,0x406800,0x400c04,0x401800,0x405018,0x402000,
        0x408600,0x408708,0x40831c,0x408e00,0x408f08,0x408b1c
    };
    if (idle(g) || !gr_ok(g,0)) return gpu_fault(g,0x120);
    wr(g,0x400138,0);
    wr(g,0x40013c,0);
    wr(g,0x40008c,4); /* hardware context switch */
    for (unsigned i=0; i<COUNT(traps); ++i) wr(g,traps[i],0xc0000000);
    wr(g,0x400108,ALL);
    wr(g,0x400100,ALL);
    wr(g,0x400500,0x10001);
    wr(g,0x400324,0);
    for (unsigned i=0; i<COUNT(program); ++i) wr(g,0x400328,program[i]);
    for (unsigned r=0x400824; r<0x400834; r+=4) wr(g,r,0);
    wr(g,0x40032c,0);
    wr(g,0x400330,0);
    wr(g,0x402cc0,0);
    wr(g,0x402ca8,2);
    for (unsigned r=0x402c20; r<0x402ca0; r+=4) wr(g,r,0);
    return gr_ok(g,1) ? 0 : gpu_fault(g,0x121);
}

int gpu_up(struct gpu *g)
{
    if (g->s.level<2 || g->s.lost || g->s.up || g->s.bound || g->pending) return -1;
    st(g,GPU_LIST,1);
    if (gpu_flush(g) || ld(g,GPU_LIST)!=1 || rd(g,MC)!=0xc0912111 ||
        faults(g) || (rd(g,0x1100)&8)) return gpu_fault(g,0x105);
    wr(g,MC,rd(g,MC)|GR);
    if (gpu_wait(g,MC,GR,GR) || idle(g) || !gr_ok(g,0) ||
        (rd(g,0x40032c)&0x80000000) || (rd(g,0x400330)&0x80000000))
        return gpu_fault(g,0x106);
    if (fifo_init(g)) return -1;
    return upload(g);
}

int gpu_context(struct gpu *g)
{
    if (!g->s.up || g->s.lost || g->s.bound || g->pending) return -1;
    if (g->restoring) return 0; /* keep the evicted GR image */
    zero_mem(g,gpu_private(g, GPU_CTX),0x56000);
    for (unsigned i=0; i<COUNT(context); ++i)
        st(g,gpu_private(g, GPU_CTX)+context[i].offset,context[i].value);
    if (gpu_flush(g)) return gpu_fault(g,0x122);
    for (unsigned i=0; i<COUNT(context); ++i)
        if (ld(g,gpu_private(g, GPU_CTX)+context[i].offset)!=context[i].value)
            return gpu_fault(g,0x123);
    return 0;
}

/* No attempts to restore noisy firmware slots. Leave PFIFO powered,
 * empty and disabled. GR-off after eviction still needs hardware proof. */
int gpu_down(struct gpu *g)
{
    if (!g->s.up || g->s.lost || g->s.bound || g->pending) return -1;
    if (gpu_video_stop(g)) return gpu_fault(g,0x133);
    if ((rd(g,MC)&GR)!=GR || rd(g,0x2600) || !gpu_slot_is(g,0x2604,0) || (g->share.side && !gpu_slot_is(g,0x2608,0)) || rd(g,0x32ec) ||
        (rd(g,0x40032c)&0x80000000) || (rd(g,0x400330)&0x80000000) ||
        idle(g) || !gr_ok(g,1)) return gpu_fault(g,0x130);
    wr(g,0x2500,0);
    wr(g,0x3250,0);
    wr(g,0x3200,0);
    if (((rd(g,0x2500)|rd(g,0x3250)|rd(g,0x3200))&1) || idle(g) || !gr_ok(g,1))
        return gpu_fault(g,0x131);
    wr(g,MC,rd(g,MC)&~GR);
    if (gpu_wait(g,MC,GR,0) || faults(g) || (rd(g,0x1100)&8))
        return gpu_fault(g,0x132);
    return 0;
}

/* Exclusive outer lock. For a stalled shader normal eviction cannot drain.
 * Stop fetching before dropping GR. Linux 6.12 nvkm/subdev/mc/gt215.c
 * supplies the two PMC masks. fifo_init resets PFIFO and clears ALL slots.
 * Preserve the directory, wired pages, user BOs and core channel generation. */
int gpu_restart(struct gpu *g, uint64_t ref)
{
    uint64_t cookie;
    if (g->shutdown || !g->recover || g->s.level != 3 || !g->s.active)
        return -1;
    /* The checks below want the power register without the video engines. */
    if (gpu_video_stop(g)) return -1;
    if (g->s.bound) {
        if (!g->s.up || !ref || ref != g->ref || rd(g,0)!=0x0af000a2 ||
            rd(g,MC)!=(0xc0912111u|GR) || rd(g,0x1540)!=UNITS ||
            rd(g,0x100e10)!=GPU_PHYS>>12 || rd(g,0x100e14)!=0x10000 ||
            rd(g,0x2600) || !gpu_slot_is(g,gpu_slot(g),0x80000000u|((gpu_private(g,GPU_INST)+0x4200)>>8)) ||
            rd(g,0x32f4)!=(GPU_LIST+(g->chid==2?0x1000u:0u))>>12 || fifo_faults(g) || (rd(g,0x1100)&8))
            return -1;
        /* The player's channel beside this one, which gpu_poll has just given up. */
        const int beside=g->share.side && g->chid!=2 && rd(g,0x2608)&0x80000000u;
        for (unsigned i=1; i<128; ++i)
            if (0x2600+4*i!=gpu_slot(g) && !(i==2 && beside) && rd(g,0x2600+4*i)&0x80000000u) return -1;
        wr(g,0x2500,0);
        wr(g,0x3250,0);
        wr(g,0x3200,0);
        if ((rd(g,0x2500)|rd(g,0x3250)|rd(g,0x3200))&1) return -1;
        if (beside) wr(g,0x2608,0);
        wr(g,gpu_slot(g),0);
        if (!gpu_slot_is(g,gpu_slot(g),0) || (beside && !gpu_slot_is(g,0x2608,0))) return -1;
        trap_ack(g);
        wr(g,MC,0xc0912111u);
        delay_us(g,1000);
        if (rd(g,MC)!=0xc0912111u) return -1;
        g->s.up = g->s.bound = 0;
        g->pending = 0;
    }
    /* With GR off nothing can fault any more, so this acknowledgement holds. */
    uint32_t vm=rd(g,0x100c90);
    if (vm&0x80000000) wr(g,0x100c90,vm);
    g->s.lost = 0;
    if (gpu_up(g)) return gpu_fault(g,0xd010);
    g->s.up = 1;
    if (ref && gpu_channel_create(g,g->s.active,ref,g->bindings,g->binding_count,&cookie))
        return gpu_fault(g,0xd011);
    return 0;
}

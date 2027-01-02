#ifndef TVK_HW_H
#define TVK_HW_H
#ifdef __cplusplus
extern "C" {
#endif
#include "tvk_core.h"
#include "tvk_control.h"
/* Only the upper edge varies. Arenas above 64 MiB need the full table. */
#define GPU_BASE 0x4000000u
#define GPU_END 0x5000000u
#define GPU_DIRECT_END 0x6000000u
#define GPU_SHORT_END 0x8000000u
#define GPU_96_END 0xa000000u
#define GPU_128_END 0xc000000u
/* The top 8 MiB stay untouched: the firmware slot decodes to 0x0fda4200. */
#define GPU_MAX_END 0xf800000u
#define GPU_PT (GPU_BASE+0x21000u)
#define GPU_USER (GPU_BASE+0x100000u)
#define GPU_INST (GPU_BASE+0x10000u)
#define GPU_LIST (GPU_BASE+0x62000u)
#define GPU_IB (GPU_BASE+0x64000u)
#define GPU_PUSH (GPU_BASE+0x66000u)
#define GPU_SEM (GPU_BASE+0x68000u)
#define GPU_NOTE (GPU_BASE+0x6e000u)
#define GPU_CTX (GPU_BASE+0x80000u)
#define GPU_PHYS 0xaf000000u
#define GPU_SYS 0x10000000u
#define GPU_FULL_PT 0x100000u
/* Legacy scatter below wired VA. Above 96 MiB use the last 128 MiB of VA. */
#define GPU_SCATTER 0x0a000000u
#define GPU_CHUNK 0x10000u
#define GPU_LEGACY_SLOTS ((GPU_SYS - GPU_SCATTER) / GPU_CHUNK)
#define GPU_VA_END 0x20000000u
#define GPU_HIGH_SCATTER 0x18000000u
#define GPU_SLOTS ((GPU_VA_END - GPU_HIGH_SCATTER) / GPU_CHUNK)
/* The move window (round 9, piece 2): a second page directory entry covers
 * [GPU_MOVE_BASE, GPU_MOVE_END), where movable pictures get their address.
 * The address is divorced from the backing: entries point at whatever
 * stolen pages are free, or at wired system pages while moved out. */
#define GPU_MOVE_BASE GPU_VA_END
#define GPU_MOVE_END 0x40000000u
#define GPU_MOVE_SLOTS ((GPU_MOVE_END - GPU_MOVE_BASE) / GPU_CHUNK)
struct gpu_move {
 uint32_t pages; /* pages in the allocation, only on its first slot */
 struct gpu_system *sys; /* wired backing while moved out, first slot only */
};
struct gpu_chunk {
 uint16_t first; /* physical page index, zero means free (full PT occupies index 0) */
 uint16_t count; /* mapped pages in the entire buffer, only on its first slot */
};
struct gpu_system {
 struct gpu_system *next;
 uint64_t *dma;
 uint32_t va, size, scatter;
 uint32_t imported; /* the caller's own pages, wired, not ours */
};
struct gpu_io {
 void *ctx;
 uint32_t (*rd)(void*,uint32_t);
 void (*wr)(void*,uint32_t,uint32_t);
 uint32_t (*load)(void*,uint32_t);
 void (*store)(void*,uint32_t,uint32_t);
 void (*zero)(void*,uint32_t,uint32_t);
 uint64_t (*now)(void*); /* ns */
 void (*delay)(void*,uint32_t); /* us */
 int (*safe)(void*); /* 0 safe */
};
/* The player's place is for our own video programs, beside an app that keeps the chip while it is open (2027-01-01).
 * It exists only when share.owners is 3. */
enum { GPU_DESKTOP, GPU_APP, GPU_PLAYER, GPU_OWNERS };
struct gpu_owner {
    uint32_t id, initialized, count, rebind, failed, resets;
    uint64_t ref, submitted, completed;
    struct tvk_engine_object objects[TVK_MAX_CHANNEL_OBJECTS];
    /* tvkside=1: this owner's channel is still on the chip while another has the turn, with the job it may have running.
     * At most one owner is like this. Everything else in this file works on the one that has the turn. */
    uint32_t live, chid, put, fence, first;
    uint64_t pending, deadline, looked;
};
/* Resets that cost this owner a batch. An app's reset leaves the desktop's
 * finished pictures as they were. */
#define gpu_owner_resets(g,role) ((g)->share.mode ? (g)->share.owner[role].resets : (g)->resets)
/* Count contended desktop grants only. With no rival either side runs. */
static inline int gpu_yield_turn(unsigned app,unsigned rival,unsigned streak) {
    return rival && (app ? streak<8 : streak>=8);
}
/* The desktop draws one picture in several batches and waits for each. An app's
 * call waits while the desktop is at it, or within `grace` of its last batch,
 * and never longer than `most`. All in the caller's time units. */
static inline int gpu_hold_app(uint64_t now,uint64_t asked,uint64_t quiet,unsigned busy,
                               uint64_t grace,uint64_t most) {
    return grace && now-asked<most && (busy || now-quiet<grace);
}
struct gpu_dispatch {
    struct gpu_owner owner[GPU_OWNERS];
    uint32_t mode, sleeping, stride;
    uint32_t owners; /* places in use, 2 or 3. Set before gpu_share_enable; 0 means 2 */
    uint32_t side; /* tvkside=1: a player's video channel stays on the chip beside the desktop's. Set before enable */
    uint32_t refused, held_objects, held_arena; /* why the app got nothing: 1 objects, 2 imports, 3 its share, 4 system */
};

struct gpu {
 struct gpu_dispatch share;
 uint32_t private_offset, restoring;
 struct gpu_io io;
 struct gpu_status s;
 uint32_t vm_fault[6]; /* the chip's page fault record at the last loss, zero without one */
 struct tvk_core core;
 struct tvk_client clients[4];
 struct tvk_object objects[1024];
 uint32_t limit, requested_limit; /* effective limit fixed before registration */
 uint16_t pages[(GPU_MAX_END-GPU_USER)/TVK_PAGE_SIZE];
 uint64_t occupied[(GPU_MAX_END-GPU_USER)/TVK_PAGE_SIZE/64];
 /* Direct grants survive allocator resets as permanently excluded pages. */
 uint64_t exposed[(GPU_DIRECT_END-GPU_END)/TVK_PAGE_SIZE/64];
 /* Pinned across successive clients and VM rebuilds. Zero disables presentation. */
 uint32_t show_slots;
 uint32_t prefer_direct;
 uint32_t scatter_mode; /* 0 disabled, 1 fallback, 2 forced shuffle */
 struct gpu_chunk chunks[GPU_SLOTS];
 void (*log_arena)(void *,uint64_t size,uint32_t kind,uint32_t va,
                   uint32_t free_pages,uint32_t longest);
 uint32_t arena_refusals, scatter_logged;
 struct gpu_system *system;
 struct gpu_system *(*wire)(void *,uint32_t);
 int (*unwire)(struct gpu_system *); /* both kinds; nonzero when the pages had to be kept */
 uint32_t system_lost; /* pages were kept: no more system memory until a restart */
 struct gpu_system *(*wire_user)(void *,uint64_t,uint32_t); /* null unless tvkimport=1 */
 /* CPU copy for a relocation: one page between a stolen offset and a wired
  * system allocation, through the glue's own mappings of both.
  * to_system != 0 copies stolen -> system. Null until the glue offers it. */
 int (*move_copy)(void *,uint32_t,struct gpu_system *,uint32_t,int);
 uint32_t move_pt; /* stolen address of the move window's page table, 0 if none */
 uint32_t moving; /* a relocation is in flight; relocations never nest */
 struct gpu_move move[GPU_MOVE_SLOTS];
 void (*log_refusal)(void *,const char *,uint64_t); /* refusal rule and page, may be null */
 uint32_t refusals_logged; /* refusal lines emitted; hw/memory.c caps the total */
 void (*prepare_submit)(void *,const struct tvk_resolved_buffer *,uint32_t);
 uint64_t ref,pending,deadline;
 uint32_t chid; /* the bound channel's number: 1, or 2 for a player's video beside the desktop. 0 counts as 1 */
 uint64_t looked; /* when a running batch last had its registers read, 0 before the first time */
 uint32_t fence,first,shutdown;
 uint32_t recover, resets, binding_count, rebind, reset_failed;
 uint64_t reset_time[3];
 uint32_t video_mc; /* PMC enable before the video engines came on, 0 when they are off */
    uint32_t video_idle[3]; /* what each engine's busy register (0x04c) read when it had nothing to do */
 uint32_t slot_more;      /* bits 24 to 30 seen in the channel table, see gpu_slot_is */
 uint32_t video_seen[3][4]; /* per engine at the last start: 0x12c, 0x108, 0x008, 0x100c90 */
 uint32_t video_clock[6];  /* at the last start: 0x41a4, 0x471c, 0xe820, 0xe824, 0xe8a0, 0xe8a4 */
 struct tvk_engine_object bindings[TVK_MAX_CHANNEL_OBJECTS];
};
static inline uint32_t gpu_private(const struct gpu *g, uint32_t address) {
 return address + g->private_offset;
}
/* The registers of the bound channel: its slot, and its queue's read position (the write position follows it). */
static inline uint32_t gpu_slot(const struct gpu *g) { return g->chid == 2 ? 0x2608u : 0x2604u; }
static inline uint32_t gpu_ib_get(const struct gpu *g) { return g->chid == 2 ? 0xc04088u : 0xc02088u; }
/* The owner whose channel is on the chip without having the turn, or GPU_OWNERS. */
static inline unsigned gpu_beside(const struct gpu *g) {
 unsigned i = 0;
 while (i < GPU_OWNERS && !g->share.owner[i].live) ++i;
 return i;
}
/* Is any job on the chip? g->pending alone is only the one that has the turn. */
static inline int gpu_busy(const struct gpu *g) {
 unsigned i = gpu_beside(g);
 return g->pending || (i < GPU_OWNERS && g->share.owner[i].pending);
}
int gpu_share_enable(struct gpu *,unsigned);
int gpu_enroll(struct gpu *,unsigned);
int gpu_select(struct gpu *,uint32_t);
/* Give the turn to another owner in our books only, without touching the chip. For a channel that is on the chip beside
 * this one, and back again. Returns who had it. */
unsigned gpu_turn(struct gpu *,unsigned role);
/* Wait for the other channel's job. The core is not told yet, so this is safe from a callback. */
int gpu_drain_beside(struct gpu *);
/* Take the other channel off the chip. It is made again when its owner has the next turn. */
int gpu_retire_beside(struct gpu *);
int gpu_depart(struct gpu *,unsigned);
int gpu_power(struct gpu *,uint32_t *,int);
int gpu_shared_request(struct gpu *,uint32_t,const void *,size_t,void *,size_t);
int gpu_finish_mapping(struct gpu *,uint64_t);
/* Whose turn it is. Nobody's counts as the desktop's. */
static inline unsigned gpu_role(const struct gpu *g) {
 for (unsigned i = GPU_APP; g->share.mode && g->s.active && i < GPU_OWNERS; i++)
  if (g->s.active == g->share.owner[i].id) return i;
 return GPU_DESKTOP;
}
/* Anyone but the desktop. */
static inline int gpu_app(const struct gpu *g) { return gpu_role(g) != GPU_DESKTOP; }
static inline uint32_t gpu_scatter_base(const struct gpu *g) {
 return g->limit > GPU_96_END ? GPU_HIGH_SCATTER : GPU_SCATTER;
}
static inline int gpu_is_scatter(const struct gpu *g, uint64_t addr) {
 return addr >= gpu_scatter_base(g) && addr < (g->limit > GPU_96_END ? GPU_VA_END : GPU_SYS);
}
/* The end of the addresses the channel may use. The move window lies above the first 512 MiB: with the old end every
 * picture born there would have faulted, and no PC test has a chip to say so (2026-12-30). */
static inline uint32_t gpu_vm_end(const struct gpu *g) {
 return g->move_pt ? GPU_MOVE_END : g->limit > GPU_96_END ? GPU_VA_END :
        g->core.system_limit ? GPU_SYS + (uint32_t)g->core.system_limit : g->limit;
}
/* The screen path reads finished pictures in the arena by address (kext/Present.inc), so a picture that could be shown
 * keeps an identity address: 1280x800, 4 bytes a pixel, in tiles of 32 or 64 rows. */
static inline int gpu_showable(uint64_t size) { return size >= 5120u * 800u && size <= 5120u * 832u; }
static inline void gpu_expose(struct gpu *g, uint32_t index) {
 g->exposed[index / 64] |= 1ull << (index % 64);
}
static inline uint32_t rd(struct gpu*g,uint32_t a){return g->io.rd(g->io.ctx,a);}
/* Does this line of the channel table still say what we wrote? Bit 31 is "in use" and the low 24 bits are the address
 * (nouveau's mask for G84 and later). The bits between are not ours: the first video beside the desktop failed when the
 * whole word was compared, with no fault on record (2027-01-02). The 320M showed 0x40000000 there with two channels
 * at work. They are kept for the log. */
#define GPU_SLOT_OURS 0x80ffffffu
static inline int gpu_slot_is(struct gpu *g,uint32_t reg,uint32_t want) {
    const uint32_t word=rd(g,reg);
    if (word!=~0u) g->slot_more|=word&~GPU_SLOT_OURS;
    return !((word^want)&GPU_SLOT_OURS);
}
static inline void wr(struct gpu*g,uint32_t a,uint32_t v){g->io.wr(g->io.ctx,a,v);}
static inline uint32_t ld(struct gpu*g,uint32_t a){return g->io.load(g->io.ctx,a);}
static inline void st(struct gpu*g,uint32_t a,uint32_t v){g->io.store(g->io.ctx,a,v);}
static inline void zero_mem(struct gpu*g,uint32_t a,uint32_t n){g->io.zero(g->io.ctx,a,n);}
static inline void delay_us(struct gpu*g,uint32_t n){g->io.delay(g->io.ctx,n);}
static inline uint64_t now_ns(struct gpu*g){return g->io.now(g->io.ctx);}
int gpu_init(struct gpu*,const struct gpu_io*,uint32_t level);
int gpu_init_limit(struct gpu*,const struct gpu_io*,uint32_t level,uint32_t limit);
void gpu_enable_system(struct gpu *,uint32_t,struct gpu_system *(*)(void *,uint32_t),int (*)(struct gpu_system *));
void gpu_enable_import(struct gpu *,struct gpu_system *(*)(void *,uint64_t,uint32_t));
int gpu_import(void*,uint32_t,uint64_t,uint64_t,uint64_t*,uint64_t*);
int gpu_open(struct gpu*,uint32_t*);
int gpu_close(struct gpu*,uint32_t);
int gpu_request(struct gpu*,uint32_t,const void*,size_t,void*,size_t);
int gpu_shutdown(struct gpu*);
int gpu_wait(struct gpu*,uint32_t reg,uint32_t mask,uint32_t expected); /* 100ms */
int gpu_flush(struct gpu*);
int gpu_preflight(struct gpu*);
int gpu_sync(struct gpu*);
int gpu_restart(struct gpu *, uint64_t);
void gpu_vm_record(struct gpu *);
int gpu_up(struct gpu*);
int gpu_down(struct gpu*);
int gpu_context(struct gpu*);
int gpu_fifo_clean(struct gpu*);
int gpu_build_directory(struct gpu*);
int gpu_vm(struct gpu*);
int gpu_tlb(struct gpu*);
int gpu_alloc(void*,uint32_t,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t*,uint64_t*);
void gpu_release(void*,uint64_t);
int gpu_relocate(void*,uint32_t,uint64_t,int,uint64_t*,uint64_t*);
uint64_t gpu_arena_free(const struct gpu *g);
int gpu_channel_create(void*,uint32_t,uint64_t,const struct tvk_engine_object*,uint32_t,uint64_t*);
int gpu_channel_stop(void*,uint64_t); /* 1 stopped, 0 retain */
int gpu_submit(void*,uint64_t,uint64_t,const struct tvk_resolved_buffer*,uint32_t,const struct tvk_resolved_push*,uint32_t);
/* Called only by the kernel display adapter with the device lock held. */
#define GPU_SHOW_BYTES 0x640000u
#define GPU_SHOW_BASE  0x01000000u /* unused by macOS and the firmware, checked on the test Mac 2026-12-30 */
#define GPU_SHOW_SLOTS 4u
int gpu_show_enable(struct gpu *);
int gpu_show(struct gpu *, uint64_t src_va, uint32_t src_tile, uint32_t slot);
int gpu_poll(struct gpu*);
/* tvkside=1: has a job on the chip raised a fault (register reads only), and end it if so. */
int gpu_trouble(struct gpu*);
int gpu_look(struct gpu*);
int gpu_drain(struct gpu*);
int gpu_fault(struct gpu*,uint32_t reason); /* sets lost, returns -1 */
#ifdef __cplusplus
}
#endif
#endif

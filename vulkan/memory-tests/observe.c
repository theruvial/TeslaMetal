/* Give the Python reference allocator direct access to memory and I/O
 * observations. Trap on any access outside this simulated arena. */
#include "tvk_hw.h"
#define API __declspec(dllexport)
static struct gpu dev;
static uint32_t *arena;
static uint32_t ctrl, stall, fail, calls, writes, inv, drains, flushes;
static uint32_t *ptr(uint32_t addr, uint32_t bytes)
{
    if (addr < GPU_BASE || addr >= dev.limit || (addr & 3) ||
        bytes > dev.limit - addr || (bytes & 3))
        __builtin_trap();
    return &arena[(addr - GPU_BASE) / 4];
}
static void store(void *p, uint32_t addr, uint32_t v)
{
    (void)p;
    *ptr(addr, 4) = v;
    writes++;
}
static void clear(void *p, uint32_t addr, uint32_t bytes)
{
    (void)p;
    uint32_t *a = ptr(addr, bytes);
    for (uint32_t i = 0; i < bytes / 4; i++)
        a[i] = 0;
    writes++;
}
static uint32_t read_reg(void *p, uint32_t addr)
{
    (void)p;
    calls++;
    if (addr == 0x400500)
        return fail == 4 ? 0 : ctrl;
    if (addr == 0x100c80 && fail == 5) return 1;
    if (addr == 0x100c90 && fail == 1)
        return 1u << 31;
    return 0;
}
static void write_reg(void *p, uint32_t a, uint32_t v)
{
    (void)p;
    calls++;
    if (a == 0x400500)
        ctrl = (v == 0x10001 && fail == 6) ? 0x10000 : v;
    else if (a == 0x100c80 && v == 1 && ctrl == 0x10000)
        inv++;
    else
        __builtin_trap();
}
int gpu_fault(struct gpu *g, uint32_t reason)
{
    g->s.lost = 1;
    g->s.reason = reason;
    return -1;
}
int gpu_flush(struct gpu *g)
{
    (void)g;
    flushes++;
    return fail == 2;
}
int gpu_drain_beside(struct gpu *g) /* one channel here */
{
    (void)g;
    return 0;
}
int gpu_drain(struct gpu *g)
{
    (void)g;
    drains++;
    return fail == 3;
}
int gpu_wait(struct gpu *g, uint32_t a, uint32_t mask, uint32_t val)
{
    (void)g;
    // System unmap repeats the idle check after restoring CTRL.
    if (dev.system && ctrl == 0x10001 && !val && mask == ~0u &&
        (a == 0x400380 || a == 0x400384 || a == 0x400388 || a == 0x400700)) return a == stall;
    if (val || ctrl != 0x10000 || mask != (a == 0x100c80 ? 1u : ~0u))
        __builtin_trap();
    return a == stall;
}

API void start(uint32_t *words)
{
    for (size_t i = 0; i < sizeof(dev); i++)
        ((unsigned char *)&dev)[i] = 0;
    dev.limit = GPU_END;
    arena = words;
    ctrl = 0x10001;
    stall = fail = calls = writes = inv = drains = flushes = 0;
    dev.io.rd = read_reg;
    dev.io.wr = write_reg;
    dev.io.zero = clear;
    dev.io.store = store;
    dev.s.active = 0x10001;
}
static uint32_t refusals, successes, free_pages, longest;
static void log_arena(void *ctx, uint64_t size, uint32_t kind, uint32_t va,
                      uint32_t total, uint32_t run)
{
    if (va) ++successes;
    else ++refusals;
    free_pages = total;
    longest = run;
}
API void configure(uint32_t full, uint32_t mode)
{
    dev.core.system_limit = full ? 1u << 20 : 0;
    dev.scatter_mode = mode;
    dev.log_arena = log_arena;
    refusals = successes = 0;
}
API void mode(uint32_t value) { dev.scatter_mode = value; }
API uint32_t refused(void) { return refusals; }
API uint32_t scattered(void) { return successes; }
API uint32_t holes(void) { return free_pages; }
API uint32_t largest(void) { return longest; }
API uint32_t slots(void)
{
    uint32_t n = 0;
    for (unsigned i = 0; i < GPU_SLOTS; ++i) n += !!dev.chunks[i].first;
    return n;
}
API void width(uint32_t mb) { dev.limit = GPU_BASE + (mb << 20); }
API uint32_t gpu_bytes(void) { return sizeof(dev); }
API void wide(void) { dev.limit = GPU_DIRECT_END; }
/* Inject grant history independently of kext mapping dispatch. */
API void direct(uint32_t value) { dev.prefer_direct = value; }
API void expose(uint32_t index)
{
    if (index >= sizeof(dev.exposed) * 8) __builtin_trap();
    gpu_expose(&dev, index);
}
API void owner(uint32_t v) { dev.s.active = v; }
API void fault(uint32_t a, uint32_t b) { stall = a; fail = b; }
API void pending(uint32_t v) { dev.pending = v; }
API void bound(uint32_t v) { dev.s.bound = v; }
API int init(void)
{
    dev.s.up = 0;
    int rc = gpu_vm(&dev);
    dev.s.up = 1;
    return rc;
}
API uint32_t alloc(uint32_t c, uint64_t n, uint32_t align, uint32_t domain, uint32_t kind, uint32_t flags)
{
    uint64_t cookie = ~0ull, va = ~0ull;
    int rc = gpu_alloc(&dev, c, n, align, domain, kind, flags, &cookie, &va);
    if (cookie != va || !!cookie != !rc || cookie > 0xffffffffu)
        __builtin_trap();
    return (uint32_t)cookie;
}
API void release(uint64_t a) { gpu_release(&dev, a); }
API uint32_t used(void)
{
    uint32_t count = 0;
    for (size_t i = 0; i < sizeof(dev.pages) / sizeof(dev.pages[0]); i++)
        count += !!dev.pages[i];
    return count;
}
API uint32_t lost(void) { return dev.s.lost; }
API uint32_t activity(void) { return writes + calls + drains + flushes; }
API uint32_t mmio(void) { return calls + flushes; }
API uint32_t invalidations(void) { return inv; }
API uint32_t drained(void) { return drains; }
API uint32_t control(void) { return ctrl; }

/* Exercise real client death and quota without a hardware channel. */
static int channel(void *p, uint32_t c, uint64_t ref, const struct tvk_engine_object *o,
                   uint32_t n, uint64_t *cookie) { return -1; }
static int stop(void *p, uint64_t cookie) { return 1; }
static int submit(void *p, uint64_t c, uint64_t seq, const struct tvk_resolved_buffer *b,
                  uint32_t n, const struct tvk_resolved_push *q, uint32_t m) { return -1; }

#define EXPECT(expr) do { if (!(expr)) return __LINE__; } while (0)
#define HEADER(op,T) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(T),0}
static uint64_t dma_page = 0x123456000ull;
static struct gpu_system wired;
static unsigned pins;
static struct gpu_system *wire_one(void *ctx, uint32_t size) {
    if (pins || size != 4096) return 0;
    ++pins;
    wired.dma = &dma_page;
    return &wired;
}
static int unwire_one(struct gpu_system *s) {
    if (s != &wired || pins != 1) __builtin_trap();
    --pins;
    return 0;
}
API int client_lifetime(void)
{
    static const struct tvk_ops ops = {gpu_alloc, gpu_release, channel, stop, submit, 0, 0};
    struct tvk_config cfg = {.max_buffer_size = 1 << 20, .vram_quota = 69632,
        .max_buffers = 8, .max_channels = 1, .max_pending = 1, .max_generation = 100};
    struct tvk_core *core = &dev.core;
    EXPECT(!tvk_core_init(core, &cfg, &ops, &dev, dev.clients, 4, dev.objects, 1024));
    configure(1, 2);
    EXPECT(!init() && !tvk_client_open(core, &dev.s.active));
    uint32_t c = dev.s.active;
    struct tvk_buffer_create_req q = {HEADER(BUFFER_CREATE,struct tvk_buffer_create_req),
        65537, 4096, TVK_DOMAIN_VRAM, 0x70};
    struct tvk_buffer_reply r;
    EXPECT(!tvk_request(core, c, &q, sizeof(q), &r, sizeof(r)));
    EXPECT(r.size == 69632 && r.gpu_va == GPU_SCATTER && dev.clients[0].vram_used == r.size);
    struct tvk_map_req m = {HEADER(BUFFER_MAP,struct tvk_map_req), r.handle, TVK_ACCESS_READ};
    struct tvk_map_reply grant;
    EXPECT(tvk_request(core, c, &m, sizeof(m), &grant, sizeof(grant)) == TVK_E_PERM);
    q.size = 4096;
    EXPECT(tvk_request(core, c, &q, sizeof(q), &r, sizeof(r)) == TVK_E_QUOTA);
    EXPECT(used() == 32 && slots() == 2);
    core->spill_images = 1;
    // Also exercise physical exhaustion below the per-domain quota.
    // A linear GART allocation owns every remaining physical chunk.
    uint64_t linear, linear_va;
    core->config.vram_quota += 4096;
    EXPECT(!gpu_alloc(&dev,c,(14u<<20)-131072,4096,TVK_DOMAIN_GART,0,0,&linear,&linear_va));
    dev.wire = wire_one;
    dev.unwire = unwire_one;
    EXPECT(!tvk_request(core, c, &q, sizeof(q), &r, sizeof(r)));
    EXPECT(r.gpu_va == GPU_SYS && r.kind == 0x70 && (r.flags & TVK_BUF_SYSTEM));
    uint32_t *pte = ptr(GPU_USER + GPU_SYS/4096*8, 8);
    EXPECT(pte[0] == 0x23456021 && pte[1] == 0x7001 && pins == 1);
    EXPECT(dev.clients[0].system_used == 4096 && dev.clients[0].vram_used == 69632);
    m.handle = r.handle;
    EXPECT(tvk_request(core, c, &m, sizeof(m), &grant, sizeof(grant)) == TVK_E_PERM);
    q.flags = TVK_BUF_SYSTEM;
    EXPECT(tvk_request(core, c, &q, sizeof(q), &r, sizeof(r)) == TVK_E_INVALID);
    EXPECT(!tvk_client_death(core, c));
    gpu_release(&dev, linear);
    EXPECT(!pins && !dev.system && !dev.clients[0].system_used && !pte[0] && !pte[1]);
    EXPECT(!used() && !slots() && !dev.clients[0].vram_used && !dev.s.lost);
    return 0;
}

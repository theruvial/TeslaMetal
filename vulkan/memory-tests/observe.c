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
        return ctrl;
    if (addr == 0x100c90 && fail == 1)
        return 1u << 31;
    return 0;
}
static void write_reg(void *p, uint32_t a, uint32_t v)
{
    (void)p;
    calls++;
    if (a == 0x400500)
        ctrl = v;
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
int gpu_drain(struct gpu *g)
{
    (void)g;
    drains++;
    return fail == 3;
}
int gpu_wait(struct gpu *g, uint32_t a, uint32_t mask, uint32_t val)
{
    (void)g;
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
API void wide(void) { dev.limit = GPU_MAX_END; }
/* Inject grant history independently of kext mapping dispatch. */
API void direct(uint32_t value) { dev.prefer_direct = value; }
API void expose(uint32_t index)
{
    if (index >= sizeof(dev.exposed)) __builtin_trap();
    dev.exposed[index] = 1;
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

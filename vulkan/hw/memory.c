/*
 * MCP89 stolen-memory VM. One CHID was demonstrated on 2026-12-24.
 * Rebuild its directory and leaves between clients. No user allocation
 * overlaps control pages and no client-supplied value becomes a physical
 * address. The outer sleeping lock serializes all operations with polling.
 * SPDX-License-Identifier: MIT
 * See memory.NOTICE for the nouveau source notices and revisions.
 */
#include "tvk_hw.h"

#define PG TVK_PAGE_SIZE
static inline uint32_t page_count(const struct gpu *g)
{
    return (g->limit - GPU_USER) / PG;
}
#define TAIL UINT16_MAX
#define DIR (GPU_INST + 0x200u) /* mcp77_mmu.vmm.pd_offset */
#define PT_BYTES 0x40000u
#define PDE_FLAGS 0x23u /* nv50_vmm_pde, small pages */
#define CTRL 0x400500u
#define INV 0x100c80u

_Static_assert(GPU_BASE >= 0x01000000 && GPU_MAX_END <= 0x0f800000, "below the firmware slot");
_Static_assert(GPU_USER >= GPU_BASE + 0x100000 && GPU_USER < GPU_END, "reserved prefix");
_Static_assert(GPU_DIRECT_END <= GPU_SHORT_END && GPU_SHORT_END / PG == PT_BYTES / 8, "PT coverage");
_Static_assert(GPU_PT >= GPU_BASE && GPU_PT + PT_BYTES <= GPU_USER, "isolated PT");
_Static_assert((GPU_PT | GPU_USER | GPU_END | GPU_MAX_END) % PG == 0, "page alignment");
_Static_assert(sizeof(((struct gpu *)0)->pages) >=
               (GPU_MAX_END - GPU_USER) / PG * sizeof(uint16_t), "metadata");

static uint32_t leaf(struct gpu *g, uint32_t va)
{
    return (g->core.system_limit ? GPU_USER : GPU_PT) + (va / PG) * 8;
}

/* nv50_vmm_valid. Stolen RAM is noncoherent aperture 3, valid bit 0,
 * read-only bit 3 and kind bits 40..46. Use uncompressed single pages.
 * Store valid last. The caller drains work before modifying live tables. */
static void map_stolen(struct gpu *g, uint32_t va, uint32_t offset, uint32_t kind, int ro)
{
    st(g, leaf(g, va) + 4, kind << 8);
    st(g, leaf(g, va), (GPU_PHYS + offset) | 0x31u | (ro ? 8u : 0));
}

static void map_page(struct gpu *g, uint32_t va, uint32_t kind, int ro)
{
    map_stolen(g, va, va, kind, ro);
}

int gpu_vm(struct gpu *g)
{
    if ((!g->core.system_limit && g->limit > GPU_SHORT_END) ||
        g->system || g->s.lost || g->s.bound || g->pending)
        return -1;
    /* Never reset the allocator to discard outstanding references. */
    for (uint32_t i = 0; i < page_count(g) / 64; i++)
        if (g->occupied[i])
            return -1;

    zero_mem(g, DIR, 0x4000); /* 2048 PDEs covering 40-bit VA */
    if (g->core.system_limit) zero_mem(g, GPU_USER, GPU_FULL_PT);
    else zero_mem(g, GPU_PT, PT_BYTES);
    map_page(g, GPU_IB, 0, 1);
    map_page(g, GPU_IB + PG, 0, 1); /* 1024 entries including prefix and fence */
    map_page(g, GPU_PUSH, 0, 1);
    map_page(g, GPU_SEM, 0, 0);
    /* Same 4K page format, clear the short-table size field for 512 MiB. */
    st(g, DIR, g->core.system_limit ? GPU_USER | 3u : GPU_PT | PDE_FLAGS);
    return 0; /* No MMIO before up. Flush and invalidate before binding. */
}

static int unhealthy(struct gpu *g)
{
    return (rd(g, 0x1100) & 8u) || (rd(g, 0x100c90) & 0x80000000u) ||
           rd(g, 0x2100) || rd(g, 0x400100);
}

/* g84_gr_tlb_flush with the stricter idle checks of first-work F-invalidate.
 * Only GR is attached to this VM. On failure never resume or reuse pages. */
int gpu_tlb(struct gpu *g)
{
    if (!g->s.up || g->s.lost)
        return -1;
    if (gpu_flush(g) || unhealthy(g))
        return gpu_fault(g, INV);

    uint32_t ctrl = rd(g, CTRL);
    if (ctrl != 0x10001u)
        return gpu_fault(g, CTRL);
    wr(g, CTRL, ctrl & ~1u);
    static const uint32_t idle[] = { 0x400380, 0x400384, 0x400388, 0x400700 };
    for (size_t i = 0; i < sizeof(idle) / sizeof(*idle); i++)
        if (gpu_wait(g, idle[i], 0xffffffffu, 0))
            return gpu_fault(g, idle[i]);
    if (unhealthy(g) || (rd(g, INV) & 1u))
        return gpu_fault(g, INV);
    wr(g, INV, 1);
    if (gpu_wait(g, INV, 1, 0) || unhealthy(g))
        return gpu_fault(g, INV);
    wr(g, CTRL, ctrl);
    if (rd(g, CTRL) != ctrl || unhealthy(g))
        return gpu_fault(g, CTRL);
    return 0;
}

/* The kernel ABI permits the intersection of Mesa's tvk_tiled_kinds
 * and nv50_mmu_kind. Tiled memory is GPU-only, untested on the MacBook7,1. */
static int valid_storage(uint32_t domain, uint32_t kind)
{
    if (domain == TVK_DOMAIN_GART)
        return kind == 0;
    if (domain != TVK_DOMAIN_VRAM)
        return 0;
    switch (kind) {
    case 0: case 0x70: case 0x74: case 0x6c: case 0x18: case 0x40:
    case 0x78: case 0x7c: case 0x6e: case 0x1a: case 0x42:
        return 1;
    default:
        return 0;
    }
}

/* Each word covers 256 KiB. All arena boundaries and the full PT are
 * word aligned. Keep permanent grants separate from live reservations. */
#define UPPER ((GPU_END - GPU_USER) / PG)
#define DIRECT_STOP ((GPU_DIRECT_END - GPU_USER) / PG)
_Static_assert((GPU_USER | GPU_END | GPU_DIRECT_END | GPU_SHORT_END | GPU_128_END | GPU_MAX_END |
                GPU_FULL_PT) % (64 * PG) == 0, "whole bitmap words");
static uint64_t busy(const struct gpu *g, uint32_t word)
{
    if (g->core.system_limit && word < GPU_FULL_PT / PG / 64) return UINT64_MAX;
    uint64_t mask = g->occupied[word];
    if (word >= UPPER / 64 && word < DIRECT_STOP / 64)
        mask |= g->exposed[word - UPPER / 64];
    return mask;
}

static void mark(struct gpu *g, uint32_t page, uint16_t value)
{
    uint64_t bit = 1ull << (page % 64);
    if (value) g->occupied[page / 64] |= bit;
    else g->occupied[page / 64] &= ~bit;
    g->pages[page] = value;
}

/* Skip to the next transition. Never call ctz on zero. */
static uint32_t next_bit(const struct gpu *g, uint32_t i, uint32_t end, int taken)
{
    while (i < end) {
        uint64_t bits = busy(g, i / 64);
        if (!taken) bits = ~bits;
        bits &= UINT64_MAX << (i % 64);
        if (bits) {
            uint32_t found = (i & ~63u) + __builtin_ctzll(bits);
            return found < end ? found : end;
        }
        i = (i & ~63u) + 64;
    }
    return end;
}

static uint32_t find_run(const struct gpu *g, uint32_t count, uint32_t align,
                         uint32_t start, uint32_t end)
{
    uint32_t mask = align / PG - 1;
    while (start < end) {
        uint32_t first = (next_bit(g, start, end, 0) + mask) & ~mask;
        if (first >= end || count > end - first) break;
        uint32_t stop = next_bit(g, first, first + count, 1);
        if (stop - first >= count) return first;
        start = stop + 1;
    }
    return page_count(g);
}

/* Refusals were silent: a failed import said nothing about which page or
 * which rule. Name both through the kext's hook, but cap the lines one
 * boot may emit, so a broken or hostile caller cannot flood the log. */
#define REFUSAL_LOG_MAX 32
static int deny(struct gpu *g, const char *rule, uint64_t address)
{
    if (g->log_refusal && g->refusals_logged < REFUSAL_LOG_MAX) {
        g->refusals_logged++;
        g->log_refusal(g->io.ctx, rule, address);
    }
    return -1;
}

/* Why a page may not be wired, or 0 when it may. Stolen memory and the
 * framing checks bind every system page. A program's own pages must also
 * be ordinary RAM: outside the legacy hole below 1 MiB, outside the device
 * hole from 3 GiB to 4 GiB, and below 16 GiB. Pages below 0xa0000 and
 * between stolen memory and the device hole are ordinary RAM: allowed. */
static const char *page_rule(uint64_t a, int user)
{
    if (!a) return "null page";
    if (a % PG) return "unaligned page";
    if (a >= (1ull << 40)) return "page at or above 2^40";
    if (a >= GPU_PHYS && a < GPU_PHYS + 0x10000000u) return "stolen memory";
    if (!user) return 0;
    if (a >= 0xa0000 && a < 0x100000) return "legacy hole below 1 MiB";
    if (a >= 0xc0000000 && a < (1ull << 32)) return "device hole below 4 GiB";
    if (a >= (16ull << 30)) return "page at or above 16 GiB";
    return 0;
}

/* Keep a sorted list independent of core handles. Even a failed create
 * can leave live translations, so transfer ownership before publishing. */
static int system_alloc(struct gpu *g, uint64_t size, uint32_t align, uint32_t flags,
                        uint32_t kind, uint64_t address, uint64_t *cookie, uint64_t *va)
{
    const int user = address != 0; /* the caller's own pages rather than new ones */
    if (!(user ? g->wire_user != 0 : g->wire != 0))
        return deny(g, user ? "import is not enabled" : "system memory is not enabled", address);
    if (g->system_lost)
        return deny(g, "earlier pages could not be released", address);
    if (size > g->core.system_limit)
        return deny(g, "request exceeds the system memory limit", address);
    if (g->pending && gpu_drain(g))
        return deny(g, "pending work would not drain", address);
    if (user) {
        /* Counted here, over the list of what is really still wired, not over handles. */
        uint64_t count = 0, bytes = 0;
        for (const struct gpu_system *e = g->system; e; e = e->next)
            if (e->imported) { ++count; bytes += e->size; }
        if (size > TVK_IMPORT_MAX_BYTES || count >= TVK_IMPORT_MAX_BUFFERS ||
            bytes + size > TVK_IMPORT_MAX_TOTAL)
            return deny(g, "import limit", address);
    }
    struct gpu_system **slot = &g->system;
    uint32_t base = GPU_SYS;
    while (*slot && base + size > (*slot)->va) {
        base = ((*slot)->va + (*slot)->size + align - 1) & ~(align - 1);
        slot = &(*slot)->next;
    }
    if (base + size > GPU_SYS + g->core.system_limit)
        return deny(g, "system address space exhausted", address);
    struct gpu_system *s = user ? g->wire_user(g->io.ctx, address, (uint32_t)size)
                                : g->wire(g->io.ctx, (uint32_t)size);
    if (!s) return deny(g, "wiring failed", address);
    s->scatter = 0;
    s->imported = user;
    for (uint32_t i = 0; i < size / PG; ++i) {
        uint64_t a = s->dma[i];
        const char *rule = page_rule(a, user);
        if (rule) {
            if (g->unwire(s)) g->system_lost = 1;
            return deny(g, rule, a);
        }
        if (i >= 2 && i + 1 < size / PG && a != s->dma[i-1] + PG) s->scatter = 1;
    }
    s->va = base;
    s->size = (uint32_t)size;
    s->next = *slot;
    *slot = s;
    for (uint32_t i = 0; i < size / PG; ++i) {
        uint32_t p = leaf(g, base + i * PG);
        /* SYS_COH target 2. GPU-only spill keeps the uncompressed kind at bit 40. */
        st(g, p + 4, (uint32_t)(s->dma[i] >> 32) | (kind << 8));
        st(g, p, (uint32_t)s->dma[i] | 0x21u | ((flags & TVK_BUF_GPU_READONLY) ? 8u : 0));
    }
    if (gpu_tlb(g)) return deny(g, "TLB invalidate failed", address);
    *cookie = *va = base;
    return 0;
}

static void system_release(struct gpu *g, uint64_t cookie)
{
    struct gpu_system **slot = &g->system;
    while (*slot && (*slot)->va != cookie) slot = &(*slot)->next;
    if (!*slot || (g->pending && gpu_drain(g))) return;
    struct gpu_system *s = *slot;
    for (uint32_t off = 0; off < s->size; off += PG) {
        uint32_t p = leaf(g, s->va + off);
        st(g, p, 0);
        st(g, p + 4, 0);
    }
    if (gpu_tlb(g)) return;
    /* Recheck GR after the invalidate has acknowledged. PFIFO instruction
     * fetch and all its private allocations remain outside the SYS range. */
    static const uint32_t idle[] = { 0x400380, 0x400384, 0x400388, 0x400700 };
    for (unsigned i = 0; i < 4; ++i)
        if (gpu_wait(g, idle[i], ~0u, 0)) return;
    if (unhealthy(g)) { gpu_fault(g, INV); return; }
    *slot = s->next;
    /* system_limit also shapes the page table, so it must not change here. */
    if (g->unwire(s)) g->system_lost = 1;
}

#define CHUNK_PAGES (GPU_CHUNK / PG)
_Static_assert(GPU_96_END <= GPU_SCATTER && GPU_MAX_END <= GPU_SYS &&
               GPU_HIGH_SCATTER >= GPU_SYS && GPU_VA_END == GPU_FULL_PT / 8 * PG,
               "identity, legacy scatter and high scatter bounds");
_Static_assert(GPU_USER % GPU_CHUNK == 0 && GPU_SCATTER % GPU_CHUNK == 0 &&
               CHUNK_PAGES == 16 && GPU_CHUNK >= TVK_MAX_ALIGN &&
               (GPU_MAX_END - GPU_USER) / PG < UINT16_MAX,
               "chunk alignment and index width");

static int arena_result(struct gpu *g, uint64_t size, uint32_t kind, uint32_t va)
{
    if (g->log_arena && (va ? g->scatter_logged < 8 : g->arena_refusals < REFUSAL_LOG_MAX)) {
        uint32_t total = 0, longest = 0, end = page_count(g);
        for (uint32_t i = 0; i < end; ) {
            uint32_t first = next_bit(g, i, end, 0);
            uint32_t stop = next_bit(g, first, end, 1);
            total += stop - first;
            if (stop - first > longest) longest = stop - first;
            i = stop + 1;
        }
        if (va) ++g->scatter_logged;
        else ++g->arena_refusals;
        g->log_arena(g->io.ctx, size, kind, va, total, longest);
    }
    return va ? 0 : -1;
}

static uint32_t chunks_for(uint32_t count)
{
    return (count + CHUNK_PAGES - 1) / CHUNK_PAGES;
}

/* Stage physical indices under the device lock. Until the drain succeeds
 * neither pages[] nor the chip can see the selection. */
static uint32_t scatter_alloc(struct gpu *g, uint32_t count, uint32_t kind, int ro)
{
    uint32_t need = chunks_for(count), run = 0, slot = 0;
    uint32_t slots = g->limit > GPU_96_END ? GPU_SLOTS : GPU_LEGACY_SLOTS;
    for (; slot < slots; ++slot) {
        run = g->chunks[slot].first ? 0 : run + 1;
        if (run == need) break;
    }
    if (slot == slots) return 0;
    slot = slot + 1 - need;
    struct gpu_chunk *chunks = g->chunks + slot;
    uint32_t found = 0;
    for (uint32_t i = GPU_FULL_PT / PG; found < need && i + CHUNK_PAGES <= page_count(g);
         i += CHUNK_PAGES) {
        if (!(busy(g, i / 64) & (0xffffull << (i % 64))))
            chunks[found++].first = (uint16_t)i;
    }
    if (found != need || (g->pending && gpu_drain(g))) {
        if (found == need) gpu_fault(g, INV);
        while (found) chunks[--found].first = 0;
        return 0;
    }
    /* Deterministic pair swaps force discontinuities even in an empty pool. */
    if (g->scatter_mode == 2) {
        for (uint32_t i = 1; i < need; i += 2) {
            uint16_t tmp = chunks[i].first;
            chunks[i].first = chunks[i-1].first;
            chunks[i-1].first = tmp;
        }
    }
    chunks->count = (uint16_t)count;
    uint32_t base = gpu_scatter_base(g) + slot * GPU_CHUNK;
    for (uint32_t i = 0; i < need; ++i) {
        uint32_t first = chunks[i].first;
        /* No physical head: a stolen offset cannot release this buffer. */
        for (uint32_t j = 0; j < CHUNK_PAGES; ++j) mark(g, first + j, TAIL);
        zero_mem(g, GPU_USER + first * PG, GPU_CHUNK);
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t page = chunks[i / CHUNK_PAGES].first + i % CHUNK_PAGES;
        map_stolen(g, base + i * PG, GPU_USER + page * PG, kind, ro);
    }
    return gpu_tlb(g) ? 0 : base; /* Keep both reservations on device loss. */
}

int gpu_alloc(void *ctx, uint32_t client, uint64_t size, uint32_t align,
              uint32_t domain, uint32_t kind, uint32_t flags,
              uint64_t *cookie, uint64_t *va)
{
    struct gpu *g = ctx;
    *cookie = *va = 0;
    if (g->s.lost || !g->s.up || !client || client != g->s.active ||
        !size || size % PG ||
        align < PG || align > TVK_MAX_ALIGN || (align & (align - 1)) ||
        !valid_storage(domain, kind) || (flags & ~(uint32_t)(TVK_BUF_GPU_READONLY | TVK_BUF_SYSTEM)))
        return -1;
    if (flags & TVK_BUF_SYSTEM)
        return (domain == TVK_DOMAIN_GART || (kind && g->core.spill_images)) ?
            system_alloc(g, size, align, flags, kind, 0, cookie, va) : -1;
    if (size > g->limit - GPU_USER) return arena_result(g, size, kind, 0);
    uint32_t count = (uint32_t)size / PG;
    uint32_t first = page_count(g);
    if (g->prefer_direct && !kind && g->limit >= GPU_DIRECT_END)
        first = find_run(g, count, align, UPPER, DIRECT_STOP);
    int scatter = kind && g->core.system_limit && g->scatter_mode;
    if (first == page_count(g) && !(scatter && g->scatter_mode == 2))
        first = find_run(g, count, align, 0, page_count(g));
    if (first == page_count(g)) {
        uint32_t base = scatter ? scatter_alloc(g, count, kind, flags & TVK_BUF_GPU_READONLY) : 0;
        *cookie = *va = base;
        int rc = arena_result(g, size, kind, base);
        return rc && !g->s.lost && kind && g->core.spill_images ? TVK_ALLOC_FULL : rc;
    }
    if (g->pending && gpu_drain(g)) {
        gpu_fault(g, INV);
        return arena_result(g, size, kind, 0);
    }

    uint32_t addr = GPU_USER + first * PG;
    for (uint32_t i = 0; i < count; i++)
        mark(g, first + i, i ? TAIL : (uint16_t)count);
    zero_mem(g, addr, (uint32_t)size);
    for (uint32_t i = 0; i < count; i++)
        map_page(g, addr + i * PG, kind, flags & TVK_BUF_GPU_READONLY);
    if (gpu_tlb(g))
        return arena_result(g, size, kind, 0); /* Retain the published run. */
    *cookie = *va = addr;
    return 0;
}

/* Same page tables and the same release path as a system buffer. */
int gpu_import(void *ctx, uint32_t client, uint64_t address, uint64_t size,
               uint64_t *cookie, uint64_t *va)
{
    struct gpu *g = ctx;
    *cookie = *va = 0;
    if (g->s.lost || !g->s.up || !client || client != g->s.active || !address || address % PG ||
        !size || size % PG || size > TVK_IMPORT_MAX_BYTES)
        return -1;
    return system_alloc(g, size, PG, TVK_BUF_SYSTEM, 0, address, cookie, va);
}

void gpu_release(void *ctx, uint64_t cookie)
{
    struct gpu *g = ctx;
    if (g->s.lost || !g->s.up) return;
    if (cookie >= GPU_SYS && !gpu_is_scatter(g, cookie)) { system_release(g, cookie); return; }
    uint32_t addr = (uint32_t)cookie;
    struct gpu_chunk *chunks = 0;
    uint32_t count, first = 0;
    if (gpu_is_scatter(g, cookie)) {
        if (!g->core.system_limit || addr % GPU_CHUNK) return;
        chunks = &g->chunks[(addr - gpu_scatter_base(g)) / GPU_CHUNK];
        count = chunks->count;
        if (!count) return;
    } else {
        if (addr < GPU_USER || addr >= g->limit || addr % PG) return;
        first = (addr - GPU_USER) / PG;
        count = g->pages[first];
        if (!count || count > page_count(g) - first) return;
    }
    /* A delayed CPU unmap can race later submissions mentioning other BOs.
     * gpu_drain waits for hardware without reentering tvk_completed. */
    if (g->pending && gpu_drain(g)) {
        gpu_fault(g, INV);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint32_t p = leaf(g, addr + i * PG);
        st(g, p, 0);
        st(g, p + 4, 0);
    }
    if (gpu_tlb(g))
        return;
    if (chunks) {
        for (uint32_t i = 0; i < chunks_for(count); ++i) {
            for (uint32_t j = 0; j < CHUNK_PAGES; ++j)
                mark(g, chunks[i].first + j, 0);
            chunks[i].first = chunks[i].count = 0;
        }
    } else {
        for (uint32_t i = 0; i < count; i++) mark(g, first + i, 0);
    }
}

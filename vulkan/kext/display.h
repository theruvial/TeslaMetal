// Adapted from the earlier display checks. See NOTICE for nouveau MIT attribution.
// Private helper namespace to avoid collisions with IOKit.
namespace scanout {
enum : uint32_t { Physical = GPU_PHYS, Arena = GPU_BASE, Stolen = 0x10000000,
       OK = 0, Display = 1, Overlap, UnknownBase };
#define RD(a) rd(d,a)
#define MEM(a) ld(d,a)
static inline int boundsOK(gpu *d) {
    // rammcp77.c:64-65, narrow to the two measurements on this machine.
    return ((uint64_t)RD(0x100e10) << 12) == Physical && ((uint64_t)RD(0x100e14) << 12) == Stolen;
}
static inline unsigned surface(uint32_t size, uint32_t storage, uint32_t offset, uint64_t base,
                               uint64_t limit, uint32_t arenaEnd) {
    // cl827d.h:40-56. NV50 GOBs are 64 bytes by four rows.
    uint64_t pitch = (storage >> 8) & 1023, height = (size >> 16) & 32767;
    if (!pitch || !height || !(size & 32767) || (size & 0x80008000u) || (storage & ~0x13ff0fu) ||
        (storage & 15) > 5)
        return Display;
    if (storage & 0x100000)
        pitch *= 256;
    else {
        unsigned rows = 4u << (storage & 15);
        pitch *= 64;
        height = (height + rows - 1) & ~(uint64_t)(rows - 1);
    }
    if (pitch < 4 * (size & 32767))
        return Display;
    uint64_t start = base + ((uint64_t)offset << 8), end = start + pitch * height;
    if (end > Stolen || end - 1 > limit)
        return Display;
    return start < arenaEnd && end > Arena ? Overlap : OK;
}
// Armed state sits at the address, the queued value one word below it.
static const uint32_t armed[] = {0x610a88, 0x610a94, 0x610b1c, 0x610b24, 0x610acc, 0x610a3c,
                                     0x610a28, 0x610c54, 0x610910, 0x610a0c, 0x61095c, 0x610c6c,
                                     0x610c60, 0x610a5c, 0x610870, 0x610804, 0x610810, 0x61081c};
// The colour table (2026-12-31). Off as the firmware leaves it, or on as the screen's driver sets it: first head only,
// 32-bit mode, read through the firmware's "core" object from one of two places past the present pictures and below the
// arena. cl827d.h the methods 0x840, 0x844, 0x85c; engine/disp/g84.c where their armed values are read.
enum : uint32_t { LutPlace = 0x2900000, LutStep = 0x1000, LutOn = 0xc0000000u,
    OwnTable = 0x2910000 /* the display's own handle table after a system sleep, Relight.h */ };
static_assert(LutPlace >= GPU_SHOW_BASE + GPU_SHOW_SLOTS * GPU_SHOW_BYTES && LutPlace + 2 * LutStep <= OwnTable && OwnTable + 0x20000 /* and the list after it */ <= GPU_BASE,
              "between the present pictures and the arena");
static inline bool colourOK(gpu *d, uint32_t h) {
    const uint32_t on = RD(0x610a28 + h), memory = RD(0x610c60 + h);
    if (!(on & 0x80000000u)) return !memory;
    const uint32_t at = RD(0x610a30 + h);
    return !h && on == LutOn && memory == 0x636f7265 && (at == LutPlace >> 8 || at == (LutPlace + LutStep) >> 8);
}
static inline unsigned display(gpu *d, bool observed, uint32_t *iso = nullptr) {
    // Support only the captured core plane. Reject extra heads, formats and secondary users.
    uint32_t instance = RD(0x610010);
    const bool own = instance == (OwnTable >> 8 | 9);
    const uint32_t table = own ? uint32_t(OwnTable) : 0;
    if (instance != 1 && instance != 9 && !own)
        return Display;
    // Refuse a queued flip even when the currently armed surface is safe.
    for (unsigned h = 0; h <= 0x540; h += 0x540) {
        for (unsigned j = 0; j < sizeof armed / sizeof armed[0]; j++) {
            uint32_t a = armed[j] + h;
            uint32_t pending = RD(a - 4);
            if (pending != RD(a))
                return Display;
        }
        if (!colourOK(d, h) || RD(0x610910 + h) || RD(0x610a0c + h) ||
            RD(0x61095c + h) || RD(0x610c6c + h) || RD(0x610c54 + h) ||
            (RD(0x610a5c + h) & 0x80000000u) || RD(0x610870 + h) || RD(0x610804 + h) ||
            RD(0x610810 + h) || RD(0x61081c + h))
            return Display;
    }
    if (RD(0x61105c) || RD(0x610f7c) || RD(0x610a3c) != 0x636f7265 || RD(0x610acc) != 0xcf00)
        return Display;
    uint32_t size = RD(0x610b1c), storage = RD(0x610b24), first = RD(0x610a88), second = RD(0x610a94);
    // Allow only the two Monterey scanouts measured on this exact machine: 0x8003 after a
    // start with the lid open, 0x8000 with it closed (2026-12-28). Both end at 0x650000.
    // or on one of the pictures we switch it to (2026-12-30).
    const bool ours = d->show_slots && storage == 0x8003 && first >= GPU_SHOW_BASE >> 8 &&
        !((first - (GPU_SHOW_BASE >> 8)) % (GPU_SHOW_BYTES >> 8)) &&
        (first - (GPU_SHOW_BASE >> 8)) / (GPU_SHOW_BYTES >> 8) < d->show_slots;
    if (size != 0x03200500 || (storage != 0x8003 && storage != 0x8000) || (first != 0x100 && !ours) || second)
        return Display;
    unsigned known = 0, unknown = 0;
    // engine/disp/nv50.c:628, core/ramht.c:81-94, engine/dma/usernv50.c:44-57.
    // Scan every aligned entry, including collisions. Never accept the first plausible hit alone.
    for (uint32_t i = 0; i < 65536; i += 8) {
        if (MEM(table + i) != 0x636f7265)
            continue;
        uint32_t ctx = MEM(table + i + 4), obj = (ctx >> 10) & 0x3ffff;
        if (!obj || obj > 65536 - 24 || (obj & 15)) {
            unknown++;
            continue;
        }
        obj += table;
        uint32_t tag = MEM(obj), hi = MEM(obj + 12);
        uint64_t base = MEM(obj + 8) | ((uint64_t)(hi & 255) << 32);
        uint64_t limit = MEM(obj + 4) | ((uint64_t)(hi >> 24) << 32);
        if (base != 0) {
            unknown++;
            continue;
        }
        unsigned e = surface(size, storage, first, base, Stolen - 1, d->limit);
        if (!e)
            e = surface(size, storage, second, base, Stolen - 1, d->limit);
        if (e)
            return e;
        if ((ctx & 0xf00003ff) || (tag & 0x3ffff) != (own ? 0x1003du : 0x10002u) || (hi & 0xffff00) || MEM(obj + 16) ||
            limit >= Stolen || limit < base) {
            unknown++;
            continue;
        }
        e = surface(size, storage, first, base, limit, d->limit);
        if (!e)
            e = surface(size, storage, second, base, limit, d->limit);
        if (e)
            return e;
        if (iso) for (unsigned j = 0; j < 6; ++j) iso[j] = MEM(obj + 4*j);
        known++;
    }
    if (known == 1 && !unknown)
        return OK;
    if (known || unknown || !observed)
        return UnknownBase;
    // Explicit uncertainty accepts an unresolved translation only. Keep the relative exclusion.
    unsigned e = surface(size, storage, first, 0, Stolen - 1, d->limit);
    return e ? e : surface(size, storage, second, 0, Stolen - 1, d->limit);
}
// Read every byte of the uncached aperture using aligned 64-bit loads.
// On the second pass compare exactly, even if the diagnostic hashes collide.
// MCP89 hosts are little endian. Report a byte offset from stolen base.
static inline uint64_t wideSample(const volatile uint64_t *src, uint32_t bytes,
                                  uint64_t *copy, uint32_t *difference) {
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t i = 0; i < bytes / 8; ++i) {
        uint64_t v = src[i];
        hash = (hash ^ v) * 1099511628211ull;
        if (!difference) copy[i] = v;
        else if (!*difference && v != copy[i])
            *difference = Arena + i * 8 + __builtin_ctzll(v ^ copy[i]) / 8;
    }
    return hash;
}
static inline uint64_t sample(gpu *d) {
    // Stream the entire arena without retaining a framebuffer copy.
    uint64_t hash = 14695981039346656037ull;
    for (unsigned a = Arena; a < d->limit; a += 4)
        hash = (hash ^ MEM(a)) * 1099511628211ull;
    return hash;
}

#undef RD
#undef MEM
} // namespace scanout

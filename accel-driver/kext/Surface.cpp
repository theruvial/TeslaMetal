// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// The window surface and 2D context WindowServer asks for at start. Returning
// nothing for both left it compositing without ever sending a frame to the
// display pipe (run 47, 2026-12-28: inferred, both were the last calls it made).
// Class shapes follow NullMoth Systems' NVSurface and NV2DContext
// (nvaccel_stubs.h at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include "Display.h"
#include "Size.h"
#include "iofam/IOAccelResource2.h"
#include "iofam/IOAccelLegacySurface.h"
#include "iofam/IOAccel2DContext2.h"

#define SAYSOME(fmt, ...) do { static unsigned said; \
    if (__atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 6) \
        IOLog("TVKAccel surface: " fmt "\n", ##__VA_ARGS__); } while (0)

// The kit declares the family's set_* calls void, but they return a result that
// the user client hands on. Read it from eax for the log, then put it back.
#define TAKE_RESULT(r) IOReturn r; __asm__ volatile("" : "=a"(r))
#define PASS_RESULT(r) __asm__ volatile("" : : "a"(r))

class TVKSurface : public IOAccelLegacySurface {
    OSDeclareDefaultStructors(TVKSurface)
public:
    void setSyncCommand(unsigned int *, unsigned int &, unsigned int &,
                        _AMDSurfaceSwapSyncOptions const &) const override { SAYSOME("sync command"); }
    void _pure335() override { SAYSOME("slot 335"); }
    bool copyFromBuffer(int, int, int, int, unsigned int, unsigned int, IOAccelEvent *, IOAccelResource2 *,
                        IOAccelSysMemory *, unsigned int, unsigned long long, unsigned int) override {
        SAYSOME("copy from buffer refused");
        return false;
    }
    bool copyToBuffer(int, int, int, int, unsigned int, unsigned int, IOAccelEvent *, IOAccelResource2 *,
                      IOAccelSysMemory *, unsigned int, unsigned long long, unsigned int) override {
        SAYSOME("copy to buffer refused");
        return false;
    }
    void submitSwapCopy(IOAccelEvent *, IOAccelResource2 *to, IOAccelResource2 *from) override {
        SAYSOME("swap copy, resources %d %d", to != nullptr, from != nullptr);
    }
    // The family's own steps, passed on unchanged and only logged.
    void set_id_mode(unsigned int id, unsigned int mode) override {
        IOAccelLegacySurface::set_id_mode(id, mode);
        TAKE_RESULT(r);
        SAYSOME("id 0x%x mode 0x%x -> 0x%x", id, mode, r);
        PASS_RESULT(r);
    }
    void set_shape(eIOAccelSurfaceShapeBits bits, unsigned int at, IOAccelDeviceRegion *region,
                       unsigned long long bytes) override {
        IOAccelLegacySurface::set_shape(bits, at, region, bytes);
        TAKE_RESULT(r);
        SAYSOME("set shape 0x%x, %llu bytes -> 0x%x", unsigned(bits), bytes, r);
        PASS_RESULT(r);
    }
    void set_shape_backing_length_ext(eIOAccelSurfaceShapeBits bits, unsigned int at, unsigned long long backing,
                                          unsigned int row, unsigned long long length, IOAccelDeviceRegion *region,
                                          unsigned long long bytes) override {
        IOAccelLegacySurface::set_shape_backing_length_ext(bits, at, backing, row, length, region, bytes);
        TAKE_RESULT(r);
        SAYSOME("set shape 0x%x, backing %d row %u length %llu -> 0x%x", unsigned(bits), backing != 0, row, length, r);
        PASS_RESULT(r);
    }
    // Passed on unchanged and only logged (the call last, see Display.cpp).
    void didSubmitSwap(unsigned int a, unsigned int b) override {
        SAYSOME("did submit swap %u %u", a, b);
        tvkShow();
        IOAccelLegacySurface::didSubmitSwap(a, b);
    }
    bool isBackBufferReady(unsigned int at) override {
        const bool ready = IOAccelLegacySurface::isBackBufferReady(at);
        SAYSOME("back buffer %u ready %d", at, ready);
        return ready;
    }
    void submitCopyForward(IOAccelEvent *e, unsigned int n, IOAccelResource2 *a, IOAccelResource2 *b,
                           IOAccelBounds const *r, unsigned int count) override {
        SAYSOME("copy forward, %u areas", count);
        IOAccelLegacySurface::submitCopyForward(e, n, a, b, r, count);
    }
    void submitUpdate(unsigned int a, IOAccelBounds *r, unsigned int n) override {
        SAYSOME("update 0x%x, %u areas", a, n);
        IOAccelLegacySurface::submitUpdate(a, r, n);
    }
    void pickPresentType(unsigned int options) override {
        SAYSOME("pick present type 0x%x", options);
        IOAccelLegacySurface::pickPresentType(options);
    }
    bool isSurfaceSizeSupported(short w, short h) override {
        const bool ok = IOAccelLegacySurface::isSurfaceSizeSupported(w, h);
        SAYSOME("size %dx%d supported %d", w, h, ok);
        return ok;
    }
    // Gives each requested buffer its size, as NullMoth's shapeSurface does. The
    // two offsets are his (mode word and buffer table of the family's surface).
    void shapeSurface(unsigned int buffers, unsigned short w, unsigned short h) override {
        auto self = reinterpret_cast<uint8_t *>(this);
        const uint32_t mode = *reinterpret_cast<uint32_t *>(self + 0x11B0);
        auto table = reinterpret_cast<IOAccelResource2 **>(self + 0x11C0);
        unsigned pixel = ((mode >> 16) & 0xf) + 1;
        if (pixel < 4) pixel = 4;
        const unsigned pitch = (w * pixel + 255u) & ~255u;
        unsigned present = 0, shaped = 0;
        for (unsigned i = 0; i < 32; ++i) {
            if (!(buffers & (1u << i)) || !table[i]) continue;
            auto resource = OSDynamicCast(IOAccelResource2, table[i]);
            if (!resource) continue;
            ++present;
            if (resource->initSurfaceBuffer(this, w, h, pitch * h, pitch, 0)) ++shaped;
        }
        SAYSOME("shape 0x%x %ux%u mode 0x%x pitch %u: %u buffers, %u shaped", buffers, w, h, mode, pitch, present, shaped);
    }
    uint32_t getDirtyBufferBitsFromPrivateModeBits(unsigned long long mode) override {
        SAYSOME("dirty bits for mode 0x%llx", mode);
        return 0;
    }
};
OSDefineMetaClassAndStructors(TVKSurface, IOAccelLegacySurface)

class TVK2DContext : public IOAccel2DContext2 {
    OSDeclareDefaultStructors(TVK2DContext)
public:
    void _pure362() override { SAYSOME("2D slot 362"); }
    void _pure363() override { SAYSOME("2D slot 363"); }
};
OSDefineMetaClassAndStructors(TVK2DContext, IOAccel2DContext2)

// A wrong size would let the family write past our objects, so check each time
// (cheap, and WindowServer makes one of each per start).
static bool surfaceParentsMatch() {
    bool ok = true;
    TVK_CHECK_SIZE(IOAccelSurface);
    TVK_CHECK_SIZE(IOAccelLegacySurface);
    TVK_CHECK_SIZE(IOAccelContext2);
    TVK_CHECK_SIZE(IOAccel2DContext2);
    return ok;
}

OSObject *tvkMakeSurface() {
    if (!tvkLive() || !surfaceParentsMatch()) return nullptr;
    TVKSTEP("newSurface");
    return OSTypeAlloc(TVKSurface);
}

OSObject *tvkMake2DContext() {
    if (!tvkLive() || !surfaceParentsMatch()) return nullptr;
    TVKSTEP("new2DContext");
    return OSTypeAlloc(TVK2DContext);
}

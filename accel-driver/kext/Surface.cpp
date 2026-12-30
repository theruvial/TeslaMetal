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
#include "Strokes.h"
#include "iofam/IOAccelResource2.h"
#include "iofam/IOAccelLegacySurface.h"
#include "iofam/IOAccel2DContext2.h"

#define SAYSOME(fmt, ...) do { static TVKBurst burst; if (tvkBurst(&burst, 3)) \
        IOLog("TVKAccel surface: " fmt "\n", ##__VA_ARGS__); } while (0)

// The kit declares the family's set_* calls void, but they return a result that
// the user client hands on. Read it from eax for the log, then put it back.
#define TAKE_RESULT(r) IOReturn r; __asm__ volatile("" : "=a"(r))
#define PASS_RESULT(r) __asm__ volatile("" : : "a"(r))

// Apple's IOAccelSurfaceInformation, from the public IOKit/graphics/IOAccelTypes.h. The kit already uses the name.
struct TVKLocked {
    uint64_t address[4];
    uint32_t rowBytes, width, height, pixelFormat, flags;
    int32_t colorTemperature[4];
    uint32_t typeDependent[4];
};
static_assert(sizeof(TVKLocked) == 88, "layout of the public header");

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
        STARTLOG(8, "surface id 0x%x mode 0x%x -> 0x%x", id, mode, r);
        PASS_RESULT(r);
    }
    void set_shape(eIOAccelSurfaceShapeBits bits, unsigned int at, IOAccelDeviceRegion *region,
                       unsigned long long bytes) override {
        // Which parts of the screen the next swap paints.
        // The longer form below comes through here too (seen in the log, 2026-12-29).
        TVKRegion next = {};
        if (!tvkReadRegion(region, bytes, &next)) SAYSOME("set shape: %llu bytes are not a region we can use", bytes);
        else SAYSOME("set shape: %u parts in %d,%d %dx%d", next.count, next.box.x, next.box.y, next.box.w, next.box.h);
        IOAccelLegacySurface::set_shape(bits, at, region, bytes);
        TAKE_RESULT(r);
        if (r == kIOReturnSuccess) where = next;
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
    // Only a matching swap can publish the captured pixels.
    void didSubmitSwap(unsigned int a, unsigned int b) override {
        static unsigned swaps;
        const unsigned n = __atomic_add_fetch(&swaps, 1u, __ATOMIC_RELAXED);
        SAYSOME("did submit swap %u %u, number %u", a, b, n);
        STARTLOG(4, "surface swap %u %u", a, b);
        IOAccelLegacySurface::didSubmitSwap(a, b);
        tvkPaintStroke(capture);
        tvkShow(capture);
    }
    // WindowServer stacks its windows with the processor: it locks the screen surface, writes the pixels and
    // unlocks (run 28, 2026-12-29, about half a second a frame). Moving them on is the driver's job. The lock's
    // answer says where they are in the caller's own memory. At the unlock we still run on that caller's thread.
    void surface_lock_options(eLockType type, unsigned int options, IOAccelSurfaceInformation *info,
                              unsigned long long opaque) override {
        IOAccelLegacySurface::surface_lock_options(type, options, info, opaque);
        TAKE_RESULT(r);
        // A failed second lock doesn't cancel the first. Nested successes
        // make pairing ambiguous, so skip them all until the depth drains.
        if (r == kIOReturnSuccess) {
            tvkBeginFrame(capture);
            capture.address = 0;
            if (capture.depth != ~0u) ++capture.depth;
            if (capture.depth == 1 && type == 2 && options == 1 && info &&
                opaque >= __builtin_offsetof(TVKLocked, colorTemperature) && tvkPipeLevel == 2 && tvkLive()) {
                // Reject even a possible short count. A large trailing word
                // proves nothing. Depend on the successful typed reply for
                // the first 52 bytes and never follow the opaque word.
                TVKLocked reply = {};
                __builtin_memcpy(&reply, info, __builtin_offsetof(TVKLocked, colorTemperature));
                capture.pitch = reply.rowBytes;
                capture.address = reply.address[0];
                capture.w = reply.width;
                capture.h = reply.height;
                capture.region = where; // keep the drawing coordinates through the swap
                capture.whole = tvkWhole(where, capture.w, capture.h, 1280, 800);
                // The update starts at the buffer's first pixel. What lies beyond its box is left over from older ones.
                if (!capture.whole && where.count) {
                    if (capture.w > unsigned(where.box.w)) capture.w = unsigned(where.box.w);
                    if (capture.h > unsigned(where.box.h)) capture.h = unsigned(where.box.h);
                }
                // The lock returns a depth enum, unlike the IOSurface FourCC.
                if (reply.pixelFormat != 4 || reply.flags != 0 ||
                    reply.address[1] || reply.address[2] || reply.address[3] || !tvkGiveFrame(capture)) {
                    capture.address = 0;
                    SAYSOME("refused %ux%u pitch %u format 0x%08x", reply.width, reply.height,
                            reply.rowBytes, reply.pixelFormat);
                }
                clock_get_uptime(&capture.since);
            }
        }
        SAYSOME("lock type %u options 0x%x -> 0x%x depth %u capture %u", unsigned(type), options, r,
                capture.depth, unsigned(capture.address != 0));
        STARTLOG(8, "surface lock type %u options 0x%x -> 0x%x, captured %u", unsigned(type), options, r,
                 unsigned(capture.address != 0));
        PASS_RESULT(r);
    }
    void surface_unlock_options(eLockType type, unsigned int options) override {
        capture.staging = -1;
        capture.ready = false;
        if (capture.depth == 1 && type == 2 && capture.address) {
            uint64_t now, spent;
            clock_get_uptime(&now);
            absolutetime_to_nanoseconds(now - capture.since, &spent);
            if (capture.whole) tvkTakeFrame(capture, spent);
            else tvkTakeStroke(capture);
        }
        capture.address = 0;
        IOAccelLegacySurface::surface_unlock_options(type, options);
        TAKE_RESULT(r);
        // The kit declares this void. Reject an apparent IOKit error, but
        // arbitrary register residue cannot establish failure. Only the
        // matching didSubmitSwap can promote this tentative snapshot.
        const bool ioError = (unsigned(r) >> 26) == 0x38u; // Mach system sys_iokit
        if (capture.depth && capture.depth != ~0u && !ioError) --capture.depth;
        tvkFinishFrame(capture, !ioError);
        SAYSOME("unlock type %u options 0x%x nonzero %u ioError %u depth %u",
                unsigned(type), options, unsigned(r != 0), unsigned(ioError), capture.depth);
        PASS_RESULT(r);
    }
    void free() override {
        tvkForgetFrame(capture);
        IOAccelLegacySurface::free();
    }
    void surfaceStop() override {
        tvkForgetFrame(capture);
        where = {};
        IOAccelLegacySurface::surfaceStop();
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
            tvkSetRow(resource, 0);
            if (!pitch || !h || pitch > ~0u / h) continue;
            tvkSetRow(resource, pitch);
            if (resource->initSurfaceBuffer(this, w, h, pitch * h, pitch, 0)) ++shaped;
            else tvkSetRow(resource, 0);
        }
        SAYSOME("shape 0x%x %ux%u mode 0x%x pitch %u: %u buffers, %u shaped", buffers, w, h, mode, pitch, present, shaped);
    }
    uint32_t getDirtyBufferBitsFromPrivateModeBits(unsigned long long mode) override {
        SAYSOME("dirty bits for mode 0x%llx", mode);
        return 0;
    }
private:
    TVKCapture capture = {};
    TVKRegion where = {};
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

// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Discovery only. Adapted from NullMoth Systems' nvrm-accel.cpp (2026).
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "re/IOGraphicsAccelerator2.h"
#include "iofam/IOAccelEventMachineFast2.h"
#include "iofam/IOAccelLegacyDisplayMachine.h"
#include "iofam/IOAccelTask.h"
#include "iofam/IOAccelMemoryMap.h"
#include "Display.h"

// Constant initialization, one line per call site even with concurrent opens.
#define ONCE(...) do { static unsigned seen; \
    if (!__atomic_exchange_n(&seen, 1u, __ATOMIC_RELAXED)) \
        IOLog("TVKAccel %s: " __VA_ARGS__, __PRETTY_FUNCTION__); } while (0)
#define TRACE() ONCE("called\n")

class TVKEvents : public IOAccelEventMachineFast2 {
    OSDeclareDefaultStructors(TVKEvents)
public:
    enum { count = 4096 }; // NullMoth's 16 KiB CPU stamp buffer
    IOBufferMemoryDescriptor *storage = nullptr;
    void writeStamp(int index, vendevtCommandRec *, unsigned value) override {
        TRACE();
        if (storage && unsigned(index) < count) {
            auto words = static_cast<unsigned *>(storage->getBytesNoCopy());
            if (words) __atomic_store_n(words + index, value, __ATOMIC_RELEASE);
        }
    }
    void prepareBarrier(vendevtBarrierRec *) override { TRACE(); }
    void completeBarrier(vendevtBarrierRec *) override { TRACE(); }
    void writeBarrierElement(vendevtBarrierRec *, int, unsigned) override { TRACE(); }
    bool checkGPUProgress() override { TRACE(); return true; } // no pending work
    bool checkChannelProgress(int) override { TRACE(); return true; }
    void *eventTimeout(int) override { TRACE(); return nullptr; }
    void free() override {
        TRACE();
        auto saved = storage;
        IOAccelEventMachineFast2::free();
        if (saved) saved->release();
    }
};
OSDefineMetaClassAndStructors(TVKEvents, IOAccelEventMachineFast2)

class TVKDisplay : public IOAccelLegacyDisplayMachine {
    OSDeclareDefaultStructors(TVKDisplay)
    enum { None, Sweeping, Swept };
    int swept = None; // the family's start ran, so its stop must too
    bool asked = false;
public:
    // With tvkboot=1 IOGraphics and our own thread may both come (Direct.inc). One of them sweeps.
    bool sweeping() const { return __atomic_load_n(&swept, __ATOMIC_ACQUIRE) == Sweeping; }
    bool wasAsked() const { return __atomic_load_n(&asked, __ATOMIC_ACQUIRE); }
    // Never sweep while booting: the family calls this from a framebuffer's
    // probe (the 2026-12-28 panic came that way). The sweep and its teardown run
    // only after the screen has been connected, by root or by tvkboot=1.
    bool start(IOPCIDevice *pci) override {
        TRACE();
        __atomic_store_n(&asked, true, __ATOMIC_RELEASE);
        int none = None;
        if (!tvkLive() || !__atomic_compare_exchange_n(&swept, &none, Sweeping, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return pci != nullptr;
        TVKSTEP("display machine: calling the family's start (framebuffer sweep)");
        const bool ok = IOAccelLegacyDisplayMachine::start(pci);
        __atomic_store_n(&swept, ok ? Swept : None, __ATOMIC_RELEASE);
        STARTLOG(4, "machine start -> %d", ok);
        IOLog("TVKAccel display machine: sweep -> %d, framebuffers %u\n", ok, getFramebufferCount());
        return ok;
    }
    void stop() override {
        TRACE();
        STARTLOG(4, "machine stop");
        if (__atomic_load_n(&swept, __ATOMIC_ACQUIRE)) IOAccelLegacyDisplayMachine::stop();
        __atomic_store_n(&swept, int(None), __ATOMIC_RELEASE);
    }
    void found_framebuffer(IOFramebuffer *fb) override {
        TRACE();
        if (!tvkLive()) return;
        TVKSTEP("display machine: calling the family's found_framebuffer");
        STARTLOG(4, "machine found framebuffer, given %d", fb != nullptr);
        IOAccelLegacyDisplayMachine::found_framebuffer(fb);
        IOLog("TVKAccel display machine: found a framebuffer, count %u\n", getFramebufferCount());
    }
    bool isCurrentFramebufferModeAcceleratorBacked(unsigned at) override {
        const bool base = IOAccelLegacyDisplayMachine::isCurrentFramebufferModeAcceleratorBacked(at);
        const bool answer = tvkPanelAnswer(2, at, base);
        tvkStartSee();
        STARTLOG(8, "machine mode backed, head %u: %d -> %d", at, base, answer);
        return answer;
    }
    bool displayModeWillChange() override {
        TRACE();
        tvkInvalidateRows();
        tvkStartSee();
        STARTLOG(4, "machine displayModeWillChange -> %d", tvkLive());
        return tvkLive();
    }
    bool displayModeDidChange() override {
        TRACE();
        tvkInvalidateRows();
        tvkStartSee();
        STARTLOG(4, "machine displayModeDidChange -> %d", tvkLive());
        return tvkLive();
    }
    bool initFramebufferResource(unsigned a, unsigned b, IOFramebuffer *fb, IOAccelResource2 *res) override {
        TRACE();
        const bool ok = tvkLive() && IOAccelLegacyDisplayMachine::initFramebufferResource(a, b, fb, res);
        tvkStartSee();
        STARTLOG(4, "machine framebuffer resource %u %u, framebuffer %d resource %d -> %d", a, b, fb != nullptr, res != nullptr, ok);
        return ok;
    }
    bool initScanoutResource(unsigned a, unsigned b, IOFramebuffer *fb, IOAccelResource2 *res) override {
        TRACE();
        const bool ok = tvkLive() && IOAccelLegacyDisplayMachine::initScanoutResource(a, b, fb, res);
        tvkStartSee();
        STARTLOG(4, "machine scanout resource %u %u, framebuffer %d resource %d -> %d", a, b, fb != nullptr, res != nullptr, ok);
        return ok;
    }
    // Only for the start log: each is passed on to Apple's class unchanged.
    void destroyFramebufferResource(unsigned a, unsigned b, IOFramebuffer *fb, IOAccelResource2 *res) override {
        STARTLOG(4, "machine destroy framebuffer resource %u %u", a, b);
        IOAccelLegacyDisplayMachine::destroyFramebufferResource(a, b, fb, res);
    }
    void framebuffer_will_power_off(unsigned at) override {
        STARTLOG(4, "machine framebuffer_will_power_off %u", at);
        IOAccelLegacyDisplayMachine::framebuffer_will_power_off(at);
    }
    void framebuffer_did_power_on(unsigned at) override {
        STARTLOG(4, "machine framebuffer_did_power_on %u", at);
        IOAccelLegacyDisplayMachine::framebuffer_did_power_on(at);
    }
    void display_mode_will_change(unsigned at) override {
        STARTLOG(4, "machine display_mode_will_change %u", at);
        IOAccelLegacyDisplayMachine::display_mode_will_change(at);
    }
    void display_mode_did_change(unsigned at) override {
        STARTLOG(4, "machine display_mode_did_change %u", at);
        IOAccelLegacyDisplayMachine::display_mode_did_change(at);
    }
    void destroyScanoutResource(unsigned a, unsigned b, IOFramebuffer *fb, IOAccelResource2 *res) override {
        STARTLOG(4, "machine destroy scanout resource %u %u", a, b);
        IOAccelLegacyDisplayMachine::destroyScanoutResource(a, b, fb, res);
    }
    void setStereo(unsigned at, IOAccelStereoMode mode) override {
        STARTLOG(4, "machine stereo, head %u", at);
        IOAccelLegacyDisplayMachine::setStereo(at, mode);
    }
    void setupFullScreen(unsigned at, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine set up full screen %u, given %d %d", at, a != nullptr, b != nullptr);
        IOAccelLegacyDisplayMachine::setupFullScreen(at, a, b);
    }
    void resetFullScreen(IOAccelEvent *e, unsigned at, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine reset full screen %u", at);
        IOAccelLegacyDisplayMachine::resetFullScreen(e, at, a, b);
    }
    void submitFlipBuffer(IOAccelEvent *e, unsigned at, unsigned n, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine flip %u %u, given %d %d", at, n, a != nullptr, b != nullptr);
        IOAccelLegacyDisplayMachine::submitFlipBuffer(e, at, n, a, b);
    }
    void setupScanout(unsigned at, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine set up scanout %u, given %d %d", at, a != nullptr, b != nullptr);
        IOAccelLegacyDisplayMachine::setupScanout(at, a, b);
    }
    void resetScanout(IOAccelEvent *e, unsigned at, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine reset scanout %u", at);
        IOAccelLegacyDisplayMachine::resetScanout(e, at, a, b);
    }
    void submitScanoutFlipBuffer(IOAccelEvent *e, unsigned at, unsigned n, IOAccelResource2 *a, IOAccelResource2 *b) override {
        STARTLOG(4, "machine scanout flip %u %u, given %d %d", at, n, a != nullptr, b != nullptr);
        IOAccelLegacyDisplayMachine::submitScanoutFlipBuffer(e, at, n, a, b);
    }
    void enableFlipInterrupt(unsigned at) override {
        STARTLOG(4, "machine enable flip interrupt %u", at);
        IOAccelLegacyDisplayMachine::enableFlipInterrupt(at);
    }
    void disableFlipInterrupt(unsigned at) override {
        STARTLOG(4, "machine disable flip interrupt %u", at);
        IOAccelLegacyDisplayMachine::disableFlipInterrupt(at);
    }
    bool isFramebufferHardwareMirrorOfFramebuffer(unsigned a, unsigned b) override {
        const bool r = IOAccelLegacyDisplayMachine::isFramebufferHardwareMirrorOfFramebuffer(a, b);
        STARTLOG(4, "machine hardware mirror %u %u -> %d", a, b, r);
        return r;
    }
    bool needsSecondaryFramebufferResources() override {
        const bool r = IOAccelLegacyDisplayMachine::needsSecondaryFramebufferResources();
        STARTLOG(4, "machine needs secondary framebuffer resources -> %d", r);
        return r;
    }
};
OSDefineMetaClassAndStructors(TVKDisplay, IOAccelLegacyDisplayMachine)

// Addresses for the family's bookkeeping only. The chip has its own page tables
// (TVKGPU) and never sees these, but without one the family refuses to use a
// surface at all: "failed to allocate GPU virtual address" (run 49, 2026-12-28).
static IORangeAllocator *paperAddresses;

class TVKTask : public IOAccelTask {
    OSDeclareDefaultStructors(TVKTask)
public:
    unsigned long long allocate(const IOAccelMemoryMap *map) override {
        TRACE();
        IORangeScalar at = 0;
        if (!tvkLive() || !map || !map->getLength() || !paperAddresses ||
            !paperAddresses->allocate(map->getLength(), &at)) return 0;
        return at;
    }
    void deallocate(const IOAccelMemoryMap *map, unsigned long long at) override {
        TRACE();
        if (at && map && paperAddresses) paperAddresses->deallocate(at, map->getLength());
    }
};
OSDefineMetaClassAndStructors(TVKTask, IOAccelTask)

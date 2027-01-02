// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Probe Metal discovery without giving the family a screen or GPU memory.
// Adapted from NullMoth Systems' nvrm-accel.cpp (2026). GPL-3.0-only.
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IORangeAllocator.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/version.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <sys/proc.h>
#include "../Gate.h"
#include "../screen/Flight.h"
#include "Family.h"
#include "Objects.h"
#include "Parents.h"
#include "Flip.h"
#include "TVKBootWay.h"

#if NM_ERA != 1200 || !defined(__x86_64__)
#error Only the Monterey x86_64 tables were checked
#endif

static int argument(const char *name) {
    int value = 0;
    return PE_parse_boot_argn(name, &value, sizeof value) ? value : 0;
}

// TVKGPU can register after this accelerator. Look up the live service
// for a new app rather than caching a boot-time guess.
static bool sharingAvailable() {
    auto match=IOService::serviceMatching("TVKGPU");
    auto services=match ? IOService::getMatchingServices(match) : nullptr;
    if (match) match->release();
    auto gpu=services ? OSDynamicCast(IOService,services->getNextObject()) : nullptr;
    auto value=gpu && !gpu->isInactive() ? gpu->copyProperty("TVKShare") : nullptr;
    bool ok=value==kOSBooleanTrue && !services->getNextObject();
    if (value) value->release();
    if (services) services->release();
    return ok;
}

int tvkDirect;
static bool parentsVerified;
static TVKMode mode() {
    if (!__atomic_load_n(&parentsVerified, __ATOMIC_ACQUIRE)) return TVKOff;
    auto root = IORegistryEntry::getRegistryRoot();
    auto value = root ? root->copyProperty("OS Build Version") : nullptr;
    auto build = OSDynamicCast(OSString, value);
    auto result = tvkMode(argument("tvkaccel"), argument("tvkaccelmetal"), argument("tvkoff"),
                          version_major, version_minor, version_revision,
                          build ? build->getCStringNoCopy() : nullptr);
    if (value) value->release();
    return result;
}

// libkmod invokes _realmain before IOKit can instantiate the matching class.
// Checking in probe alone would already allow a too-small allocation.
static kern_return_t validateParents(kmod_info_t *, void *) {
    if (!parentsMatch()) return KERN_FAILURE;
    __atomic_store_n(&parentsVerified, true, __ATOMIC_RELEASE);
    IOLog("TVKAccel parent sizes match\n");
    const int wanted = argument("tvkaccelpipe");
    if (wanted) {
        tvkPipeLevel = tvkPipe(mode(), wanted, pipeParentsMatch());
        tvkCompareRows = tvkPipeLevel == 2 && argument("tvkaccelrows") == 1;
        IOLog("TVKAccel tvkaccelpipe=%d, screen path level %d\n", wanted, tvkPipeLevel);
        const int scan = argument("tvkscan"); // 1: the screen's memory. 2: and "yes, the mode is accelerator backed"
        tvkScan = tvkPipeLevel == 2 && (scan == 1 || scan == 2) ? scan : 0;
        tvkPresentMode = tvkPipeLevel == 2 && argument("tvkflip") == 1;
        tvkLater = tvkPresentMode && argument("tvklater") == 1;
        if (tvkScan) IOLog("TVKAccel tvkscan=%d\n", tvkScan);
    }
    return KERN_SUCCESS;
}

extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
KMOD_EXPLICIT_DECL(org.thea.TVKAccel, "1.0.0", _start, _stop);
__private_extern__ kmod_start_func_t *_realmain = validateParents;
__private_extern__ kmod_stop_func_t *_antimain = nullptr;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
}

class TVKAccel : public IOGraphicsAccelerator2 {
    OSDeclareDefaultStructors(TVKAccel)
    IOBufferMemoryDescriptor *stamps = nullptr;
    // Keep NullMoth's allocator vector alive through family teardown. These
    // describe address ranges only. TVKTask refuses every actual mapping.
    IORangeAllocator *ranges[32] = {};
    bool prepared = false;
    bool published = false;
    int desktop = 0;
    IOAccelDisplayMachine *machine = nullptr; // owned by the family
    IOService *card = nullptr;
    IOMemoryMap *registers = nullptr; // read only, made once and kept until restart

    OSObject *makeTask() {
        auto t = OSTypeAlloc(TVKTask);
        if (t && !t->init(this, 1, ranges)) {
            t->release();
            return nullptr;
        }
        return t;
    }
#include "Direct.inc"
public:
    IOService *probe(IOService *provider, SInt32 *score) override {
        TRACE();
        if (mode() == TVKOff || !OSDynamicCast(IOPCIDevice, provider)) {
            ONCE("off or unsupported build/provider\n");
            return nullptr;
        }
        return IOGraphicsAccelerator2::probe(provider, score);
    }

    bool start(IOService *provider) override {
        TRACE();
        const auto stage = mode();
        if (stage == TVKOff || !OSDynamicCast(IOPCIDevice, provider) || stamps) return false;
        if (!tvkFramesStart()) return false;
        constexpr unsigned bytes = TVKEvents::count * sizeof(unsigned);
        stamps = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
            kIODirectionInOut | kIOMemoryPhysicallyContiguous, bytes, 4096);
        if (!stamps || stamps->prepare() != kIOReturnSuccess) return false;
        prepared = true;
        if (!stamps->getBytesNoCopy()) return false;
        bzero(stamps->getBytesNoCopy(), bytes);
        for (auto &range : ranges) {
            // Match the kit's 40-bit space and exclude the first MiB.
            range = IORangeAllocator::withRange(1ULL << 40, 4096);
            if (!range || !range->allocateRange(0, 0x100000)) return false;
        }
        // Kept for good: maps can be given back after this object is gone.
        if (!paperAddresses) {
            paperAddresses = IORangeAllocator::withRange(1ULL << 40, 4096, 0, IORangeAllocator::kLocking);
            if (!paperAddresses || !paperAddresses->allocateRange(0, 0x100000)) return false;
        }
        card = provider;
        if (!IOGraphicsAccelerator2::start(provider)) {
            ONCE("family start refused\n");
            return false;
        }
        if (!setProperty("IOAccelRevision", 2ULL, 32) ||
            (stage == TVKMetal &&
             (!setProperty("MetalPluginClassName", "TVKAccelDevice") ||
              !setProperty("MetalPluginName", "../../../Library/GPUBundles/TVKAccelMetal")))) {
            removeProperty("MetalPluginClassName");
            removeProperty("MetalPluginName");
            IOGraphicsAccelerator2::stop(provider);
            return false;
        }
        // WindowServer's plug-in then holds "frame scheduled" back until a staged screen picture is stored.
        if (stage == TVKMetal && tvkPresentMode && argument("tvklate") == 1)
            setProperty("TVKShowLate", true);
        if (stage == TVKMetal && __atomic_load_n(&tvkScan, __ATOMIC_ACQUIRE)) setProperty("TVKPanelStore", true);
        __atomic_store_n(&published, stage == TVKMetal, __ATOMIC_RELEASE);
        if (stage == TVKMetal) { ONCE("register metal=1\n"); }
        else { ONCE("register metal=0\n"); }
        bootPrepare(stage == TVKMetal);
        registerService();
        bootBegin();
        return true;
    }

    // Tells WindowServer the pipes take frames. The two keys are the ones
    // NullMoth publishes (nvrm-accel.cpp:1641).
    void publishPipeCapabilities() {
        auto caps = OSDictionary::withCapacity(2);
        if (!caps) return;
        caps->setObject("DisplayPipeSupported", kOSBooleanTrue);
        caps->setObject("TransactionsSupported", kOSBooleanTrue);
        setProperty("IOAccelDisplayPipeCapabilities", caps);
        caps->release();
    }

    // Test only, root only: the family's own steps, one at a time on a running desktop, to see which one ends its
    // kIOReturnNotReady for screen transactions. NullMoth delivers the mode change by hand (nvrm-accel.cpp:597).
    TVKFlip flip;
    IOReturn pokeMachine(unsigned step) {
        if (step == 10) { // the panel's light off for ten seconds, then on again whatever happens
            tvkPanelPower(false);
            IOSleep(10000);
            tvkPanelPower(true);
            return kIOReturnSuccess;
        }
        // Steps 22 to 24 draw over the first present picture and switch the screen without flipLock. Not with tvkflip=1,
        // where that picture may be the one on the screen (review 2027-01-01).
        if (step >= 22 && step < 25 && tvkPresentMode) return kIOReturnBusy;
        if (step >= 20 && step < 25) return flip.step(step, OSDynamicCast(IOPCIDevice, card));
        if (!machine || !machine->getFramebufferCount()) return kIOReturnNotReady;
        IOLog("TVKAccel poke %u\n", step);
        if (tvkFirstPipe) tvkFirstPipe->report("before");
        switch (step) {
        case 1: enableAccelerator(); break;
        case 2: machine->display_mode_will_change(0); machine->display_mode_did_change(0); break;
        case 3: machine->framebuffer_did_power_on(0); break;
        case 4: machine->framebuffer_will_power_off(0); machine->framebuffer_did_power_on(0); break;
        case 5: break; // only the report
        case 6: case 7:
            __atomic_store_n(&tvkGive, step == 6, __ATOMIC_RELEASE);
            machine->display_mode_will_change(0); machine->display_mode_did_change(0);
            break;
        case 8: case 9: __atomic_store_n(&tvkLater, step == 8 && tvkPresentMode, __ATOMIC_RELEASE); break;
        default: return kIOReturnBadArgument;
        }
        if (tvkFirstPipe) tvkFirstPipe->report("after");
        IOLog("TVKAccel poke %u done\n", step);
        return kIOReturnSuccess;
    }

    // The only ways the screen gets connected: root asks for it on a running
    // system, or tvkboot=1 (Direct.inc). NullMoth re-runs the family's sweep the same way (nvrm-accel.cpp:712).
    IOReturn connectScreen() {
        auto pci = OSDynamicCast(IOPCIDevice, card);
        if (!tvkPipeLevel || !machine || !pci) return kIOReturnUnsupported;
        if (__atomic_exchange_n(&tvkConnected, 1, __ATOMIC_ACQ_REL)) return kIOReturnSuccess;
        TVKSTEP("connect: starting the display machine");
        if (!machine->start(pci)) {
            __atomic_store_n(&tvkConnected, 0, __ATOMIC_RELEASE);
            return kIOReturnError;
        }
        // IOGraphics may be in the middle of the same sweep.
        for (unsigned n = 0; tvkDirect && n < 100 && static_cast<TVKDisplay *>(machine)->sweeping(); ++n) IOSleep(20);
        if (!machine->getFramebufferCount()) tvkOfferFramebuffers(card, machine);
        if (machine->getFramebufferCount() == 1) tvkPresentConnect(card);
        else tvkPresentOff();
        if (tvkPipeLevel == 2) publishPipeCapabilities();
        // Until this call the family answers every screen transaction with kIOReturnNotReady (0x2d8 in CoreDisplay's log on
        // the test Mac, 2026-12-30 09:52). NullMoth found the cause and calls it from its start (nvrm-accel.cpp:623, 806).
        if (tvkPipeLevel == 2 && machine->getFramebufferCount()) {
            enableAccelerator();
            setProperty("TVKEnabled", true);
            IOLog("TVKAccel enabled, screen transactions may come in\n");
        }
        // tvkgl=1: name the OpenGL renderer that Apple ships on top of Metal, and a renderer ID, as NullMoth does once a
        // screen is there (nvrm-accel.cpp:693, 893). WindowServer still composes with the processor without them (2026-12-30).
        if (argument("tvkgl") == 1 && tvkPipeLevel == 2) {
            setProperty("IOGLBundleName", "AppleMetalOpenGLRenderer");
            setProperty("IOVARendererID", 0x01020000ULL, 32);
            IOLog("TVKAccel tvkgl=1, OpenGL renderer named\n");
        }
        setProperty("TVKDeviceControl", tvkStartDeviceControl(card, tvkScreen));
        setProperty("TVKPipe", true);
        extern IOService *tvkNode;
        tvkNode = this;
        if (tvkPipeLevel == 2 && __atomic_load_n(&desktop, __ATOMIC_ACQUIRE)) tvkPointerConnect(true);
        IOLog("TVKAccel screen connected, framebuffers %u\n", machine->getFramebufferCount());
        return kIOReturnSuccess;
    }

    IOReturn switchBeam(bool on) {
        auto pci = OSDynamicCast(IOPCIDevice, card);
        if (!registers && pci) registers = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache | kIOMapReadOnly);
        if (!registers || registers->getLength() < 0x617000) return kIOReturnNoMemory;
        tvkBeamStart(reinterpret_cast<const volatile uint8_t *>(registers->getVirtualAddress()));
        __atomic_store_n(&tvkBeam, on ? 1 : 0, __ATOMIC_RELEASE);
        IOLog("TVKAccel beam=%d\n", on);
        return kIOReturnSuccess;
    }

    void stop(IOService *provider) override {
        TRACE();
        bootStop();
        tvkPanelForget();
        tvkPresentOff();
        __atomic_store_n(&published, false, __ATOMIC_RELEASE);
        // The boot timers and two other files hold this object: wait for a timer that is running, and let go of the rest
        // (review 2027-01-01). goodCall first, as it arms syncCall. Not thread_call_cancel_wait: macOS refuses a kext that
        // asks for it (review 2027-01-02). No timer call stops this service, so none waits for itself here.
        const bool goodDone = goodFlight.finish(goodCall), syncDone = syncFlight.finish(syncCall),
                   undoDone = undoFlight.finish(undoCall);
        if (!goodDone || !syncDone || !undoDone)
            IOLog("TVKAccel stopping with a boot timer still running: good %d, sync %d, undo %d\n", !goodDone, !syncDone,
                  !undoDone);
        extern IOService *tvkNode, *tvkScanService;
        if (tvkNode == this) tvkNode = nullptr;
        if (tvkScanService == this) tvkScanService = nullptr;
        IOGraphicsAccelerator2::stop(provider);
    }

    void free() override {
        TRACE();
        auto saved = stamps;
        bool complete = prepared;
        IORangeAllocator *held[32];
        for (unsigned i = 0; i < 32; ++i) held[i] = ranges[i];
        IOGraphicsAccelerator2::free();
        if (complete) saved->complete();
        if (saved) saved->release();
        for (auto r : held) if (r) r->release();
    }

    IOReturn newUserClient(task_t task, void *security, UInt32 type, IOUserClient **out) override {
        TRACE();
        if (!out) return kIOReturnBadArgument;
        *out = nullptr;
        char name[33] = {};
        proc_selfname(name, sizeof name);
        tvkStartSee();
        const bool server = tvkEqual(name, "WindowServer");
        if (server) { bootWait(); bootServer(proc_selfpid()); }
        int desk=__atomic_load_n(&desktop, __ATOMIC_ACQUIRE);
        if (!__atomic_load_n(&published, __ATOMIC_ACQUIRE) ||
            (!tvkProbe(name,desk) && !(tvkProbeShared(name,desk,1) && sharingAvailable())))
            return kIOReturnUnsupported;
        if (server) tvkScanServer(proc_selfpid());
        const IOReturn r = IOGraphicsAccelerator2::newUserClient(task, security, type, out);
        if (server && r == kIOReturnSuccess) bootServed(proc_selfpid());
        STARTLOG(16, "user client type %u for %s -> 0x%x, given %d", unsigned(type), name, r, *out != nullptr);
        return r;
    }

    // Root switches WindowServer on or off without a restart, and every boot
    // begins with it off, so a broken session is one restart from working.
    IOReturn setProperties(OSObject *props) override {
        auto wanted = OSDynamicCast(OSDictionary, props);
        auto value = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKDesktop")) : nullptr;
        auto pipe = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKPipe")) : nullptr;
        auto forward = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKForward")) : nullptr;
        auto trace = wanted ? OSDynamicCast(OSNumber, wanted->getObject("TVKTrace")) : nullptr;
        auto beam = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKBeam")) : nullptr;
        auto trial = wanted ? OSDynamicCast(OSNumber, wanted->getObject("TVKPanelTrial")) : nullptr;
        auto photo = wanted ? OSDynamicCast(OSNumber, wanted->getObject("TVKPhoto")) : nullptr;
        auto poke = wanted ? OSDynamicCast(OSNumber, wanted->getObject("TVKPoke")) : nullptr;
        auto show = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKShow")) : nullptr;
        auto rules = wanted ? OSDynamicCast(OSBoolean, wanted->getObject("TVKRules")) : nullptr;
        if (!rules && !show && !value && !pipe && !forward && !trace && !photo && !beam && !trial && !poke) return kIOReturnUnsupported;
        if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess)
            return kIOReturnNotPrivileged;
        if (rules) return rules->isTrue() ? bootRules() : kIOReturnUnsupported;
        if (show) return show->isTrue() ? kIOReturnUnsupported : tvkPresentStop();
        if (value && !value->isTrue() && tvkPresentOff() != kIOReturnSuccess) return kIOReturnIOError;
        if (beam) return switchBeam(beam->isTrue());
        if (poke) return pokeMachine(poke->unsigned32BitValue());
        if (trial) return tvkPanelTrial(trial->unsigned64BitValue());
        if (photo) return tvkPhoto(photo->unsigned64BitValue());
        if (forward) {
            __atomic_store_n(&tvkForward, forward->isTrue() ? 1 : 0, __ATOMIC_RELEASE);
            IOLog("TVKAccel forward=%d\n", forward->isTrue());
        }
        if (trace) __atomic_store_n(&tvkTrace, int(min(trace->unsigned32BitValue(), 400u)), __ATOMIC_RELEASE);
        if (!value && !pipe) return kIOReturnSuccess;
        // Connecting cannot be undone short of a restart, so false is refused.
        if (pipe) return pipe->isTrue() ? connectScreen() : kIOReturnUnsupported;
        __atomic_store_n(&desktop, value->isTrue() ? 1 : 0, __ATOMIC_RELEASE);
        setProperty("TVKDesktop", value->isTrue());
        IOLog("TVKAccel desktop=%d\n", value->isTrue());
        if (tvkPipeLevel == 2 && __atomic_load_n(&tvkConnected, __ATOMIC_ACQUIRE)) tvkPointerConnect(value->isTrue());
        return kIOReturnSuccess;
    }

    uint64_t getStampMemory(unsigned *n) override {
        TRACE();
        if (n) *n = prepared ? TVKEvents::count : 0;
        return prepared ? reinterpret_cast<uint64_t>(stamps) : 0;
    }
    OSObject *newEventMachine() override {
        TRACE();
        if (!prepared) return nullptr;
        auto events = OSTypeAlloc(TVKEvents);
        if (events) { stamps->retain(); events->storage = stamps; }
        return events;
    }
    OSObject *createKernelGPUTask() override { TRACE(); return makeTask(); }
    OSObject *createUserGPUTask() override { TRACE(); return makeTask(); }
    // The family reads this during start, a name pointer among other things, so an
    // empty one is the bigger risk. Offsets are the ones NullMoth's driver writes;
    // his compiled macOS 12 driver stores to the same ones (checked 2026-12-28).
    // Sizes are lowered to what a 320M has.
    void populateAccelConfig(IOAccelConfig *config) override {
        TRACE();
        auto p = reinterpret_cast<uint8_t *>(config);
        if (!p || (reinterpret_cast<uintptr_t>(p) & 0xfff) + 0x70 > 0x1000) {
            ONCE("config missing or crosses a page, left alone\n");
            return;
        }
        // What the family left here is not logged: it holds kernel pointers (review 2027-01-01).
        auto word = [p](unsigned at, uint32_t v) { *reinterpret_cast<uint32_t *>(p + at) = v; };
        auto pair = [p](unsigned at, uint64_t v) { *reinterpret_cast<uint64_t *>(p + at) = v; };
        pair(0x00, reinterpret_cast<uint64_t>("TVKAccelerator"));
        word(0x08, 0x30844300);
        word(0x0c, 15);
        word(0x18, 8);
        word(0x28, 1);          // framebuffers
        word(0x30, 0x20002000); // largest texture, 8192 each way
        word(0x34, 0x2000);
        word(0x38, 0x2000);
        p[0x44] = 0;
        p[0x46] = 1;
        p[0x47] = 1;
        pair(0x48, 0x0000001F0000000Full);
        pair(0x50, 0x7FFFFFFF0000001Full);
        pair(0x58, 0x0000000C00000000ull);
        word(0x64, 0x4b);
    }
    bool configureDevice(IOPCIDevice *pci) override { TRACE(); return pci != nullptr; }
    void teardownDevice(IOPCIDevice *) override { TRACE(); }
    bool configIsHeadless() override {
        TRACE();
        const bool headless = tvkPipeLevel ? IOGraphicsAccelerator2::configIsHeadless() : true;
        STARTLOG(4, "configIsHeadless -> %d", headless);
        return headless;
    }
    OSObject *newDisplayMachine() override {
        TRACE();
        auto made = OSTypeAlloc(TVKDisplay);
        machine = made;
        return made;
    }

    // With the screen path off, reject before the family's create helpers can
    // try to initialize a pipe.
    OSObject *createDisplayPipe(IOFramebuffer *fb, unsigned at) override {
        TRACE();
        if (!tvkLive()) return nullptr;
        TVKSTEP("calling the family's createDisplayPipe");
        OSObject *made = IOGraphicsAccelerator2::createDisplayPipe(fb, at);
        STARTLOG(4, "create display pipe %u, given %d", at, made != nullptr);
        return made;
    }
    OSObject *newDisplayPipe() override {
        TRACE();
        return tvkLive() ? OSTypeAlloc(TVKDisplayPipe) : nullptr;
    }
    OSObject *newGLContext() override { TRACE(); STARTLOG(4, "new GL context, none given"); return nullptr; }
    OSObject *newCLContext() override { TRACE(); STARTLOG(4, "new CL context, none given"); return nullptr; }
    OSObject *new2DContext() override { TRACE(); STARTLOG(4, "new 2D context"); return tvkMake2DContext(); }
    OSObject *newVideoContext() override { TRACE(); STARTLOG(4, "new Video context, none given"); return nullptr; }
    OSObject *newSurface() override { TRACE(); STARTLOG(8, "new surface"); return tvkMakeSurface(); }
    OSObject *newSysMemory() override {
        TRACE();
        if (!tvkLive()) return nullptr;
        TVKSTEP("newSysMemory");
        return OSTypeAlloc(TVKSysMemory);
    }
    OSObject *newVidMemory() override {
        TRACE();
        if (!tvkLive()) return nullptr;
        TVKSTEP("newVidMemory");
        return OSTypeAlloc(TVKVidMemory);
    }
    OSObject *newResource() override {
        TRACE();
        if (!tvkLive()) return nullptr;
        TVKSTEP("newResource");
        return OSTypeAlloc(TVKResource);
    }
    OSObject *newMemoryMap() override {
        TRACE();
        if (!tvkLive()) return nullptr;
        TVKSTEP("newMemoryMap");
        return OSTypeAlloc(TVKMemoryMap);
    }
};
OSDefineMetaClassAndStructors(TVKAccel, IOGraphicsAccelerator2)

// Our own screen driver, first version: adopt the running picture and change nothing.
// Why (2026-12-30): the panel belongs to macOS's boot framebuffer, which holds one picture and blocks system sleep.
// v1 answers as that driver does. It sets no clock, mode or output and writes no display register.
// Gamma tables are accepted and ignored, as the boot framebuffer's IOBootNDRV does, unless tvkcolour=1: then they are
// turned into the chip's colour table and handed to the accelerator, which has the registers (../kext/Colour.inc).
// Off unless tvkscreen=1. tvkoff=1 always wins. Every refusal is in probe, so the boot framebuffer keeps the screen.
// Power handling follows Apple's published IONDRVFramebuffer; the timer vertical blank follows NullMoth's
// NMGopFB (kexts/NMGopFB/gopfb.cpp). SPDX-License-Identifier: GPL-3.0-only
#ifdef TVK_HOST
#include "standins.h"
#else
#include <IOKit/IOLib.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include <IOKit/ndrvsupport/IOMacOSVideo.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <IOKit/IODeviceMemory.h>
#include <pexpert/pexpert.h>
#include <kern/thread_call.h>
#include <mach/kmod.h>
extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
KMOD_EXPLICIT_DECL(org.thea.TVKScreen, "0.1.0", _start, _stop);
__private_extern__ kmod_start_func_t *_realmain = nullptr;
__private_extern__ kmod_stop_func_t *_antimain = nullptr;
}
#endif
#include "tvk_hw.h"
#include "kext/display.h"
#include "check.h"
#include "Sleep.h"
#include "../kext/Pointer.h"
#include "Bright.h"
#include "VblIdle.h"
#include "Flight.h"
#include "../kext/Colour.h"

#define SAY(fmt, ...) IOLog("TVKScreen: " fmt "\n", ##__VA_ARGS__)

static int argument(const char *name) {
    int value = 0;
    return PE_parse_boot_argn(name, &value, sizeof value) ? value : 0;
}

// ---- display.h's read-only checks, on mappings held only during probe ----
struct TVKLook { volatile uint32_t *registers, *instance; };
static uint32_t lookRegister(void *c, uint32_t a) {
    return (a & 3) || a >= 0x1000000 ? ~0u : static_cast<TVKLook *>(c)->registers[a / 4];
}
static uint32_t lookInstance(void *c, uint32_t a) {
    return (a & 3) || a >= 0x10000 ? ~0u : static_cast<TVKLook *>(c)->instance[a / 4];
}
static bool displayStateOK(IOPCIDevice *card, uint32_t *slider) {
    IODeviceMemory *registers = card->getDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0);
    IODeviceMemory *instance = IODeviceMemory::withRange(GPU_PHYS, 0x10000);
    IOMemoryMap *r = registers ? registers->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
    IOMemoryMap *i = instance ? instance->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
    gpu *d = static_cast<gpu *>(IOMalloc(sizeof(gpu)));
    bool ok = false;
    if (r && i && d && r->getLength() >= 0x1000000 && (card->configRead16(kIOPCIConfigCommand) & 2)) {
        TVKLook look = { reinterpret_cast<volatile uint32_t *>(r->getVirtualAddress()),
                         reinterpret_cast<volatile uint32_t *>(i->getVirtualAddress()) };
        bzero(d, sizeof *d);
        d->io.ctx = &look;
        d->io.rd = lookRegister;
        d->io.load = lookInstance;
        d->limit = GPU_END;
        if (rd(d, 0) == 0x0af000a2 && scanout::boundsOK(d)) {
            // UnknownBase is what TVKGPU also lets pass: the address is checked against the console instead.
            const unsigned cause = scanout::display(d, false);
            SAY("display check %u", cause);
            ok = cause == scanout::OK || cause == scanout::UnknownBase;
            // The firmware's brightness, so the slider starts where the panel is (output 0, kext/Panel.h).
            *slider = tvkSlider(lookRegister(&look, 0x61c084) & 0xffffff, lookRegister(&look, 0x61c080) & 0xffffff);
        }
    }
    if (d) IOFree(d, sizeof(gpu));
    if (i) i->release();
    if (r) r->release();
    if (instance) instance->release();
    return ok;
}

// The class name matters: CoreDisplay reads it to tell the vendor (its log line GetSystemGPUVendors, 2026-12-30), and
// NullMoth found it looks for the class NVDA (kexts/NVRMFB/fb/nvrm-fb.cpp:1025).
class NVDA : public IOFramebuffer {
    OSDeclareDefaultStructors(NVDA)
    uint64_t base = 0; // v2 adds a second scanout picture here and flips between the two
    TVKTiming timing = {};
    bool timed = false, powered = false;
    unsigned power = 2;
    uint8_t edid[128] = {};
    IOFBInterruptProc vblProc = nullptr;
    OSObject *vblTarget = nullptr;
    void *vblRef = nullptr;
    int vblEnabled = 0;
    thread_call_t vblTimer = nullptr;
    TVKFlight vblFlight, lidFlight;
    uint64_t vblNext = 0;
    TVKVblIdle vblIdle;

    // 1.0 in 16.16 until WindowServer sets another. Without an answer CoreDisplay skips the display's profile
    // (NullMoth, kexts/NVRMFB/fb/nvrm-fb.cpp:5537), and on the test Mac it made a colour table of length 0 (2026-12-30).
    uintptr_t gammaScale[3] = { 0x10000, 0x10000, 0x10000 };
    static int gammaChannel(IOSelect a) {
        return a == kIOFBRedGammaScaleAttribute ? 0 : a == kIOFBGreenGammaScaleAttribute ? 1 :
               a == kIOFBBlueGammaScaleAttribute ? 2 : -1;
    }
    int connectProc = 0; // only its address is used
    unsigned gammaSeen = 0;
    bool colour = false; // tvkcolour=1
    uint16_t lut[TVK_LUT_WORDS] = {};
    TVKColourKind lutKind = TVK_COLOUR_IGNORE; // the last table that was not ignored
    void (*colourSink)(const uint16_t *table) = nullptr; // the accelerator's
    void handColour() {
        void (*to)(const uint16_t *) = __atomic_load_n(&colourSink, __ATOMIC_ACQUIRE);
        if (to && lutKind != TVK_COLOUR_IGNORE) to(lutKind == TVK_COLOUR_TABLE ? lut : nullptr);
    }
    // Two callers: macOS (setGammaTable) and the login program (setProperties).
    IOLock *gammaLock = nullptr;
    IOReturn takeGamma(UInt32 channels, UInt32 count, UInt32 width, const void *data) {
        if (gammaLock) IOLockLock(gammaLock);
        const IOReturn r = sawGamma(channels, count, width, data);
        if (gammaLock) IOLockUnlock(gammaLock);
        return r;
    }
    IOReturn sawGamma(UInt32 channels, UInt32 count, UInt32 width, const void *data) {
        static const char *const kinds[] = { "ignored", "a straight line, no table", "a table" };
        TVKColourKind kind = TVK_COLOUR_IGNORE;
        if (colour) {
            // Built aside: an ignored table must leave the last one as it is.
            uint16_t *next = static_cast<uint16_t *>(IOMalloc(sizeof lut));
            if (!next) return kIOReturnNoMemory;
            kind = tvkColourBuild(data, channels, count, width, next);
            if (kind != TVK_COLOUR_IGNORE) {
                bcopy(next, lut, sizeof lut);
                lutKind = kind;
                handColour();
            }
            IOFree(next, sizeof lut);
        }
        if (gammaSeen++ < 12) {
            SAY("gamma table: %u channels, %u entries of %u bits, %s", unsigned(channels), unsigned(count), unsigned(width),
                colour ? kinds[kind] : "accepted and not applied");
            if (kind != TVK_COLOUR_IGNORE) SAY("gamma table: full values red %u green %u blue %u of 16376",
                                               lut[255 * 4], lut[255 * 4 + 1], lut[255 * 4 + 2]);
        }
        return kIOReturnSuccess;
    }

    // While the accelerator takes the pointer, macOS is told there is a hardware one (Pointer.h).
    TVKPointerSink *sink = nullptr;
    uint32_t *pointer = nullptr; // the converted image, kept until a restart
    unsigned pointerImages = 0;
    void (*light)(bool on) = nullptr; // the accelerator's: it has the chip's registers, this driver only reads
#ifdef TVK_HOST
public:
#endif
    TVKBrightness *brightness = nullptr;
    uint32_t firstSlider = TVKSliderMax;
    void panel(bool on) {
        void (*to)(bool) = __atomic_load_n(&light, __ATOMIC_ACQUIRE);
        SAY("display %s%s", on ? "on" : "off", to ? "" : ", no accelerator to switch the light");
        if (to) to(on);
    }

    // Real sleep is allowed only with tvkscreensleep=1 (Sleep.h). The registers stay mapped, read-only, for its record.
    IOPCIDevice *chip = nullptr;
    IOMemoryMap *window = nullptr;
    IOPMPowerState states[3] = {};
    bool canSleep() const { return window != nullptr; }
    // tvkscreensleep=1 alone let the Mac sleep when nothing could bring the picture back: the GPU driver says
    // TVKWakeReady only with tvkwake, tvkrecover and tvkgpu=3, and after it has read the video BIOS (review 2027-01-02).
    static bool gpuCanWake() {
        OSDictionary *match = serviceMatching("TVKGPU");
        if (!match) return false;
        IOService *gpu = waitForMatchingService(match, 5000000000ull);
        match->release();
        if (!gpu) return false;
        const bool ready = gpu->getProperty("TVKWakeReady") != nullptr;
        gpu->release();
        return ready;
    }
    void sleepRecord(bool waking) {
        if (!canSleep()) return;
        const volatile uint32_t *r = reinterpret_cast<volatile uint32_t *>(window->getVirtualAddress());
        const auto read = [r](uint32_t a) { return r[a / 4]; };
        if (!waking) { asleep.take(read); SAY("going to sleep"); return; }
        lost = asleep.changed(read, [](uint32_t a, uint32_t was, uint32_t now) { SAY("wake: %06x was %08x now %08x", a, was, now); });
        SAY("woke: %u registers differ", lost);
    }

    uint32_t refresh() const { return timed ? timing.refresh : 60u << 16; }
    void armVbl() {
        uint64_t period, now = mach_absolute_time();
        nanoseconds_to_absolutetime(timed ? (1000000000ull << 16) / timing.refresh : 16666667ull, &period);
        vblNext = vblNext && vblNext + period > now ? vblNext + period : now + period;
        vblFlight.arm(vblTimer, vblNext);
    }
    // macOS ignores the lid until the display code sends this, 15 s after a start or a wake. IOGraphics never does on
    // the test Mac ("clamshell ... disabled 1", 2026-12-31 11:32), and it switches the lid off again before each sleep.
    static void lidFire(thread_call_param_t me, thread_call_param_t) {
        TVKFlight::Run run(static_cast<NVDA *>(me)->lidFlight);
        if (static_cast<NVDA *>(me)->power == 0) return; // asleep again: the next wake sends it
        IOPMrootDomain *root = IOService::getPMRootDomain();
        const IOReturn r = root ? root->receivePowerNotification(kIOPMEnableClamshell) : kIOReturnNotFound;
        SAY("lid: closing it puts the Mac to sleep now, 0x%x", r);
    }
    void lidSoon() {
        if (!lidTimer) return;
        uint64_t when;
        clock_interval_to_deadline(15, kSecondScale, &when);
        lidFlight.arm(lidTimer, when);
    }
    static void vblFire(thread_call_param_t me, thread_call_param_t) {
        NVDA *s = static_cast<NVDA *>(me);
        TVKFlight::Run run(s->vblFlight);
        IOFBInterruptProc proc = __atomic_load_n(&s->vblProc, __ATOMIC_ACQUIRE);
        if (!proc) return;
        if (__atomic_load_n(&s->vblEnabled, __ATOMIC_SEQ_CST)) proc(s->vblTarget, s->vblRef);
        else if (s->vblIdle.mayStop(&s->vblEnabled)) {
            if (s->vblIdle.stops <= 16) SAY("vblank timer stopped, %u times so far", s->vblIdle.stops);
            return;
        }
        s->armVbl();
    }

public:
    TVKSleepRecord asleep = {};
    thread_call_t lidTimer = nullptr; // only with tvklid=1
    unsigned lost = 0;
    IOService *probe(IOService *provider, SInt32 *score) override {
        if (argument("tvkoff") == 1 || argument("tvkscreen") != 1) return nullptr;
        IOPCIDevice *card = OSDynamicCast(IOPCIDevice, provider->getParentEntry(gIOServicePlane));
        if (!card) { SAY("refused: no card above the nub"); return nullptr; }
        TVKScreenFacts f = {};
        f.card = card->configRead16(kIOPCIConfigVendorID) | uint32_t(card->configRead16(kIOPCIConfigDeviceID)) << 16;
        f.bootDisplay = provider->getProperty("AAPL,boot-display") != nullptr;
        OSNumber *id = OSDynamicCast(OSNumber, provider->getProperty("IOFBDependentID"));
        OSNumber *index = OSDynamicCast(OSNumber, provider->getProperty("IOFBDependentIndex"));
        f.hasDependent = id && index;
        if (index) f.dependentIndex = index->unsigned32BitValue();
        PE_Video v = {};
        if (IOService::getPlatform()->getConsoleInfo(&v) != kIOReturnSuccess) { SAY("refused: no console"); return nullptr; }
        f.base = uint64_t(v.v_baseAddr) & ~3ull;
        f.width = v.v_width; f.height = v.v_height; f.rowBytes = v.v_rowBytes; f.depth = v.v_depth;
        const uint8_t registers[TVKS_BARS] = { kIOPCIConfigBaseAddress1, kIOPCIConfigBaseAddress3 };
        for (unsigned i = 0; i < TVKS_BARS; ++i)
            if (IODeviceMemory *m = card->getDeviceMemoryWithRegister(registers[i])) {
                f.bar[i] = m->getPhysicalAddress();
                f.barLength[i] = m->getLength();
            }
        SAY("probe: card %08x console %llx %llux%llu pitch %llu depth %llu bars %llx %llx", f.card,
            (unsigned long long)f.base, (unsigned long long)f.width, (unsigned long long)f.height,
            (unsigned long long)f.rowBytes, (unsigned long long)f.depth,
            (unsigned long long)f.bar[0], (unsigned long long)f.bar[1]);
        const char *why = tvkScreenRefusal(f);
        const OSMetaClass *parent = OSTypeID(IOFramebuffer);
        if (!why && (!parent || parent->getClassSize() != sizeof(IOFramebuffer))) why = "IOFramebuffer is another size";
        if (!why && !displayStateOK(card, &firstSlider)) why = "display state";
        if (why) { SAY("refused: %s; the boot framebuffer keeps the screen", why); return nullptr; }
        base = f.base;
        chip = card;
        OSData *panel = OSDynamicCast(OSData, provider->getProperty("EDID"));
        if (panel && panel->getLength() >= sizeof edid) {
            bcopy(panel->getBytesNoCopy(), edid, sizeof edid);
            timed = tvkPanelTiming(edid, sizeof edid, &timing);
        }
        SAY("panel timing %s, refresh %u/65536", timed ? "from EDID" : "unknown", refresh());
        return IOFramebuffer::probe(provider, score);
    }

    bool start(IOService *provider) override {
        // Set before IOFramebuffer::start, which makes the shared controller only if the ID is there.
        OSObject *id = provider->getProperty("IOFBDependentID");
        OSObject *index = provider->getProperty("IOFBDependentIndex");
        if (!base || !id || !index) return false;
        setProperty("IOFBDependentID", id);
        setProperty("IOFBDependentIndex", index);
        colour = argument("tvkcolour") == 1;
        if (colour && !gammaLock) gammaLock = IOLockAlloc();
        setProperty("IOFBGammaWidth", colour ? TVK_LUT_WIDTH : 8, 32);
        setProperty("IOFBGammaCount", 256, 32);
        if (!IOFramebuffer::start(provider)) { SAY("IOFramebuffer::start failed"); return false; }
        IODeviceMemory *registers = argument("tvkscreensleep") == 1 ?
            chip->getDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0) : nullptr;
        window = registers ? registers->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
        SAY("adopted the screen%s", canSleep() ? ", sleep allowed" : "");
        if (colour && gammaLock) setProperty("TVKColourFollow", 1, 32); // colour/follow.c looks for this
        if (argument("tvklid") == 1 && canSleep() && !lidTimer) lidTimer = thread_call_allocate(lidFire, this);
        lidSoon();
        // Before macOS starts its display object below us, which searches here for who can set brightness.
        if (argument("tvkbright") == 1) {
            brightness = new TVKBrightness;
            if (brightness && brightness->init() && brightness->attach(this)) brightness->shows(firstSlider);
            else if (brightness) { brightness->release(); brightness = nullptr; }
            SAY("brightness offered: %d, now %u of %u", brightness != nullptr, unsigned(firstSlider), unsigned(TVKSliderMax));
        }
        return true;
    }

    void stop(IOService *provider) override {
        unregisterInterrupt(&vblProc);
        // Wait for a call that is running: both read this object, which is going away (review 2027-01-01).
        // unregisterInterrupt itself does not wait: its callers were not checked for what they hold.
        const bool lidDone = lidFlight.finish(lidTimer), vblDone = vblFlight.finish(vblTimer);
        if (!lidDone || !vblDone) SAY("stopping with a timer still running: lid %d, vblank %d", !lidDone, !vblDone);
        if (window) window->release();
        window = nullptr;
        if (brightness) { brightness->write(nullptr); brightness->detach(this); brightness->release(); brightness = nullptr; }
        IOFramebuffer::stop(provider);
    }

    IOReturn enableController() override {
        if (!powered) {
            if (canSleep() && !gpuCanWake()) {
                SAY("no sleep: the GPU driver is not ready to restore the screen after a wake");
                window->release();
                window = nullptr;
            }
            // As the boot framebuffer: three states, all blocking system sleep. Nothing restores a display yet, so
            // sleep is only let through for the measurement in Sleep.h.
            const unsigned long hold = canSleep() ? 0 : kIOPMPreventSystemSleep;
            const IOPMPowerState wanted[3] = {
                { 1, hold, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
                { 1, hold, 0, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 },
                { 1, hold | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 },
            };
            for (unsigned i = 0; i < 3; ++i) states[i] = wanted[i];
            registerPowerDriver(this, states, 3);
            temporaryPowerClampOn();
            changePowerStateTo(1);
            powered = true;
        }
        return kIOReturnSuccess;
    }

    IOReturn getAttribute(IOSelect attribute, uintptr_t *value) override {
        const int c = gammaChannel(attribute);
        if (value && c >= 0) { *value = gammaScale[c]; return kIOReturnSuccess; }
        if (value && attribute == kIOHardwareCursorAttribute) {
            // Always yes: macOS asks before the accelerator is there and keeps the answer (2026-12-30 10:19). While
            // there is no sink each image is refused, and IOFramebuffer then draws that pointer itself.
            static unsigned asked;
            if (asked++ < 4) SAY("asked for a hardware pointer, accelerator there: %d", sink != nullptr);
            *value = 1;
            return kIOReturnSuccess;
        }
        if (value && attribute == kIOWindowServerActiveAttribute) { *value = 1; return kIOReturnSuccess; }
        return IOFramebuffer::getAttribute(attribute, value);
    }
    IOReturn setAttribute(IOSelect attribute, uintptr_t value) override {
        const int c = gammaChannel(attribute);
        if (c >= 0) { gammaScale[c] = value; return kIOReturnSuccess; }
        if (attribute == kIOWindowServerActiveAttribute) return kIOReturnSuccess;
        if (attribute != kIOPowerStateAttribute) return IOFramebuffer::setAttribute(attribute, value);
        const unsigned to = value > 2 ? 2 : unsigned(value);
        TVKPowerEvent events[4];
        tvkPowerEvents(power, to, events);
        const bool waking = power == 0;
        power = to;
        if (to == 0) lidFlight.cancel(lidTimer);
        if (waking && to) lidSoon();
        if (waking || to == 0) sleepRecord(waking); // before the light goes off, and as soon as we are back
        for (TVKPowerEvent e : events) {
            if (e == TVKP_WILL_OFF) handleEvent(kIOFBNotifyWillPowerOff);
            if (e == TVKP_DID_OFF) { handleEvent(kIOFBNotifyDidPowerOff); panel(false); }
            if (e == TVKP_WILL_ON) panel(true);
            if (e == TVKP_WILL_ON) handleEvent(kIOFBNotifyWillPowerOn);
            if (e == TVKP_DID_ON) handleEvent(kIOFBNotifyDidPowerOn);
            if (e == TVKP_WILL_SLEEP) handleEvent(kIOFBNotifyWillSleep, reinterpret_cast<void *>(1));
            if (e == TVKP_DID_WAKE) handleEvent(kIOFBNotifyDidWake, reinterpret_cast<void *>(1));
        }
        return kIOReturnSuccess;
    }

    using IOFramebuffer::callPlatformFunction;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *a, void *b, void *c, void *d) override {
        if (name && name->isEqualTo("TVKPanelPower")) {
            __atomic_store_n(&light, reinterpret_cast<void (*)(bool)>(a), __ATOMIC_RELEASE);
            if (a && power != 2) panel(false); // the display went to sleep before the accelerator came
            return kIOReturnSuccess;
        }
        if (name && name->isEqualTo("TVKPanelLevel")) {
            if (!brightness) return kIOReturnUnsupported;
            brightness->write(reinterpret_cast<void (*)(uint32_t)>(a));
            return kIOReturnSuccess;
        }
        if (name && name->isEqualTo("TVKColourSink")) {
            __atomic_store_n(&colourSink, reinterpret_cast<void (*)(const uint16_t *)>(a), __ATOMIC_RELEASE);
            // The tables came before the accelerator did. Under the lock, so that a new table cannot change this one half
            // way to the chip (review 2027-01-01).
            if (gammaLock) IOLockLock(gammaLock);
            handColour();
            if (gammaLock) IOLockUnlock(gammaLock);
            return kIOReturnSuccess;
        }
        if (!name || !name->isEqualTo("TVKPointerSink")) return IOFramebuffer::callPlatformFunction(name, wait, a, b, c, d);
        if (a && !pointer) pointer = static_cast<uint32_t *>(IOMalloc(TVK_POINTER * TVK_POINTER * 4));
        if (a && !pointer) return kIOReturnNoMemory;
        __atomic_store_n(&sink, static_cast<TVKPointerSink *>(a), __ATOMIC_RELEASE);
        SAY("pointer: %s", a ? "drawn by the accelerator" : "left to macOS");
        return kIOReturnSuccess;
    }
    IOReturn setCursorImage(void *image) override {
        TVKPointerSink *to = __atomic_load_n(&sink, __ATOMIC_ACQUIRE);
        static unsigned refused;
        if (!to && refused++ < 4) SAY("pointer image before the accelerator");
        if (!to) return kIOReturnUnsupported;
        IOHardwareCursorDescriptor want;
        IOHardwareCursorInfo got;
        bzero(&want, sizeof want);
        bzero(&got, sizeof got);
        bzero(pointer, TVK_POINTER * TVK_POINTER * 4);
        want.majorVersion = kHardwareCursorDescriptorMajorVersion;
        want.minorVersion = kHardwareCursorDescriptorMinorVersion;
        want.width = want.height = TVK_POINTER;
        want.bitDepth = 32;
        want.supportedSpecialEncodings = kTransparentEncodedPixel;
        got.majorVersion = kHardwareCursorInfoMajorVersion;
        got.minorVersion = kHardwareCursorInfoMinorVersion;
        got.hardwareCursorData = reinterpret_cast<UInt8 *>(pointer);
        const bool ok = convertCursorImage(image, &want, &got);
        if (pointerImages++ < 4) SAY("pointer image: %d, %ux%u", ok, unsigned(got.cursorWidth), unsigned(got.cursorHeight));
        to->image(ok ? pointer : nullptr, ok ? got.cursorWidth : 0, ok ? got.cursorHeight : 0);
        return ok ? kIOReturnSuccess : kIOReturnUnsupported;
    }
    IOReturn setCursorState(SInt32 x, SInt32 y, bool visible) override {
        TVKPointerSink *to = __atomic_load_n(&sink, __ATOMIC_ACQUIRE);
        if (!to) return kIOReturnUnsupported;
        to->move(x, y, visible);
        return kIOReturnSuccess;
    }

    bool isConsoleDevice() override { return true; }
    IODeviceMemory *getApertureRange(IOPixelAperture aperture) override {
        return aperture == kIOFBSystemAperture ? IODeviceMemory::withRange(base, TVKS_APERTURE) : nullptr;
    }
    // Only the picture's own memory: userspace can map this range.
    IODeviceMemory *getVRAMRange() override { return IODeviceMemory::withRange(base, TVKS_VRAM); }
    const char *getPixelFormats() override { return IO32BitDirectPixels "\0"; }
    IOItemCount getDisplayModeCount() override { return 1; }
    IOReturn getDisplayModes(IODisplayModeID *modes) override {
        if (!modes) return kIOReturnBadArgument;
        modes[0] = TVKS_MODE;
        return kIOReturnSuccess;
    }
    IOReturn getInformationForDisplayMode(IODisplayModeID mode, IODisplayModeInformation *info) override {
        if (mode != TVKS_MODE || !info) return kIOReturnUnsupportedMode;
        bzero(info, sizeof *info);
        info->nominalWidth = TVKS_W;
        info->nominalHeight = TVKS_H;
        info->refreshRate = refresh();
        info->maxDepthIndex = 0;
        info->flags = kDisplayModeValidFlag | kDisplayModeSafeFlag | kDisplayModeAlwaysShowFlag; // 0xb, as recorded
        return kIOReturnSuccess;
    }
    UInt64 getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex) override { return 0; }
    IOReturn getPixelInformation(IODisplayModeID mode, IOIndex depth, IOPixelAperture aperture,
                                 IOPixelInformation *p) override {
        if (mode != TVKS_MODE || depth != 0 || aperture != kIOFBSystemAperture || !p) return kIOReturnUnsupportedMode;
        bzero(p, sizeof *p);
        p->bytesPerRow = TVKS_ROW;
        p->bitsPerPixel = 32;
        p->pixelType = kIORGBDirectPixels;
        p->componentCount = 3;
        p->bitsPerComponent = 8;
        p->componentMasks[0] = 0x00ff0000;
        p->componentMasks[1] = 0x0000ff00;
        p->componentMasks[2] = 0x000000ff;
        const char format[] = IO32BitDirectPixels;
        bcopy(format, p->pixelFormat, sizeof format);
        p->activeWidth = TVKS_W;
        p->activeHeight = TVKS_H;
        return kIOReturnSuccess;
    }
    IOReturn getCurrentDisplayMode(IODisplayModeID *mode, IOIndex *depth) override {
        if (mode) *mode = TVKS_MODE;
        if (depth) *depth = 0;
        return kIOReturnSuccess;
    }
    IOReturn getStartupDisplayMode(IODisplayModeID *mode, IOIndex *depth) override {
        return getCurrentDisplayMode(mode, depth);
    }
    IOReturn setDisplayMode(IODisplayModeID mode, IOIndex depth) override {
        return mode == TVKS_MODE && depth == 0 ? kIOReturnSuccess : kIOReturnUnsupported;
    }
    IOReturn setStartupDisplayMode(IODisplayModeID, IOIndex) override { return kIOReturnSuccess; }
    IOReturn setApertureEnable(IOPixelAperture, IOOptionBits) override { return kIOReturnSuccess; }
    IOReturn getTimingInfoForDisplayMode(IODisplayModeID mode, IOTimingInformation *info) override {
        if (mode != TVKS_MODE || !info) return kIOReturnUnsupportedMode;
        bzero(info, sizeof *info);
        info->appleTimingID = kIOTimingIDInvalid;
        if (!timed) return kIOReturnSuccess;
        info->flags = kIODetailedTimingValid;
        auto &d = info->detailedInfo.v2;
        d.pixelClock = d.minPixelClock = d.maxPixelClock = timing.clock;
        d.horizontalActive = d.horizontalScaled = timing.hActive;
        d.verticalActive = d.verticalScaled = timing.vActive;
        d.horizontalBlanking = timing.hBlank;
        d.horizontalSyncOffset = timing.hFront;
        d.horizontalSyncPulseWidth = timing.hSync;
        d.verticalBlanking = timing.vBlank;
        d.verticalSyncOffset = timing.vFront;
        d.verticalSyncPulseWidth = timing.vSync;
        d.horizontalSyncConfig = timing.hPositive;
        d.verticalSyncConfig = timing.vPositive;
        d.numLinks = 1;
        return kIOReturnSuccess;
    }
    IOReturn connectFlags(IOIndex, IODisplayModeID mode, IOOptionBits *flags) override {
        if (mode != TVKS_MODE || !flags) return kIOReturnUnsupported;
        *flags = kDisplayModeValidFlag | kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
        return kIOReturnSuccess;
    }
    IOItemCount getConnectionCount() override { return 1; }
    // "This is a built-in LCD panel." Without the answer macOS took its plain display class, whose slider and keys never
    // reach our brightness (seen on the test Mac 2026-12-31; Apple's IOGraphics, AppleBacklightDisplay::probe asks for this).
    IOReturn getAppleSense(IOIndex index, UInt32 *type, UInt32 *primary, UInt32 *extended, UInt32 *display) override {
        if (index || argument("tvkbright") != 1) return IOFramebuffer::getAppleSense(index, type, primary, extended, display);
        if (type) *type = 0;
        if (primary) *primary = 0;
        if (extended) *extended = 0;
        if (display) *display = kPanelTFTConnect;
        return kIOReturnSuccess;
    }
    IOReturn getAttributeForConnection(IOIndex index, IOSelect attribute, uintptr_t *value) override {
        if (index == 0 && value) {
            if (attribute == kConnectionEnable || attribute == kConnectionCheckEnable) {
                *value = 1;
                return kIOReturnSuccess;
            }
            if (attribute == kConnectionFlags) {
                *value = kIOConnectionBuiltIn;
                return kIOReturnSuccess;
            }
            // 8 bits of RGB, as NullMoth's boot screen driver answers (kexts/NMGopFB/gopfb.cpp:324).
            if (attribute == kConnectionColorModesSupported || attribute == kConnectionColorMode) {
                *value = 1;
                return kIOReturnSuccess;
            }
            if (attribute == kConnectionColorDepthsSupported || attribute == kConnectionControllerColorDepth ||
                attribute == kConnectionControllerDepthsSupported) {
                *value = 2;
                return kIOReturnSuccess;
            }
        }
        return IOFramebuffer::getAttributeForConnection(index, attribute, value);
    }
    IOReturn setAttributeForConnection(IOIndex index, IOSelect attribute, uintptr_t value) override {
        if (index == 0 && (attribute == kConnectionPower || attribute == kConnectionColorMode ||
                           attribute == kConnectionControllerColorDepth)) return kIOReturnSuccess;
        return IOFramebuffer::setAttributeForConnection(index, attribute, value);
    }
    // No EDID is offered to macOS (no getDDCBlock): the boot framebuffer offers none, and it would rename the display.
    IOReturn setGammaTable(UInt32 c, UInt32 n, UInt32 w, void *d) override { return takeGamma(c, n, w, d); }
    IOReturn setGammaTable(UInt32 c, UInt32 n, UInt32 w, void *d, bool) override { return takeGamma(c, n, w, d); }
    IOReturn setCLUTWithEntries(IOColorEntry *, UInt32, UInt32, IOOptionBits) override { return kIOReturnSuccess; }
    // The table from colour/follow.c, because macOS does not call setGammaTable under the accelerated desktop. Any
    // program may call this, as any program in the session may already tint the screen through CoreGraphics.
    IOReturn setProperties(OSObject *properties) override {
        OSDictionary *d = OSDynamicCast(OSDictionary, properties);
        OSData *table = d ? OSDynamicCast(OSData, d->getObject("TVKColourValues")) : nullptr;
        if (!table) return IOFramebuffer::setProperties(properties);
        if (!colour) return kIOReturnUnsupported;
        if (table->getLength() != 3 * 256 * sizeof(uint16_t)) return kIOReturnBadArgument;
        return takeGamma(3, 256, 14, table->getBytesNoCopy());
    }

    IOReturn registerForInterruptType(IOSelect type, IOFBInterruptProc proc, OSObject *target, void *ref,
                                      void **interruptRef) override {
        if (type == kIOFBConnectInterruptType && interruptRef) { // a built-in panel never changes: accepted, never fired
            *interruptRef = &connectProc;
            return kIOReturnSuccess;
        }
        if (type != kIOFBVBLInterruptType || !proc || !interruptRef || vblProc) return kIOReturnUnsupported;
        if (!vblTimer) vblTimer = thread_call_allocate(vblFire, this);
        if (!vblTimer) return kIOReturnNoMemory;
        vblTarget = target;
        vblRef = ref;
        __atomic_store_n(&vblEnabled, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&vblProc, proc, __ATOMIC_RELEASE);
        *interruptRef = &vblProc;
        vblIdle.begin(argument("tvkvblidle") == 1);
        vblNext = 0;
        armVbl();
        return kIOReturnSuccess;
    }
    IOReturn unregisterInterrupt(void *ref) override {
        if (ref == &connectProc) return kIOReturnSuccess;
        if (ref != &vblProc) return kIOReturnBadArgument;
        __atomic_store_n(&vblProc, static_cast<IOFBInterruptProc>(nullptr), __ATOMIC_RELEASE);
        vblFlight.cancel(vblTimer); // kept allocated: a running call may still hold it
        vblIdle.end();
        return kIOReturnSuccess;
    }
    IOReturn setInterruptState(void *ref, UInt32 state) override {
        if (ref == &connectProc) return kIOReturnSuccess;
        if (ref != &vblProc) return kIOReturnBadArgument;
        __atomic_store_n(&vblEnabled, state != 0, __ATOMIC_SEQ_CST);
        if (state && vblIdle.mustStart()) armVbl();
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(NVDA, IOFramebuffer)

// ---- Ask: records what a running framebuffer answers, getters only. Off unless tvkscreenask=SECONDS ----
// It waits that long after loading, so WindowServer has opened the framebuffer.
class TVKScreenAsk : public IOService {
    OSDeclareDefaultStructors(TVKScreenAsk)
    thread_call_t later = nullptr;
    TVKFlight flight;
    static void ask(thread_call_param_t p, thread_call_param_t) {
        TVKScreenAsk *s = static_cast<TVKScreenAsk *>(p);
        TVKFlight::Run run(s->flight);
        IOFramebuffer *fb = OSDynamicCast(IOFramebuffer, s->getProvider());
        if (!fb) return;
        const char *n = fb->getName();
        IODisplayModeID mode = 0, modes[16] = {};
        IOIndex depth = 0;
        const unsigned count = fb->getDisplayModeCount();
        IOReturn r = fb->getCurrentDisplayMode(&mode, &depth);
        SAY("ask %s: modes %u current %d depth %d (0x%x) console %d formats %s", n, count, int(mode), int(depth), r,
            int(fb->isConsoleDevice()), fb->getPixelFormats());
        if (count && count <= 16 && fb->getDisplayModes(modes) == kIOReturnSuccess)
            for (unsigned i = 0; i < count; ++i) SAY("ask %s: mode id %d", n, int(modes[i]));
        IODisplayModeInformation info;
        bzero(&info, sizeof info);
        r = fb->getInformationForDisplayMode(mode, &info);
        SAY("ask %s: info 0x%x %ux%u refresh %u maxdepth %d flags 0x%x", n, r, unsigned(info.nominalWidth),
            unsigned(info.nominalHeight), unsigned(info.refreshRate), int(info.maxDepthIndex), unsigned(info.flags));
        IOPixelInformation p2;
        bzero(&p2, sizeof p2);
        r = fb->getPixelInformation(mode, depth, kIOFBSystemAperture, &p2);
        SAY("ask %s: pixels 0x%x %ux%u row %u plane %u bpp %u type %u flags 0x%x masks %x %x %x format %.64s", n, r,
            unsigned(p2.activeWidth), unsigned(p2.activeHeight), unsigned(p2.bytesPerRow), unsigned(p2.bytesPerPlane),
            unsigned(p2.bitsPerPixel), unsigned(p2.pixelType), unsigned(p2.flags), unsigned(p2.componentMasks[0]),
            unsigned(p2.componentMasks[1]), unsigned(p2.componentMasks[2]), p2.pixelFormat);
        IOTimingInformation t;
        bzero(&t, sizeof t);
        r = fb->getTimingInfoForDisplayMode(mode, &t);
        SAY("ask %s: timing 0x%x id 0x%x flags 0x%x clock %llu", n, r, unsigned(t.appleTimingID), unsigned(t.flags),
            (unsigned long long)t.detailedInfo.v2.pixelClock);
        for (int which = 0; which < 2; ++which) {
            IODeviceMemory *m = which ? fb->getVRAMRange() : fb->getApertureRange(kIOFBSystemAperture);
            SAY("ask %s: %s %llx length %llu", n, which ? "vram" : "aperture",
                m ? (unsigned long long)m->getPhysicalAddress() : 0, m ? (unsigned long long)m->getLength() : 0);
            if (m) m->release();
        }
        SAY("ask %s: connections %u", n, unsigned(fb->getConnectionCount()));
        const IOSelect wanted[2] = { kConnectionEnable, kConnectionFlags };
        for (IOSelect a : wanted) {
            uintptr_t value = 0;
            r = fb->getAttributeForConnection(0, a, &value);
            SAY("ask %s: connection attribute 0x%x -> 0x%x value 0x%lx", n, unsigned(a), r, (unsigned long)value);
        }
    }

public:
    bool start(IOService *provider) override {
        const int seconds = argument("tvkscreenask");
        if (argument("tvkoff") == 1 || seconds < 1 || seconds > 3600 || !IOService::start(provider)) return false;
        later = thread_call_allocate(ask, this);
        if (!later) return false;
        SAY("ask %s: in %d s", provider->getName(), seconds);
        uint64_t when;
        clock_interval_to_deadline(uint32_t(seconds), kSecondScale, &when);
        flight.arm(later, when);
        return true;
    }
    // The delayed question reads this object and its provider: it must not run after either is gone.
    void stop(IOService *provider) override {
        if (later && flight.finish(later)) { thread_call_free(later); later = nullptr; }
        IOService::stop(provider);
    }
};
OSDefineMetaClassAndStructors(TVKScreenAsk, IOService)

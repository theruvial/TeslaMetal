// Host-only stand-ins for the few IOKit pieces TVKScreen uses. No kernel headers, no system calls.
#pragma once
#include <stdint.h>
#include <stddef.h>
using UInt32 = uint32_t; using UInt64 = uint64_t; using SInt32 = int32_t; using IOReturn = int;
using IOSelect = uint32_t; using IOIndex = int32_t; using IOOptionBits = uint32_t; using IOItemCount = uint32_t;
using IODisplayModeID = int32_t; using IOPixelAperture = int32_t; using thread_call_param_t = void *;
extern "C" void *memset(void *p, int c, size_t n) { while (n--) ((volatile uint8_t *)p)[n] = c; return p; }
extern "C" void *memcpy(void *p, const void *q, size_t n) {
    while (n--) ((volatile uint8_t *)p)[n] = ((const uint8_t *)q)[n];
    return p;
}
#define bzero(p, n) memset(p, 0, n)
#define bcopy(p, q, n) memcpy(q, p, n)
#define IOLog(...)
enum { kIOReturnSuccess, kIOReturnBadArgument, kIOReturnUnsupported, kIOReturnUnsupportedMode, kIOReturnNoMemory };
enum { kIOPCIConfigVendorID = 0, kIOPCIConfigDeviceID = 2, kIOPCIConfigCommand = 4, kIOPCIConfigBaseAddress0 = 0x10,
       kIOPCIConfigBaseAddress1 = 0x14, kIOPCIConfigBaseAddress3 = 0x1c, gIOServicePlane = 1, kIOMapInhibitCache = 1,
       kIOMapReadOnly = 2, kSecondScale = 1 };
enum { kIOPMPreventSystemSleep = 0x10, kIOPMPowerOn = 2, kIOPMDeviceUsable = 0x8000 };
enum { kIOPowerStateAttribute = 0x70777273, kIOFBSystemAperture = 0, kConnectionEnable = 1, kConnectionCheckEnable,
       kConnectionFlags, kConnectionPower, kIOConnectionBuiltIn = 0x800, kPanelTFTConnect = 2, kIOFBVBLInterruptType = 0x76626c20,
       kConnectionColorModesSupported, kConnectionColorMode, kConnectionColorDepthsSupported, kConnectionControllerColorDepth,
       kConnectionControllerDepthsSupported, kIOFBConnectInterruptType, kIOWindowServerActiveAttribute,
       kIOFBRedGammaScaleAttribute, kIOFBGreenGammaScaleAttribute, kIOFBBlueGammaScaleAttribute };
enum { kIOFBNotifyWillPowerOff = 1, kIOFBNotifyDidPowerOff, kIOFBNotifyWillPowerOn, kIOFBNotifyDidPowerOn,
       kIOFBNotifyWillSleep, kIOFBNotifyDidWake };
enum { kDisplayModeDefaultFlag = 4, kDisplayModeValidFlag = 1, kDisplayModeSafeFlag = 2, kDisplayModeAlwaysShowFlag = 8,
       kIORGBDirectPixels = 16, kIOTimingIDInvalid = 0 };
#define kIODetailedTimingValid 0x80000000u
#define IO32BitDirectPixels "--------RRRRRRRRGGGGGGGGBBBBBBBB"
struct IOPMPowerState { unsigned long v[12]; };

static int argScreen, argOff, argAsk, argSleep, argBright, argVblIdle, argColour, argLid;
static bool PE_parse_boot_argn(const char *k, int *v, unsigned) {
    const int *a = k[3] == 'l' ? &argLid : k[3] == 'b' ? &argBright : k[3] == 'v' ? &argVblIdle : k[3] == 'c' ? &argColour : k[3] == 'o' ? &argOff : k[9] == 'a' ? &argAsk : k[9] == 's' ? &argSleep : &argScreen; // ..., tvkscreensleep
    if (!*a) return false;
    *v = *a;
    return true;
}
static uint64_t mach_absolute_time() { static uint64_t t; return t += 1000; }
static void nanoseconds_to_absolutetime(uint64_t n, uint64_t *a) { *a = n; }
static void clock_interval_to_deadline(uint32_t n, uint32_t, uint64_t *a) { *a = n; }
using thread_call_fn = void (*)(thread_call_param_t, thread_call_param_t);
struct Call { thread_call_fn fn; void *arg; int entered; uint64_t when; bool waiting; };
using thread_call_t = Call *;
static Call calls[8]; static int callCount;
static thread_call_t thread_call_allocate(thread_call_fn f, void *a) { calls[callCount] = {f, a, 0, 0, false}; return &calls[callCount++]; }
// True when the call was still waiting, as in xnu: it only gets the new time.
static bool thread_call_enter_delayed(thread_call_t c, uint64_t when) {
    const bool was = c->waiting; ++c->entered; c->when = when; c->waiting = true; return was;
}
// The timer runs out: the call leaves the queue and runs. Flight.h counts on it, so no check calls fn by itself.
static void fire(thread_call_t c) { c->waiting = false; c->fn(c->arg, nullptr); }
static int cancelled;
// True when the call was still waiting, as in xnu. `flying` is one that has left the queue: a sleep lets it run.
static Call *flying; static int slept;
static bool thread_call_cancel(thread_call_t c) { ++cancelled; const bool was = c->waiting; c->waiting = false; return was; }
static void IOSleep(unsigned) { ++slept; if (Call *c = flying) { flying = nullptr; c->fn(c->arg, nullptr); } } // not fire(): it may be queued again
static void thread_call_free(thread_call_t) {}

alignas(16) static char pool[1 << 20]; static size_t used;
static void *IOMalloc(size_t n) { void *p = pool + used; used += (n + 15) & ~size_t(15); if (used > sizeof pool) __builtin_trap(); return p; }
static void IOFree(void *, size_t n) { used -= (n + 15) & ~size_t(15); }

struct OSObject { void release() const {} };
struct OSSymbol : OSObject { const char *s; OSSymbol(const char *p) : s(p) {}
    static const OSSymbol *withCString(const char *p) { static OSSymbol k[4] = {"", "", "", ""}; static int n; OSSymbol &s = k[n++ & 3]; s.s = p; return &s; }
    void release() const {}
    bool isEqualTo(const char *o) const { const char *a = s; while (*a && *a == *o) ++a, ++o; return *a == *o; } };
struct OSNumber : OSObject { uint32_t v = 0; uint32_t unsigned32BitValue() const { return v; } };
struct OSDictionary : OSObject { uint32_t value = 0, min = 0, max = 0; bool has = false;
    uint32_t linear = 0, linearMax = 0;
    OSObject *values = nullptr; // the one other key a test hands in
    OSObject *getObject(const char *) const { return values; }
    static OSDictionary *withCapacity(unsigned) { static OSDictionary d; d = {}; return &d; }
    static OSDictionary *withDictionary(const OSDictionary *o) { static OSDictionary d; d = *o; return &d; }
    void release() {} };
struct IOLock { int held = 0; };
static IOLock *IOLockAlloc() { static IOLock l; return &l; }
static void IOLockLock(IOLock *l) { if (l->held++) __builtin_trap(); }
static void IOLockUnlock(IOLock *l) { --l->held; }
struct OSData : OSObject { const uint8_t *p = nullptr; unsigned n = 0;
    unsigned getLength() const { return n; } const void *getBytesNoCopy() const { return p; } };
struct OSMetaClass { unsigned size; unsigned getClassSize() const { return size; } };
#define kIODisplayBrightnessKey "brightness"
#define kIODisplayLinearBrightnessKey "linear-brightness"
#define kIODisplayParametersKey "IODisplayParameters"
#define OSDeclareDefaultStructors(T) public: T() = default;
#define OSDefineMetaClassAndStructors(T, B)
#define OSDynamicCast(T, p) static_cast<T *>(p)

struct IOMemoryMap { uintptr_t at; uint64_t len; uintptr_t getVirtualAddress() const { return at; }
    uint64_t getLength() const { return len; } void release() {} };
struct IODeviceMemory { uint64_t phys = 0, len = 0; uint32_t *words = nullptr; IOMemoryMap m = {}; IOOptionBits asked = 0;
    IOMemoryMap *map(IOOptionBits o) { asked = o; m = {uintptr_t(words), len}; return words ? &m : nullptr; }
    uint64_t getPhysicalAddress() const { return phys; } uint64_t getLength() const { return len; } void release() {}
    static IODeviceMemory *withRange(uint64_t phys, uint64_t len); };
static uint32_t instanceWords[0x4000];
static IODeviceMemory ranges[8]; static int rangeCount;
IODeviceMemory *IODeviceMemory::withRange(uint64_t phys, uint64_t len) {
    IODeviceMemory &r = ranges[rangeCount++ % 8];
    r.phys = phys; r.len = len; r.words = phys == 0xaf000000u ? instanceWords : nullptr;
    return &r;
}
struct PE_Video { unsigned long long v_baseAddr; unsigned long v_width, v_height, v_rowBytes, v_depth; };
static PE_Video console;
struct IOPlatformExpert { IOReturn getConsoleInfo(PE_Video *v) { *v = console; return kIOReturnSuccess; } };
static IOPlatformExpert platform;

enum { kIOPMEnableClamshell = 0x80, kIOReturnNotFound = 0x2f0 };
struct IOPMrootDomain { unsigned got, last; IOReturn receivePowerNotification(uint32_t m) { ++got; last = m; return 0; } };
static IOPMrootDomain rootDomain;
struct IOService : OSObject {
    static IOPMrootDomain *getPMRootDomain() { return &rootDomain; }
    struct Prop { const char *key; OSObject *value; } props[12] = {};
    IOService *parent = nullptr, *provider_ = nullptr;
    OSNumber numbers[6]; int numberCount = 0;
    static bool same(const char *a, const char *b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
    OSObject *getProperty(const char *k) const { for (auto &p : props) if (p.key && same(p.key, k)) return p.value; return nullptr; }
    bool setProperty(const char *k, OSObject *v) {
        for (auto &p : props) if (!p.key || same(p.key, k)) { p = {k, v}; return true; }
        return false;
    }
    bool setProperty(const char *k, unsigned long long v, unsigned) { OSNumber &n = numbers[numberCount++]; n.v = uint32_t(v); return setProperty(k, &n); }
    IOService *getParentEntry(int) const { return parent; }
    IOService *getProvider() const { return provider_; }
    const char *getName() const { return "stand-in"; }
    static IOPlatformExpert *getPlatform() { return &platform; }
    virtual IOService *probe(IOService *, SInt32 *) { return this; }
    virtual bool start(IOService *) { return true; }
    virtual void stop(IOService *) {}
    static IOService *matched; // what waitForMatchingService finds, the GPU driver
    static OSDictionary *serviceMatching(const char *) { static OSDictionary d; return &d; }
    static IOService *waitForMatchingService(OSDictionary *, uint64_t) { return matched; }
    int registered = 0, state = -1; const IOPMPowerState *states = nullptr;
    void registerPowerDriver(IOService *, IOPMPowerState *s, unsigned long) { ++registered; states = s; }
    void temporaryPowerClampOn() {}
    void changePowerStateTo(unsigned long s) { state = int(s); }
};
IOService *IOService::matched = nullptr;
struct IODisplay {
    OSDictionary kept; bool set = false;
    OSObject *copyProperty(const char *) { return set ? &kept : nullptr; }
    bool setProperty(const char *, OSObject *o) { kept = *static_cast<OSDictionary *>(o); set = true; return true; }
    static bool addParameter(OSDictionary *d, const OSSymbol *k, int lo, int hi) {
        if (k->s[0] == 'l') d->linearMax = hi; else { d->has = true; d->min = lo; d->max = hi; }
        return true; }
    static bool setParameter(OSDictionary *d, const OSSymbol *k, int v) { (k->s[0] == 'l' ? d->linear : d->value) = v; return true; }
};
struct IODisplayParameterHandler : IOService {
    static void *operator new(size_t n) { return IOMalloc(n); }
    bool init() { return true; }
    bool attach(IOService *) { return true; }
    void detach(IOService *) {}
    void release() {}
    virtual bool setDisplay(IODisplay *) = 0;
    virtual bool doIntegerSet(OSDictionary *, const OSSymbol *, UInt32) = 0;
    virtual bool doDataSet(const OSSymbol *, OSData *) = 0;
    virtual bool doUpdate() = 0;
};
struct IOPCIDevice : IOService {
    uint16_t config[32] = {}; IODeviceMemory *bars[3] = {};
    uint16_t configRead16(int at) const { return config[at / 2]; }
    IODeviceMemory *getDeviceMemoryWithRegister(int at) const { return bars[at == 0x10 ? 0 : at == 0x14 ? 1 : 2]; }
};

struct IODisplayModeInformation { UInt32 nominalWidth, nominalHeight, refreshRate; IOIndex maxDepthIndex; UInt32 flags; };
struct IOPixelInformation { UInt32 bytesPerRow, bytesPerPlane, bitsPerPixel, pixelType, componentCount, bitsPerComponent,
    componentMasks[16]; char pixelFormat[64]; UInt32 flags, activeWidth, activeHeight; };
struct IODetailedTimingInformationV2 { uint64_t pixelClock, minPixelClock, maxPixelClock; uint32_t horizontalScaled,
    verticalScaled, horizontalActive, horizontalBlanking, horizontalSyncOffset, horizontalSyncPulseWidth, verticalActive,
    verticalBlanking, verticalSyncOffset, verticalSyncPulseWidth, horizontalSyncConfig, verticalSyncConfig, numLinks; };
struct IOTimingInformation { uint32_t appleTimingID, flags; struct { IODetailedTimingInformationV2 v2; } detailedInfo; };
struct IOColorEntry {};
using UInt8 = uint8_t; using UInt16 = uint16_t;
enum { kIOHardwareCursorAttribute = 0x63727372, kHardwareCursorDescriptorMajorVersion = 1, kHardwareCursorDescriptorMinorVersion = 0,
       kHardwareCursorInfoMajorVersion = 1, kHardwareCursorInfoMinorVersion = 0, kTransparentEncodedPixel = 1 };
struct IOHardwareCursorDescriptor { UInt16 majorVersion, minorVersion; UInt32 height, width, bitDepth, maskBitDepth, numColors;
    UInt32 *colorEncodings; UInt32 flags, supportedSpecialEncodings, specialEncodings[16]; };
struct IOHardwareCursorInfo { UInt16 majorVersion, minorVersion; UInt32 cursorHeight, cursorWidth; IOColorEntry *colorMap;
    UInt8 *hardwareCursorData; UInt32 cursorHotSpotX, cursorHotSpotY; };
using IOFBInterruptProc = void (*)(OSObject *, void *);

struct IOFramebuffer : IOService {
    static inline bool startFails = false;
    int events[8] = {}; int eventCount = 0, superAttributes = 0;
    bool start(IOService *) override { return !startFails; }
    virtual IOReturn setProperties(OSObject *) { return kIOReturnUnsupported; }
    void handleEvent(int e, void * = nullptr) { if (eventCount < 8) events[eventCount++] = e; }
    // The image is the picture itself: width, height, then one word per point. A width of 0 can't be converted.
    static bool convertCursorImage(void *image, IOHardwareCursorDescriptor *want, IOHardwareCursorInfo *got) {
        const UInt32 *p = static_cast<UInt32 *>(image);
        if (!p[0] || p[0] > want->width || p[1] > want->height || want->bitDepth != 32) return false;
        got->cursorWidth = p[0]; got->cursorHeight = p[1];
        for (UInt32 i = 0; i < p[0] * p[1]; ++i) reinterpret_cast<UInt32 *>(got->hardwareCursorData)[i] = p[2 + i];
        return true;
    }
    virtual IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) { return kIOReturnUnsupported; }
    virtual IOReturn setCursorImage(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setCursorState(SInt32, SInt32, bool) { return kIOReturnUnsupported; }
    virtual IOReturn enableController() { return 0; }
    virtual bool isConsoleDevice() { return false; }
    virtual IODeviceMemory *getApertureRange(IOPixelAperture) = 0;
    virtual IODeviceMemory *getVRAMRange() { return nullptr; }
    virtual const char *getPixelFormats() = 0;
    virtual IOItemCount getDisplayModeCount() = 0;
    virtual IOReturn getDisplayModes(IODisplayModeID *) = 0;
    virtual IOReturn getInformationForDisplayMode(IODisplayModeID, IODisplayModeInformation *) = 0;
    virtual UInt64 getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex) = 0;
    virtual IOReturn getPixelInformation(IODisplayModeID, IOIndex, IOPixelAperture, IOPixelInformation *) = 0;
    virtual IOReturn getCurrentDisplayMode(IODisplayModeID *, IOIndex *) = 0;
    virtual IOReturn getStartupDisplayMode(IODisplayModeID *, IOIndex *) { return kIOReturnUnsupported; }
    virtual IOReturn setDisplayMode(IODisplayModeID, IOIndex) { return kIOReturnUnsupported; }
    virtual IOReturn setStartupDisplayMode(IODisplayModeID, IOIndex) { return kIOReturnUnsupported; }
    virtual IOReturn setApertureEnable(IOPixelAperture, IOOptionBits) { return kIOReturnUnsupported; }
    virtual IOReturn getTimingInfoForDisplayMode(IODisplayModeID, IOTimingInformation *) { return kIOReturnUnsupported; }
    virtual IOReturn connectFlags(IOIndex, IODisplayModeID, IOOptionBits *) { return kIOReturnUnsupported; }
    virtual IOItemCount getConnectionCount() { return 0; }
    virtual IOReturn getAttributeForConnection(IOIndex, IOSelect, uintptr_t *) { return kIOReturnUnsupported; }
    virtual IOReturn getAppleSense(IOIndex, UInt32 *, UInt32 *, UInt32 *, UInt32 *) { return kIOReturnUnsupported; }
    virtual IOReturn setAttributeForConnection(IOIndex, IOSelect, uintptr_t) { return kIOReturnUnsupported; }
    virtual IOReturn getAttribute(IOSelect, uintptr_t *) { return kIOReturnUnsupported; }
    virtual IOReturn setAttribute(IOSelect, uintptr_t) { ++superAttributes; return kIOReturnUnsupported; }
    virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *) { return kIOReturnUnsupported; }
    virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *, bool) { return kIOReturnUnsupported; }
    virtual IOReturn setCLUTWithEntries(IOColorEntry *, UInt32, UInt32, IOOptionBits) { return kIOReturnUnsupported; }
    virtual IOReturn registerForInterruptType(IOSelect, IOFBInterruptProc, OSObject *, void *, void **) { return kIOReturnUnsupported; }
    virtual IOReturn unregisterInterrupt(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setInterruptState(void *, UInt32) { return kIOReturnUnsupported; }
};
static OSMetaClass framebufferClass = { sizeof(IOFramebuffer) };
#define OSTypeID(T) (&framebufferClass)

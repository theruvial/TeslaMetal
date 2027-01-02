// SPDX-License-Identifier: GPL-3.0-only
// Finished pictures without a trip through normal memory (2026-12-30, tvkflip=1): TVKGPU lets the chip copy the
// picture into one of three places, the pointer is laid over it there, and the display engine switches to that place
// between two refreshes. Included after pointerView(). Locks: panelLock, then flipLock; frames.lock is never held here.
// The transaction handling and the retry rules are from 2026-12-30.
#include "TVKPresent.h"
#include "Places.h"
#ifndef TVK_FRAME_TEST // tests/frames/mock.cpp has a screen of its own
#include <IOKit/pci/IOPCIDevice.h>
#include "Flip.h"
#endif
int tvkPresentMode;
static IOService *presentDevice;
static const OSSymbol *presentName;
static bool disabled;
static bool away;       // under panelLock: the newest picture lies in a place, not in the firmware's picture
static int newest = -1; // under panelLock
static IOLock *flipLock;
static thread_call_t flipCall;
static TVKFlip screenSwitch;
static IOMemoryMap *places[TVK_PRESENT_SLOTS];
enum { FirmwarePicture = -1, Nothing = -2 };
static int showing = FirmwarePicture, queued = Nothing, left = Nothing; // under flipLock
static uint64_t leftAt;
static struct { unsigned shown, replaced, late, returns; } switches;

static uint8_t *placeBase(int p) { return reinterpret_cast<uint8_t *>(places[p]->getVirtualAddress()); }

enum { HomeTries = 6 };      // three seconds in all; a screen that is still deaf then needs the restart
static unsigned homeTries;   // under flipLock
static void flipWork(thread_call_param_t, thread_call_param_t) {
    static unsigned tries;
    IOLockLock(flipLock);
    if (queued == Nothing) { IOLockUnlock(flipLock); return; }
    if (screenSwitch.busy()) { // the chip driver is bringing the screen back; the newest picture stays queued
        IOLockUnlock(flipLock);
        uint64_t when;
        clock_interval_to_deadline(50000, kMicrosecondScale, &when);
        thread_call_enter_delayed(flipCall, when);
        return;
    }
    const auto line = [] { return screenSwitch.rd(0x616340) & 0xffff; };
    unsigned wait = tvkUntilBlank(line());
    if (wait > 900 && tries < 4) { // sleep most of the way
        ++tries;
        IOLockUnlock(flipLock);
        uint64_t when;
        clock_interval_to_deadline(wait - 600, kMicrosecondScale, &when);
        thread_call_enter_delayed(flipCall, when);
        return;
    }
    if (wait > 900) ++switches.late;
    else for (unsigned i = 0; wait && i < 60; ++i) { IODelay(20); wait = tvkUntilBlank(line()); }
    tries = 0;
    const int to = queued;
    queued = Nothing;
    const uint32_t at = to < 0 ? 0x10000 : TVK_PRESENT_BASE + to * TVK_PRESENT_BYTES;
    if (screenSwitch.quick(at)) {
        if (to != showing) { left = showing; clock_get_uptime(&leftAt); }
        showing = to;
        ++switches.shown;
        homeTries = 0;
    }
    else {
        __atomic_store_n(&disabled, true, __ATOMIC_RELEASE);
        IOLog("TVKAccel switch: the screen did not take picture %d. No more switches until a restart\n", to);
        screenSwitch.state("failed");
        // The way back to the firmware's picture is the one switch that must still happen: every later frame is
        // painted there, and nothing else asks again. Without this a failed return left the old picture on the
        // screen until a restart (review 2027-01-01). A few tries, half a second apart, unless something newer waits.
        if (to == FirmwarePicture && queued == Nothing && homeTries < HomeTries) {
            ++homeTries;
            queued = to;
            uint64_t when;
            clock_interval_to_deadline(500000, kMicrosecondScale, &when);
            thread_call_enter_delayed(flipCall, when);
        }
    }
    IOLockUnlock(flipLock);
}
static void switchTo(int place) {
    IOLockLock(flipLock);
    if (queued != Nothing) ++switches.replaced;
    queued = place;
    IOLockUnlock(flipLock);
    thread_call_enter(flipCall);
}

// Once, on the root command that turns the desktop on, outside the family's calls.
void tvkPresentConnect(IOService *card) {
    auto pci = OSDynamicCast(IOPCIDevice, card);
    if (!tvkPresentMode || !pointerReady || presentDevice || disabled || !pci) return;
    if (!flipLock) flipLock = IOLockAlloc();
    if (!flipCall) flipCall = thread_call_allocate(flipWork, nullptr);
    bool ok = flipLock && flipCall && screenSwitch.open(pci);
    // The places below are written for layout 0x8003. After a start with the lid closed the screen reads 0x8000.
    const uint32_t layout = ok ? screenSwitch.rd(0x610b24) : 0x8003;
    if (layout != 0x8003) {
        IOLog("TVKAccel switch: off for this start, the screen reads pictures as %x\n", layout);
        return;
    }
    for (unsigned p = 0; ok && p < TVK_PRESENT_SLOTS; ++p) {
        if (!places[p]) places[p] = TVKFlip::stolen(TVK_PRESENT_BASE + p * TVK_PRESENT_BYTES, TVK_PRESENT_BYTES, true, kIOMapWriteCombineCache);
        ok = places[p] != nullptr;
    }
    OSDictionary *wanted = ok ? IOService::serviceMatching("TVKGPU") : nullptr;
    OSIterator *found = wanted ? IOService::getMatchingServices(wanted) : nullptr;
    if (wanted) wanted->release();
    while (auto object = found ? found->getNextObject() : nullptr) {
        auto device = OSDynamicCast(IOService, object);
        if (!device || device->getProvider() != card) continue;
        const OSSymbol *name = OSSymbol::withCString("TVKPresentV1");
        if (!name) break;
        device->retain();
        IOLockLock(panelLock);
        presentName = name;
        presentDevice = device;
        IOLockUnlock(panelLock);
        break;
    }
    if (found) found->release();
    IOLog("TVKAccel switch: %s\n", presentDevice ? "ready" : "not available, the processor copies");
}

// Lays the pointer over the newest place. under keeps what it covers. One write per pixel, so it never blinks.
static void placePointer(bool fresh) { // panelLock held
    static uint32_t under[TVK_POINTER * TVK_POINTER], clean[TVK_POINTER * TVK_POINTER], line[2 * TVK_POINTER];
    const auto base = placeBase(newest);
    const auto pixel = [base](int x, int y) { return reinterpret_cast<volatile uint32_t *>(base + tvkPlaceAt(x, y)); };
    IOLockLock(imageLock);
    const TVKPointerView v = pointerView();
    const TVKPart now = tvkPointerRect(v, TVK_W, TVK_H), old = fresh ? TVKPart{ 0, 0, 0, 0 } : pointerDrawn;
    if (!fresh && now.same(old) && pointerSeen == pointerImages) { IOLockUnlock(imageLock); return; }
    const auto was = [&](int x, int y) -> uint32_t {
        if (x >= old.l && x < old.r && y >= old.t && y < old.b) return under[(y - old.t) * TVK_POINTER + x - old.l];
        return *pixel(x, y);
    };
    for (int y = now.t; y < now.b; ++y) for (int x = now.l; x < now.r; ++x) clean[(y - now.t) * TVK_POINTER + x - now.l] = was(x, y);
    const auto paint = [&](const TVKPart &r) {
        for (int y = r.t; y < r.b; ++y) {
            for (int x = r.l; x < r.r; ++x)
                line[x - r.l] = x >= now.l && x < now.r && y >= now.t && y < now.b ? clean[(y - now.t) * TVK_POINTER + x - now.l] : was(x, y);
            tvkPointerRow(line, y, r.l, r.r, v);
            for (int x = r.l; x < r.r; ++x) *pixel(x, y) = line[x - r.l];
        }
    };
    if (now.meets(old)) paint(tvkUnion(now, old));
    else { paint(now); paint(old); }
    __builtin_memcpy(under, clean, sizeof under);
    pointerDrawn = now;
    pointerSeen = pointerImages;
    IOLockUnlock(imageLock);
    __sync_synchronize();
}

static IOReturn askPresent(unsigned action, IOSurface *s = nullptr, unsigned slot = 0) { // panelLock held
    TVKPresent q = {};
    q.size = sizeof q;
    q.action = action;
    q.slot = slot;
    if (s) {
        q.surface = s->getSurfaceID();
        q.identity = s->getMemoryDescriptor();
        q.stride = unsigned(s->getBytesPerRow());
    }
    return presentDevice->callPlatformFunction(presentName, false, &q, nullptr, nullptr, nullptr);
}

// The processor's path writes the firmware's picture next. It paints all of it, then calls screenHome.
static void screenHome() { // panelLock held
    if (!away) return;
    away = false;
    ++switches.returns;
    switchTo(FirmwarePicture);
}
// Nobody is going to paint all of the firmware's picture: give it what is on the screen.
static void copyHome() { // panelLock held
    if (!away) return;
    auto to = TVKFlip::stolen(0x10000, TVK_PRESENT_BYTES, true, kIOMapWriteCombineCache);
    if (to) {
        const auto a = reinterpret_cast<const volatile uint64_t *>(placeBase(newest));
        const auto b = reinterpret_cast<volatile uint64_t *>(to->getVirtualAddress());
        for (unsigned i = 0; i < TVK_PRESENT_BYTES / 8; ++i) b[i] = a[i];
        __sync_synchronize();
        to->release();
    }
    shownValid = false;
    screenHome();
}

static IOReturn drainPresent() {
    if (!tvkPresentMode || !pointerReady) return kIOReturnSuccess;
    for (unsigned i = 0; ; ++i) {
        IOLockLock(panelLock);
        const IOReturn rc = presentDevice ? askPresent(TVK_PRESENT_CLOSE) : kIOReturnSuccess;
        if (rc != kIOReturnBusy || i >= 100) copyHome();
        IOLockUnlock(panelLock);
        if (rc != kIOReturnBusy || i >= 100) return rc;
        IOSleep(1);
    }
}
static bool laterIdle(); // a copy that has begun must not switch the screen again after this
IOReturn tvkPresentOff() { laterIdle(); return drainPresent(); }
IOReturn tvkPresentStop() { // root's "noshow": until the next restart
    __atomic_store_n(&disabled, true, __ATOMIC_RELEASE);
    laterIdle();
    return drainPresent();
}

// Unsupported lets the processor copy this one picture. While the chip still draws it, panelLock is dropped between
// tries. An error never allows reading memory that is not up to date.
static IOReturn tryPresent(IOSurface *s, bool allow) {
    if (!tvkPresentMode || !pointerReady) return kIOReturnUnsupported;
    for (unsigned i = 0; ; ++i) {
        IOLockLock(panelLock);
        if (!presentDevice) { IOLockUnlock(panelLock); return kIOReturnUnsupported; }
        const bool show = allow && !__atomic_load_n(&disabled, __ATOMIC_ACQUIRE) && i < 100;
        IOLockLock(flipLock);
        uint64_t now, was;
        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &now);
        absolutetime_to_nanoseconds(leftAt, &was);
        const int place = tvkFreePlace(showing, queued, now - was < TVK_LEFT_NS ? left : Nothing);
        IOLockUnlock(flipLock);
        auto rc = askPresent(show ? TVK_PRESENT_SHOW : TVK_PRESENT_CPU, s, place);
        if (rc == kIOReturnSuccess && show) {
            newest = place;
            away = true;
            shownValid = false;
            placePointer(true);
            switchTo(place);
        } else if ((show && rc == kIOReturnUnsupported) || (!show && rc == kIOReturnSuccess)) rc = kIOReturnUnsupported;
        else if (rc == kIOReturnUnsupported) rc = kIOReturnIOError;
        IOLockUnlock(panelLock);
        if (rc != kIOReturnBusy || i >= 150) return rc;
        IOSleep(1);
    }
}
static bool tvkPresentReady() {
    if (!tvkPresentMode || !pointerReady || __atomic_load_n(&disabled, __ATOMIC_ACQUIRE)) return false;
    IOLockLock(panelLock);
    const bool ready = presentDevice != nullptr;
    IOLockUnlock(panelLock);
    return ready;
}
static void switchCount() {
    if (tvkPresentMode && switches.shown)
        IOLog("TVKAccel switch: %u pictures shown, %u replaced before the refresh, %u outside the pause, %u returns\n",
              switches.shown, switches.replaced, switches.late, switches.returns);
}

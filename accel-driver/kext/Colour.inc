// SPDX-License-Identifier: GPL-3.0-only
// The colour table (2026-12-31): TVKScreen turns macOS's gamma table into the chip's (Colour.h) and hands it here, because
// the methods go through the same register pair as the picture switches and need their lock. Included after Panel.inc.
// Needs tvkflip=1 (screenSwitch open) and a TVKGPU that lets the table be on (its display.h), or nothing is written.
#ifdef TVK_FRAME_TEST // tests/frames has a screen of its own; tests/colour_kext.cpp runs this file
template<class T> static void colourConnect(T *, bool) {}
#else
#include "Colour.h"
static IOLock *colourLock;
static thread_call_t colourCall;
static uint16_t colourTable[TVK_LUT_WORDS]; // under colourLock
static bool colourOn, colourAllowed;        // under colourLock; allowed is set once, before the sink is handed over

static void colourWork(thread_call_param_t, thread_call_param_t) {
    static unsigned place, told;
    static bool failed, touched; // nothing is written until there is a table to show
    if (failed || !screenSwitch.bar) return;
    if (screenSwitch.busy()) { // as in flipWork: later, with the newest table
        uint64_t when;
        clock_interval_to_deadline(100000, kMicrosecondScale, &when);
        thread_call_enter_delayed(colourCall, when);
        return;
    }
    IOLockLock(colourLock); // held until the screen has the table, so two runs never share a place
    bool on = colourOn && colourAllowed;
    if (!on && !touched) { IOLockUnlock(colourLock); return; }
    IOMemoryMap *map = nullptr;
    if (on) {
        place ^= 1;
        map = TVKFlip::stolen(TVK_LUT_PLACE + place * TVK_LUT_STEP, TVK_LUT_STEP, true, kIOMapWriteCombineCache);
        if (!map) on = false;
        else {
            auto to = reinterpret_cast<volatile uint16_t *>(map->getVirtualAddress());
            for (unsigned i = 0; i < TVK_LUT_WORDS; ++i) to[i] = colourTable[i];
            __sync_synchronize();
        }
    }
    touched = true;
    IOLockLock(flipLock);
    const uint32_t old = screenSwitch.rd(TVKFlip::Control);
    const bool ok = TVKColourHead::show(screenSwitch, on ? TVK_LUT_PLACE + place * TVK_LUT_STEP : 0, [] { screenSwitch.attend(); IODelay(25); });
    screenSwitch.park(old);
    if (!ok) screenSwitch.state("colour failed");
    IOLockUnlock(flipLock);
    IOLockUnlock(colourLock);
    if (map) map->release();
    if (!ok) failed = true; // no more colour methods until a restart
    if (!ok || told++ < 8) IOLog("TVKAccel colour: table %s, %s\n", on ? "on" : "off", ok ? "taken" : "NOT taken, left alone until a restart");
}
static void colourSet(const uint16_t *table) { // any thread; nullptr is no table
    IOLockLock(colourLock);
    colourOn = table != nullptr;
    if (table) __builtin_memcpy(colourTable, table, sizeof colourTable);
    IOLockUnlock(colourLock);
    thread_call_enter(colourCall);
}
// The chip driver refuses the chip over a display state it does not know, so it has to say that it knows this one.
static bool chipDriverAllowsColour() {
    OSDictionary *wanted = IOService::serviceMatching("TVKGPU");
    OSIterator *found = wanted ? IOService::getMatchingServices(wanted) : nullptr;
    if (wanted) wanted->release();
    auto object = found ? found->getNextObject() : nullptr;
    auto device = OSDynamicCast(IOService, object);
    const bool yes = device && device->getProperty("TVKColourTable") == kOSBooleanTrue;
    if (found) found->release();
    return yes;
}
static void colourConnect(IOFramebuffer *screen, bool on) {
    if (!screen) return;
    if (!colourLock) colourLock = IOLockAlloc();
    if (!colourCall) colourCall = thread_call_allocate(colourWork, nullptr);
    const OSSymbol *name = OSSymbol::withCString("TVKColourSink");
    if (!name || !colourLock || !colourCall) { if (name) name->release(); return; }
    // screenSwitch open means flipLock exists (tvkPresentConnect).
    const bool can = on && screenSwitch.bar && chipDriverAllowsColour();
    IOLockLock(colourLock);
    colourAllowed = can;
    IOLockUnlock(colourLock);
    const IOReturn r = screen->callPlatformFunction(name, false, can ? reinterpret_cast<void *>(&colourSet) : nullptr, nullptr, nullptr, nullptr);
    name->release();
    if (!can && screenSwitch.bar) thread_call_enter(colourCall); // back to no table
    IOLog("TVKAccel colour: follows macOS %d (0x%x)\n", can, r);
}
#endif

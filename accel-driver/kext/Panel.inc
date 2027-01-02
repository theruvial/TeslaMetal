// SPDX-License-Identifier: GPL-3.0-only
// The display sleeps and wakes (2026-12-31): TVKScreen passes macOS's order here, because this kext has the chip's registers.
// Off: the light first, then a black picture, so nothing stays on the glass. On: only the light; macOS draws a new picture
// itself when the display wakes. The work runs on its own thread, so macOS's power code never waits for our locks.
#include "Panel.h"
static TVKPanelLight panelLight;
static thread_call_t panelCall;
static int panelWanted = 1;
static int32_t panelSlider = -1; // a brightness not yet written
static int panelBack; // the chip was restored since panelWork last ran: its light has to be set again, whatever it was
static IONotifier *panelRestored; // the GPU driver says that it put the chip's registers back
static int panelListening, panelStopped; // one thread registers, and none after stop (review 2027-01-02)

// The GPU driver restores the registers of a cold chip from what it saved with the display off. It may do that after
// macOS already asked for light, so macOS's latest order is applied again (review 2027-01-02). The number matches
// TVKGPU.cpp. No lock here: the sender holds its own.
#define TVK_MESSAGE_CHIP_RESTORED iokit_vendor_specific_msg(1)
static IOReturn chipRestored(void *, void *, UInt32 message, IOService *, void *, vm_size_t) {
    if (message != TVK_MESSAGE_CHIP_RESTORED || !panelCall) return kIOReturnSuccess;
    __atomic_store_n(&panelBack, 1, __ATOMIC_RELEASE);
    thread_call_enter(panelCall);
    return kIOReturnSuccess;
}
// Once, from the panel's own thread: the GPU driver can start after this one, and it is there by the first display sleep.
static void panelListen() {
    if (__atomic_load_n(&panelStopped, __ATOMIC_SEQ_CST) || __atomic_exchange_n(&panelListening, 1, __ATOMIC_SEQ_CST)) return;
    auto match = IOService::serviceMatching("TVKGPU");
    auto services = match ? IOService::getMatchingServices(match) : nullptr;
    if (match) match->release();
    IONotifier *note = nullptr;
    if (auto gpu = services ? OSDynamicCast(IOService, services->getNextObject()) : nullptr)
        note = gpu->registerInterest(gIOGeneralInterest, chipRestored, nullptr, nullptr);
    if (services) services->release();
    if (!note) { __atomic_store_n(&panelListening, 0, __ATOMIC_SEQ_CST); return; } // not there yet: try again later
    __atomic_store_n(&panelRestored, note, __ATOMIC_SEQ_CST);
    // Stopped while this registered: whoever takes the pointer removes it.
    if (__atomic_load_n(&panelStopped, __ATOMIC_SEQ_CST))
        if (auto mine = __atomic_exchange_n(&panelRestored, nullptr, __ATOMIC_SEQ_CST)) mine->remove();
}
void tvkPanelForget() {
    __atomic_store_n(&panelStopped, 1, __ATOMIC_SEQ_CST);
    if (auto note = __atomic_exchange_n(&panelRestored, nullptr, __ATOMIC_SEQ_CST)) note->remove();
}

static bool blackPicture() {
    if (!tvkPresentReady()) return false;
    laterIdle(); // a copy that has begun would put its picture back
    IOLockLock(panelLock);
    IOLockLock(flipLock);
    const int place = tvkFreePlace(showing, queued, left);
    IOLockUnlock(flipLock);
    __builtin_memset(placeBase(place), 0, TVK_PRESENT_BYTES);
    __sync_synchronize();
    newest = place;
    away = true;
    shownValid = false;
    pointerDrawn = TVKPart{ 0, 0, 0, 0 };
    switchTo(place);
    IOLockUnlock(panelLock);
    return true;
}
static void panelWork(thread_call_param_t, thread_call_param_t) {
    if (!screenSwitch.bar) return;
    const bool back = __atomic_exchange_n(&panelBack, 0, __ATOMIC_ACQ_REL);
    const bool on = __atomic_load_n(&panelWanted, __ATOMIC_ACQUIRE);
    panelListen();
    const int32_t slider = __atomic_exchange_n(&panelSlider, -1, __ATOMIC_ACQ_REL);
    const auto show = [](const char *when) {
        for (uint32_t i = 0, a = 0; i < TVKPanelLight::Outputs; ++i, a += TVKPanelLight::Step)
            if (screenSwitch.rd(TVKPanelLight::Scale + a) | screenSwitch.rd(TVKPanelLight::Level + a))
                IOLog("TVKAccel panel %s: output %u light %x of %x power %x\n", when, i, screenSwitch.rd(TVKPanelLight::Level + a),
                      screenSwitch.rd(TVKPanelLight::Scale + a), screenSwitch.rd(0x61c004 + a));
    };
    static bool told;
    if (!told) show("before");
    told = true;
    // A brightness alone: no lights to switch, no black picture, no log line per key press.
    static bool done = true;
    // The first few after each switch of the display, to see what macOS sends after a wake (2027-01-02).
    static unsigned say = 0;
    if (slider >= 0) {
        const bool took = panelLight.set(screenSwitch, uint32_t(slider));
        if (say && say--) IOLog("TVKAccel panel brightness: %d%s\n", int(slider), took ? "" : ", the chip has no light yet");
    }
    // Not after a restore: in a dark wake that would skip the switch-off and leave the light on (review 2027-01-02).
    if (slider >= 0 && on == done && !back) return;
    if (on != done) say = 4;
    done = on;
    const unsigned n = on ? panelLight.on(screenSwitch) : panelLight.off(screenSwitch);
    const bool black = !on && blackPicture();
    IOLog("TVKAccel panel: %s, %u lights changed%s\n", on ? "on" : "off", n, black ? ", black picture" : "");
    show(on ? "on" : "off");
    if (on != bool(__atomic_load_n(&panelWanted, __ATOMIC_ACQUIRE))) thread_call_enter(panelCall); // changed meanwhile
}
void tvkPanelBrightness(uint32_t slider) {
    __atomic_store_n(&panelSlider, int32_t(slider > TVKSliderMax ? TVKSliderMax : slider), __ATOMIC_RELEASE);
    if (panelCall) thread_call_enter(panelCall);
}
void tvkPanelPower(bool on) {
    __atomic_store_n(&panelWanted, on, __ATOMIC_RELEASE);
    if (panelCall) thread_call_enter(panelCall);
}

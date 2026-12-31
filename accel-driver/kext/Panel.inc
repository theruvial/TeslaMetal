// SPDX-License-Identifier: GPL-3.0-only
// The display sleeps and wakes (2026-12-31): TVKScreen passes macOS's order here, because this kext has the chip's registers.
// Off: the light first, then a black picture, so nothing stays on the glass. On: only the light; macOS draws a new picture
// itself when the display wakes. The work runs on its own thread, so macOS's power code never waits for our locks.
#include "Panel.h"
static TVKPanelLight panelLight;
static thread_call_t panelCall;
static int panelWanted = 1;
static int32_t panelSlider = -1; // a brightness not yet written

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
    const bool on = __atomic_load_n(&panelWanted, __ATOMIC_ACQUIRE);
    if (!screenSwitch.bar) return;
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
    if (slider >= 0) panelLight.set(screenSwitch, uint32_t(slider));
    if (slider >= 0 && on == done) return;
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

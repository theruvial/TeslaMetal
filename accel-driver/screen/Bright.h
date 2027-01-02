// Offers macOS the panel's brightness. Why (2026-12-31): macOS never asks a framebuffer for it. IODisplay looks for
// IODisplayParameterHandler objects below the framebuffer (Apple's IOGraphics, IODisplay::searchParameterHandlers) and
// asks each to set the "brightness" entry of its IODisplayParameters. This is one, attached to our screen driver.
// It also offers "linear-brightness" (2026-12-31): with only "brightness", moving the test Mac's slider never reached us. A real
// Mac's display has both (Apple's IOGraphicsTypes.h names them) and NullMoth, an open NVIDIA driver, offers both for its
// slider and keys (nullmoth/nvidia-macos-driver pull 94). That macOS writes the linear one is inferred, not yet seen.
// The pattern of doUpdate follows IOFramebufferParameterHandler::displayModeChange. Off unless tvkbright=1.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifndef TVK_HOST
#include <IOKit/graphics/IODisplay.h>
#endif
#include "../kext/Light.h"

enum : uint32_t { TVKLinearMax = 1024 }; // fine steps at the dim end

class TVKBrightness : public IODisplayParameterHandler {
    OSDeclareDefaultStructors(TVKBrightness)
    IODisplay *display = nullptr;
    void (*apply)(uint32_t) = nullptr; // the accelerator's: it has the chip's registers
    uint32_t slider = TVKSliderMax;
    uint32_t person = TVKSliderMax; // the last one above 1: macOS sends 1 and 0 when it switches the display off
    bool chosen = false; // macOS set one, so a later accelerator gets it
    unsigned told = 0;

    // "linear-brightness" is the light itself, 0..TVKLinearMax; "brightness" is our slider, whose duty is its square.
    static uint32_t linearOf(uint32_t s) { return (s * s * TVKLinearMax + TVKSliderMax * TVKSliderMax / 2) / (TVKSliderMax * TVKSliderMax); }
    static uint32_t sliderOf(uint32_t l) { return l >= TVKLinearMax ? uint32_t(TVKSliderMax) : tvkSlider(l, TVKLinearMax); }
    // Writes one entry's number in place, so both say the same: macOS restores "brightness" after a sleep.
    void follow(const char *name, uint32_t value) {
        if (!display) return;
        const OSSymbol *key = OSSymbol::withCString(name);
        OSObject *now = display->copyProperty(kIODisplayParametersKey);
        OSDictionary *all = OSDynamicCast(OSDictionary, now);
        if (key && all) IODisplay::setParameter(all, key, value);
        if (now) now->release();
        if (key) key->release();
    }

public:
    void shows(uint32_t now) { slider = now; if (now > 1) person = now; }
    void write(void (*to)(uint32_t)) {
        __atomic_store_n(&apply, to, __ATOMIC_RELEASE);
        if (to && chosen) to(slider);
    }
    bool setDisplay(IODisplay *d) override {
        display = d; // not retained: IODisplay calls with nullptr before it goes
        return true;
    }
    bool doIntegerSet(OSDictionary *, const OSSymbol *name, UInt32 value) override {
        const bool linear = name && name->isEqualTo(kIODisplayLinearBrightnessKey);
        if (!linear && !(name && name->isEqualTo(kIODisplayBrightnessKey))) return false;
        if (linear) {
            slider = sliderOf(value);
            if (slider > 1) follow(kIODisplayBrightnessKey, slider);
        } else {
            slider = value > TVKSliderMax ? uint32_t(TVKSliderMax) : value;
            if (slider > 1) follow(kIODisplayLinearBrightnessKey, linearOf(slider)); // 1 and 0 are macOS switching the panel off
        }
        if (slider > 1) person = slider;
        chosen = true;
        if (told++ < 8) IOLog("TVKScreen: brightness set: %s %u\n", linear ? "linear" : "slider", unsigned(value));
        void (*to)(uint32_t) = __atomic_load_n(&apply, __ATOMIC_ACQUIRE);
        if (to) to(slider);
        return true;
    }
    bool doDataSet(const OSSymbol *, OSData *) override { return false; }
    bool doUpdate() override {
        if (!display) return true;
        const OSSymbol *key = OSSymbol::withCString(kIODisplayBrightnessKey);
        const OSSymbol *light = OSSymbol::withCString(kIODisplayLinearBrightnessKey);
        OSObject *old = display->copyProperty(kIODisplayParametersKey);
        OSDictionary *have = OSDynamicCast(OSDictionary, old);
        OSDictionary *all = have ? OSDictionary::withDictionary(have) : OSDictionary::withCapacity(1);
        if (key && light && all) {
            IODisplay::addParameter(all, key, 0, TVKSliderMax);
            // Not the 0 of a switch-off: macOS sets what it finds here at the next wake (review 2027-01-02).
            IODisplay::setParameter(all, key, person);
            IODisplay::addParameter(all, light, 0, TVKLinearMax);
            IODisplay::setParameter(all, light, linearOf(person));
            display->setProperty(kIODisplayParametersKey, all);
        }
        if (all) all->release();
        if (old) old->release();
        if (light) light->release();
        if (key) key->release();
        return true;
    }
};
OSDefineMetaClassAndStructors(TVKBrightness, IODisplayParameterHandler)

// The panel's light, turned off when macOS puts the display to sleep and on again when it wakes.
// Why (2026-12-31): macOS turned the test Mac's display off at 03:54 and our screen driver ignored it, so one still picture stayed
// lit for two hours. That risks burn-in. Pure apart from rd and wr, so tests run it on the PC.
// Registers from nouveau (MIT), nouveau_reg.h and nouveau_backlight.c nva3_set_intensity: per output, 0x800 apart, 0x61c080
// is the full scale and 0x61c084 the level (24 bits, bit 31 = take the new value). Nothing else is written: the level that
// was there is kept and put back as it was. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include "Light.h"

struct TVKPanelLight {
    enum : uint32_t { Scale = 0x61c080, Level = 0x61c084, Step = 0x800, Value = 0xffffff, New = 1u << 31, Outputs = 4 };
    uint32_t kept[Outputs] = {};
    bool dark = false; // the display sleeps: a new brightness waits for the wake
    // The brightness macOS last set, or -1. Its level is worked out again at each on(): just after a power loss the chip
    // shows the firmware's scale, and a level made from that would leave the panel at a third (review 2027-01-02).
    int32_t chosen = -1;
    // The last brightness above 1, or -1. macOS sets 0 just before it switches the display off. After a real sleep the test
    // Mac's light stayed at that 0 behind a running desktop (2027-01-02, three of three short sleeps), so a display that is
    // switched on gets this one instead. Someone who chose 0 by hand gets light too, until macOS or they set 0 again.
    int32_t last = -1;
    // The person's brightness, output 0 (the panel). False if the chip does not show a light there.
    template<class Io> bool set(Io &io, uint32_t slider) {
        const uint32_t scale = io.rd(Scale), level = io.rd(Level);
        // Kept even when the chip can't show it yet, so a brightness set while the chip has no power is not lost: on() would
        // put back the 0 from before the sleep. Seen on the test Mac (2027-01-02): after a sleep macOS sends the person's
        // brightness 50 ms before the chip is back, and only once. The desktop then ran behind a dark screen.
        chosen = int32_t(slider);
        if (slider > 1) last = chosen; // 1 is macOS dimming before an idle display sleep, not a choice
        if (scale == ~0u || level == ~0u || !(scale & Value)) return false;
        if (!slider && last < 0 && !dark && (level & Value)) last = int32_t(tvkSlider(level & Value, scale & Value));
        const uint32_t want = (level & ~(Value | New)) | tvkDuty(slider, scale & Value);
        kept[0] = want; // on() writes it again if a wake of the chip puts an older level back
        if (!dark) io.wr(Level, want | New);
        return true;
    }
    // How many outputs were changed; 0 if there is no light to turn off, or it is off already.
    template<class Io> unsigned off(Io &io) {
        unsigned n = 0;
        // Already dark: something else lit it, such as the panel's scripts in a dark wake. Turn it off, but the level
        // there is not the person's, so the kept one stays (review 2027-01-02).
        const bool again = dark;
        dark = true;
        for (uint32_t i = 0; i < Outputs; ++i) {
            const uint32_t scale = io.rd(Scale + i * Step), level = io.rd(Level + i * Step);
            if (scale == ~0u || level == ~0u || !(scale & Value) || !(level & Value) || (level & Value) > (scale & Value)) continue;
            if (!again) kept[i] = level;
            if (!again && !i && chosen == 1) chosen = 0; // dimmed by macOS: the person's is still `last`
            else if (!again && !i) chosen = -1, last = int32_t(tvkSlider(level & Value, scale & Value)); // what the chip shows now is the truth
            io.wr(Level + i * Step, (level & ~Value) | New);
            ++n;
        }
        return n;
    }
    template<class Io> unsigned on(Io &io) {
        unsigned n = 0;
        dark = false;
        const uint32_t scale = io.rd(Scale);
        if (chosen >= 0 && scale != ~0u && (scale & Value))
            kept[0] = (kept[0] & ~(Value | New)) | tvkDuty(chosen ? uint32_t(chosen) : last > 0 ? uint32_t(last) : uint32_t(TVKSliderMax), scale & Value);
        for (uint32_t i = 0; i < Outputs; ++i) {
            // The level stays kept: the GPU driver restores the chip's registers after a wake, possibly after this has
            // already run, and writes the dark level saved at sleep (review 2027-01-02). Called again, this puts it back.
            if ((!kept[i] && (i || chosen < 0)) || (io.rd(Level + i * Step) & Value) == (kept[i] & Value)) continue;
            io.wr(Level + i * Step, kept[i] | New);
            ++n;
        }
        return n;
    }
};

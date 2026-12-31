// The slider macOS shows (0..255) and the panel's duty cycle, both ways. Why (2026-12-31): the owner wants the brightness keys
// and slider. The eye is far more sensitive to steps in the dark, so the duty follows the slider squared: each of the 16 key
// steps then looks about as big as the next. 0 is dark, as on a Mac's lowest step; anything above keeps at least 1/128 so
// the picture can still be read. Pure; both kexts and the PC tests use it. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

// 255, not more: after a display sleep and at the start macOS's built-in display class restores at most 255 (its default
// full brightness, Apple's IOGraphics, AppleBacklightDisplay). With 0..1024 the test Mac came back at 6% light (2026-12-31).
enum : uint32_t { TVKSliderMax = 255 };

static inline uint32_t tvkDuty(uint32_t slider, uint32_t scale) {
    if (!slider) return 0;
    if (slider > TVKSliderMax) slider = TVKSliderMax;
    const uint32_t duty = uint32_t(uint64_t(slider) * slider * scale / (TVKSliderMax * TVKSliderMax)), floor = scale >> 7;
    return duty < floor ? floor : duty;
}
// What the slider should show for the level the chip has now (the firmware's, before macOS sets one).
static inline uint32_t tvkSlider(uint32_t duty, uint32_t scale) {
    if (!scale || duty >= scale) return TVKSliderMax;
    uint32_t s = 0;
    for (uint32_t bit = 128; bit; bit >>= 1)
        if (uint64_t(s + bit) * (s + bit) * scale <= uint64_t(duty) * TVKSliderMax * TVKSliderMax) s += bit;
    return s;
}

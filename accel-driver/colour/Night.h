// Night Shift as a change to the colour table. Why (2026-12-31): macOS tints for Night Shift through the display pipe,
// which our driver cannot read (no published Apple header), and CoreGraphics' table stays plain. So the on/off state and
// strength are read from CoreBrightness' settings (night.c) and the warm colour is made here. Pure.
// The white point for a temperature is Kim et al.'s curve; macOS logged (0.4609, 0.4125) at full warmth on the test Mac, which
// this curve gives at 2700 K. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TVK_NIGHT_FOLDER "/Library/TVK"
#define TVK_NIGHT_FILE TVK_NIGHT_FOLDER "/nightshift"

// The fifth root of x to the fifth over eleven, i.e. x^(5/11) = x^(1/2.2), for 0..1. No maths library needed.
static inline double tvkEncoded(double x) {
    if (!(x > 0)) return 0;
    if (x >= 1) return 1;
    const double want = x * x * x * x * x;
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        const double m = (lo + hi) / 2, m2 = m * m, m4 = m2 * m2, m11 = m4 * m4 * m2 * m;
        if (m11 < want) lo = m; else hi = m;
    }
    return lo;
}

// Factors for the encoded red, green and blue at a white of this many kelvin (kept within 2000..6500).
static inline void tvkNightGains(double kelvin, double *gain) {
    if (!(kelvin >= 2000)) kelvin = 2000;
    if (kelvin > 6500) kelvin = 6500;
    const double a = 1000 / kelvin, a2 = a * a, a3 = a2 * a;
    const double x = kelvin < 4000 ? -0.2661239 * a3 - 0.2343589 * a2 + 0.8776956 * a + 0.179910
                                   : -3.0258469 * a3 + 2.1070379 * a2 + 0.2226347 * a + 0.240390;
    const double x2 = x * x, x3 = x2 * x;
    const double y = kelvin < 2222 ? -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
                   : kelvin < 4000 ? -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
                                   : 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
    const double X = x / y, Z = (1 - x - y) / y; // Y is 1
    double c[3] = { 3.2406 * X - 1.5372 - 0.4986 * Z, -0.9689 * X + 1.8758 + 0.0415 * Z, 0.0557 * X - 0.2040 + 1.0570 * Z };
    double top = c[0] > c[1] ? c[0] : c[1];
    if (c[2] > top) top = c[2];
    for (int i = 0; i < 3; ++i) gain[i] = tvkEncoded(c[i] / top);
}

// The tint on the screen on its way to the one wanted, as factors for red, green and blue. Times are in seconds.
// Switching on or off (by hand or by schedule) takes TVK_FADE_SWITCH; a move of the strength slider takes TVK_FADE_SLIDE.
#define TVK_FADE_SWITCH 2.0
#define TVK_FADE_SLIDE 0.3
typedef struct { double from[3], to[3], now[3], start, length; bool on; } TVKFade;

static inline void tvkFadeStart(TVKFade *f) {
    for (int i = 0; i < 3; ++i) f->from[i] = f->to[i] = f->now[i] = 1;
    f->start = 0; f->length = 0; f->on = false;
}

// Where to go now: kelvin 0 is no tint. Asking again for the same place changes nothing.
static inline void tvkFadeAim(TVKFade *f, double kelvin, double time) {
    double to[3] = { 1, 1, 1 };
    if (kelvin > 0) tvkNightGains(kelvin, to);
    if (to[0] == f->to[0] && to[1] == f->to[1] && to[2] == f->to[2]) return;
    const bool on = kelvin > 0;
    // A slider move during the long fade in must not turn the rest of it into a jump.
    const double left = f->start + f->length - time;
    double length = on != f->on ? TVK_FADE_SWITCH : TVK_FADE_SLIDE;
    if (length < left && on == f->on) length = left;
    for (int i = 0; i < 3; ++i) { f->from[i] = f->now[i]; f->to[i] = to[i]; }
    f->start = time; f->length = length; f->on = on;
}

// Moves f->now to where it belongs at this time. True while there is further to go.
static inline bool tvkFadeStep(TVKFade *f, double time) {
    double p = f->length > 0 ? (time - f->start) / f->length : 1;
    if (p >= 1) { for (int i = 0; i < 3; ++i) f->now[i] = f->to[i]; return false; }
    if (p < 0) p = 0;
    for (int i = 0; i < 3; ++i) f->now[i] = f->from[i] + (f->to[i] - f->from[i]) * p;
    return true;
}

// words: red, green, blue, 256 each, as Follow.h makes them.
static inline void tvkNightApply(uint16_t *words, const double *gain) {
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) words[c * 256 + i] = (uint16_t)(words[c * 256 + i] * gain[c] + 0.5);
}

// The file night.c writes: "1 3433" for on at 3433 K, "0 ..." for off. Anything else counts as off.
static inline double tvkNightParse(const char *text) {
    if (!text || text[0] != '1' || text[1] != ' ') return 0;
    unsigned k = 0;
    for (const char *p = text + 2; *p >= '0' && *p <= '9' && k < 100000; ++p) k = k * 10 + (unsigned)(*p - '0');
    return k >= 1000 && k <= 25000 ? k : 0;
}

// The display part of a wake again, on request, so one sleep can try many variants.
// Why (2026-12-31): after ten sleep tests the picture was still missing, and each variant cost a restart and a sleep,
// about ten minutes. Everything a wake saved is still there afterwards, so a try can be repeated in seconds.
// Only after a real wake, only with tvkwake=1, only for root (TVKGPU::setProperties). Every wait inside is limited.
// Pure apart from io, so the PC tests run it. SPDX-License-Identifier: MIT
#pragma once
#include "Relight.h"

struct TVKReplay {
    uint32_t inst = ~0u; // 0x610010 for this try; all ones: our own table, as a wake does
    unsigned variant = 0, route = 0;
    bool reset = false;  // power the display engine down and up first
    bool script = false; // and run the panel's first script
    // The number sent as TVKReplayWake (tools/tvk-replay.py builds it): bits 0-31 inst, 32-39 variant, 40-41 route,
    // 42 reset, 43 script. False for anything else set, route 3, or a table there is none of.
    static bool read(uint64_t n, TVKReplay &r) {
        if (n >> 44 || (n >> 40 & 3) == 3 || (n >> 32 & 0xff) > TVKRelight::Kinds) return false;
        r.inst = uint32_t(n);
        r.variant = unsigned(n >> 32) & 0xff;
        r.route = unsigned(n >> 40) & 3;
        r.reset = n >> 42 & 1;
        r.script = n >> 43 & 1;
        return true;
    }
    // True when the engine took the whole list and attached the head.
    template<class Io, class Say> bool run(Io &io, const uint8_t *image, unsigned size, TVKWake &wake,
                                           TVKRelight &relight, Say say) const {
        const TVKRom rom{image, image ? size : 0};
        relight.stop(io); // whatever the last try left running
        TVKScript<Io, Say> scripts{io, rom, say};
        scripts.conditions = rom.r16(rom.bit('I') + 6);
        if (reset) scripts.reset(0);
        wake.display(io, say);
        if (script) {
            const uint32_t first = TVKRelight::panelScript(rom, 0);
            say("panel first script", first, 0, first && scripts.script(first), 0);
        }
        relight.route = route;
        relight.variant = variant;
        relight.inst = inst;
        relight.every = true;
        relight.saved = true; // the values from before the sleep are still in it
        const bool lit = relight.light(io, image, size, wake, say);
        relight.route = relight.variant = 0;
        relight.inst = ~0u;
        relight.every = false;
        return lit;
    }
};

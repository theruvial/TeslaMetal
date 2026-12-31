// The display engine's own command list, for picture switches after a system sleep. SPDX-License-Identifier: GPL-3.0-only
// Why (2026-12-31): after a real sleep the command port (0x610300) takes nothing, but the engine takes the same methods
// from a list in graphics memory. TVKGPU (Relight.h) starts that list when it brings the screen back and leaves it on.
// Facts from nouveau (MIT): the user registers PUT 0x640000 and GET 0x640004, the header 1 << 18 | method, the jump
// 0x20000000 at the end of the page, and the acknowledges in nvkm/engine/disp/nv50.c. Pure apart from io.
#pragma once
#include <stdint.h>

struct TVKFeed {
    enum : uint32_t { Place = 0x2920000 /* Relight.h Push */, Bytes = 0x1000, Words = Bytes / 4, Jump = 0x20000000,
                      Put = 0x640000, Get = 0x640004,
                      State = Words /* TVKGPU's word, just past the page */, Busy = 0x79737562, Ready = 0x79646572 };
    // TVKGPU is bringing the screen back: nothing may be sent, and nothing is broken. Try again a little later.
    template<class Io> static bool busy(Io &io) { return io.state() == Busy; }
    // The channel reads our list: only after TVKGPU has brought the screen back. At a normal start there is no list.
    template<class Io> static bool on(Io &io) { return io.state() == Ready && io.rd(0x610204) == (Place >> 8 | 1) && (io.rd(0x610200) & 0x10); }
    // Lets a waiting engine go on; no clock or output changes here. False if it refused something.
    template<class Io> static bool attend(Io &io) {
        bool good = true;
        const uint32_t refused = io.rd(0x610020) & 0x001f0000;
        if (refused) {
            io.refused(io.rd(0x610080), io.rd(0x610084));
            io.wr(0x610020, refused);
            io.wr(0x610080, 0x90000000);
            good = false;
        }
        const uint32_t super = io.rd(0x610024) & 0x70;
        if (super) {
            io.wr(0x610024, super & (~super + 1));
            io.wr(0x610030, 0x80000000);
        }
        return good;
    }
    template<class Io> static bool taken(Io &io, uint32_t to) { // up to 100 ms, about six refreshes
        bool good = true;
        for (unsigned i = 0; i < 4000; ++i) {
            const bool read = io.rd(Get) == to; // first, so that a refusal of the last method is not missed
            good = attend(io) && good;
            if (read) return good;
            io.wait();
        }
        return false;
    }
    template<class Io> static bool send(Io &io, uint32_t method, uint32_t value) {
        uint32_t at = io.rd(Put) / 4;
        if (at >= Words || !taken(io, at * 4)) return false; // the list before this one is still being read
        if (at + 3 > Words) { // no room for a method and the jump after it
            io.list(at, Jump);
            io.flush(at);
            io.wr(Put, 0);
            if (!taken(io, 0)) return false;
            at = 0;
        }
        io.list(at, 1u << 18 | method);
        io.list(at + 1, value);
        io.flush(at + 1);
        io.wr(Put, (at + 2) * 4);
        return taken(io, (at + 2) * 4);
    }
};

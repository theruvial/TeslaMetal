// The chip after a system sleep is as cold as at power on: this puts back what it held going down.
// Why (2026-12-31): the test Mac's first real sleep lost the stolen-memory address, the unit switches, the clocks and the
// display (0x100e10 af000 -> 0, 0x200 c0912111 -> 40030000, 0x32f4 4062 -> 0, ...), and the driver rightly gave up.
// Only values this chip held before the sleep are written back, so no clock is ever set to anything new.
// Which registers matter follows the Linux nouveau driver (MIT): bus, timer, fb, bar, fifo and SOR init in nvkm, v6.12.
// The picture is NOT brought back: that needs the display core channel and a mode set, which this does not do.
// Pure apart from io, so the PC tests run it. SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

struct TVKWake {
    struct Reg { uint32_t at; const char *name; };
    // In the order they are written back.
    static const Reg *list(unsigned &n) {
        static const Reg regs[] = {
            { 0x000200, "units on" },
            { 0x100e10, "stolen base" }, { 0x100e14, "stolen size" },
            { 0x009200, "timer a" }, { 0x009210, "timer b" }, { 0x009220, "timer c" },
            { 0x100c18, "poller a" }, { 0x100c1c, "poller b" }, { 0x100c24, "poller c" }, { 0x100c90, "fault mode" },
            { 0x100c08, "flush page" }, { 0x100c14, "poller on" },
            { 0x001700, "window" }, { 0x001704, "bar inst" }, { 0x00170c, "bar 2" }, { 0x001708, "bar 1" },
            { 0x001140, "bus interrupts" },
            { 0x614100, "head pll a" }, { 0x614104, "head pll b" }, { 0x614108, "head pll c" },
            { 0x614200, "head clock" }, { 0x614300, "output clock" },
            { 0x61c080, "light scale" }, { 0x61c004, "panel power" }, { 0x61c084, "light level" },
        };
        n = sizeof regs / sizeof *regs;
        return regs;
    }
    // Read and compared only: what else a sleep changes that may need restoring later.
    static const uint32_t *watched(unsigned &n) {
        static const uint32_t regs[] = { 0x001100, 0x002500, 0x002600, 0x002604, 0x0032ec, 0x0032f4, 0x004120, 0x004160,
                                         0x004200, 0x004220, 0x00471c, 0x00e820, 0x00e8a0, 0x020064, 0x610010, 0x610a3c,
                                         0x610acc, 0x610b1c, 0x610b24 };
        n = sizeof regs / sizeof *regs;
        return regs;
    }
    enum : unsigned { Most = 32, Bios = 0x10000 };
    // The video BIOS copy in the chip's memory, where nouveau's shadowramin.c looks: its init scripts are what bring a
    // cold display back, so the screen step needs them. Fills out[Bios/4] through the register window and puts the
    // window back. 0 if the chip says there is none, or what is there is not a ROM.
    template<class Io> static unsigned bios(Io &io, uint32_t *out) {
        const uint32_t where = io.rd(0x619f04);
        if (where == ~0u || !(where & 8) || (where & 3) != 1) return 0;
        const uint32_t window = io.rd(0x001700);
        uint64_t at = uint64_t(where & ~0xffu) << 8;
        if (!at) at = (uint64_t(window) << 16) + 0xf0000;
        io.wr(0x001700, uint32_t(at >> 16));
        for (uint32_t i = 0; i < Bios / 4; ++i) out[i] = io.rd(0x700000 + 4 * i);
        io.wr(0x001700, window);
        return (out[0] & 0xffff) == 0xaa55 ? Bios : 0;
    }
    uint32_t kept[Most] = {}, seen[Most] = {};
    bool saved = false;

    template<class Io> void save(Io &io) {
        unsigned n, m;
        const Reg *r = list(n);
        const uint32_t *w = watched(m);
        for (unsigned i = 0; i < n; ++i) kept[i] = io.rd(r[i].at);
        for (unsigned i = 0; i < m; ++i) seen[i] = io.rd(w[i]);
        saved = true;
    }
    // Cold means the stolen memory or the panel's light scale, which only a power loss clears, are gone.
    template<class Io> bool cold(Io &io) const {
        if (!saved) return false;
        unsigned n;
        const Reg *r = list(n);
        for (unsigned i = 0; i < n; ++i) {
            if (r[i].at == 0x100e10 && kept[i] && io.rd(r[i].at) != kept[i]) return true;
            if (r[i].at == 0x61c080 && kept[i] && !io.rd(r[i].at)) return true;
        }
        return false;
    }
    // say(name, address, before the sleep, found cold, read back after writing).
    template<class Io, class Say> void restore(Io &io, Say say) {
        unsigned n, m;
        const Reg *r = list(n);
        const uint32_t *w = watched(m);
        for (unsigned i = 0; i < m; ++i) {
            const uint32_t now = io.rd(w[i]);
            if (now != seen[i]) say("watched", w[i], seen[i], now, now);
        }
        io.wr(0x001100, 0xffffffff); // faults from the cold chip are old news
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t at = r[i].at, was = kept[i], found = io.rd(at);
            if (was == ~0u) continue; // never write what could not be read
            if (at == 0x000200) {
                io.wr(at, was & ~(1u << 12)); // the graphics unit stays off; gpu_up switches it on
                io.delay(1000);
            } else if (at == 0x61c004) {
                if (was) io.wr(at, was | (1u << 31));
            } else if (at == 0x61c084) {
                if (was) io.wr(at, was | (1u << 31));
            } else {
                io.wr(at, was);
            }
            say(r[i].name, at, was, found, io.rd(at));
        }
        // An empty scheduler, as at a start: gpu_preflight insists on it.
        io.wr(0x002500, 0);
        for (uint32_t i = 0; i < 128; ++i) io.wr(0x002600 + 4 * i, 0);
        io.wr(0x0032f4, 0);
        io.wr(0x0032ec, 0);
        io.wr(0x002100, 0xffffffff);
        io.wr(0x001100, 0xffffffff);
        saved = false;
    }
};

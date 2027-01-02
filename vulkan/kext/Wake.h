// The chip after a system sleep is as cold as at power on: this puts back what it held going down.
// Why (2026-12-31): the test Mac's first real sleep lost the stolen-memory address, the unit switches, the clocks and the
// display (0x100e10 af000 -> 0, 0x200 c0912111 -> 40030000, 0x32f4 4062 -> 0, ...), and the driver rightly gave up.
// The second (07:46) parked with 0x1100 bit 3 set, the bus's "a register access faulted", right after the registers
// were read for saving, and was taken for a dead chip. So every access here checks that bit, records the address
// (0x9084, nouveau nvkm bus/nv50.c) and clears it. It also showed the clocks still cold (4120, 4160, e820).
// Only values this chip held before the sleep are written back, so no clock is ever set to anything new.
// Registers and order follow the Linux nouveau driver (MIT), v6.12: bus, timer, fb, bar, fifo and SOR init in nvkm,
// clk/gt215.c prog_pll for the clocks and nv50_disp_init for the display engine.
// The picture is NOT brought back: that needs the display core channel and a mode set, which this does not do.
// Pure apart from io, so the PC tests run it. SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

struct TVKWake {
    struct Reg { uint32_t at; const char *name; };
    enum : unsigned { Bios = 0x10000 };
    // In the order they are written back. 0x200 first: the rest are dead without their units.
    static const Reg *list(unsigned &n) {
        static const Reg regs[] = {
            { 0x000200, "units on" },
            { 0x100e10, "stolen base" }, { 0x100e14, "stolen size" },
            { 0x009200, "timer a" }, { 0x009210, "timer b" }, { 0x009220, "timer c" },
            { 0x100c24, "poller c" }, { 0x100c90, "fault mode" },
            { 0x100c08, "flush page" }, { 0x100c14, "poller on" }, { 0x10002c, "memory delay" },
            { 0x001700, "window" }, { 0x001704, "bar inst" }, { 0x00170c, "bar 2" }, { 0x001708, "bar 1" },
            { 0x001140, "bus interrupts" },
            // Clocks: the two source PLLs, then core and shader as (control, coefficient, source, spare source).
            { 0x00e820, "vco 1" }, { 0x00e824, "vco 1 ratio" }, { 0x00e8a0, "vco 2" }, { 0x00e8a4, "vco 2 ratio" },
            { 0x004200, "core pll" }, { 0x004204, "core ratio" }, { 0x004120, "core source" }, { 0x004160, "core spare" },
            { 0x004220, "shader pll" }, { 0x004224, "shader ratio" }, { 0x004124, "shader source" },
            { 0x004164, "shader spare" },
            { 0x004128, "clock 2" }, { 0x004168, "clock 2 spare" }, { 0x004194, "host clock" },
            { 0x0041a0, "display clock" }, { 0x0041a4, "video clock" }, { 0x00c040, "host select" },
            { 0x00c044, "idle gate" },
            { 0x614100, "head pll a" }, { 0x614104, "head pll b" }, { 0x614108, "head pll c" },
            { 0x614200, "head clock" }, { 0x614300, "output clock" },
            { 0x61c080, "light scale" }, { 0x61c004, "panel power" }, { 0x61c084, "light level" },
            // The display engine's memory and interrupt masks; written after its capability copies. The memory exactly as
            // it was: nouveau adds 8 because it fills in a table of handles. The firmware here leaves 1 and its handle
            // ("core") is in no table, so with 8 the picture's memory was refused and only the fill colour, orange,
            // was shown (2026-12-31 09:46).
            { 0x610010, "display inst" }, { 0x61002c, "display irq a" }, { 0x610028, "display irq b" },
        };
        n = sizeof regs / sizeof *regs;
        return regs;
    }
    // Read and compared only: what the screen step will need to know.
    static unsigned watched(uint32_t *out) {
        static const uint32_t one[] = { 0x001100, 0x002500, 0x002600, 0x002604, 0x0032ec, 0x0032f4, 0x00471c, 0x020064,
                                        0x610024, 0x610030, 0x610184, 0x610190, 0x610194, 0x6101e0, 0x6101e4, 0x610200,
                                        0x610204, 0x610a3c, 0x614004, 0x616100, 0x616104, 0x61c000, 0x61c00c, 0x61c030,
                                        0x619f04, 0x6194e8 };
        unsigned n = 0;
        for (uint32_t a : one) out[n++] = a;
        for (uint32_t a = 0x610ac0; a < 0x610b70; a += 4) out[n++] = a; // head 0 as the display engine holds it
        for (uint32_t a = 0x610794; a < 0x6107b4; a += 4) out[n++] = a; // the panel outputs
        return n;
    }
    enum : unsigned { Most = 64, Watch = 96 };
    uint32_t kept[Most] = {}, seen[Watch] = {};
    bool saved = false;

    // Did the access just made fault? Says where, and clears it.
    template<class Io, class Say> static bool faulted(Io &io, Say &say, uint32_t at) {
        const uint32_t bus = io.rd(0x001100);
        if (bus == ~0u || !(bus & 8)) return false;
        say("FAULT", at, io.rd(0x009084), io.rd(0x009088), bus);
        io.wr(0x001100, 8);
        return true;
    }
    template<class Io, class Say> void save(Io &io, Say say) {
        unsigned n;
        const Reg *r = list(n);
        uint32_t w[Watch];
        const unsigned m = watched(w);
        faulted(io, say, 0); // one that was already there
        for (unsigned i = 0; i < n; ++i) {
            kept[i] = io.rd(r[i].at);
            if (faulted(io, say, r[i].at)) kept[i] = ~0u;
        }
        for (unsigned i = 0; i < m; ++i) {
            seen[i] = io.rd(w[i]);
            if (faulted(io, say, w[i])) seen[i] = ~0u;
        }
        saved = true;
    }
    uint32_t was(uint32_t at) const {
        unsigned n;
        const Reg *r = list(n);
        for (unsigned i = 0; i < n; ++i)
            if (r[i].at == at) return kept[i];
        return ~0u;
    }
    // Cold means the stolen memory or the panel's light scale, which only a power loss clears, are gone.
    template<class Io> bool cold(Io &io) const {
        if (!saved) return false;
        const uint32_t base = was(0x100e10), scale = was(0x61c080);
        return (base && base != ~0u && io.rd(0x100e10) != base) || (scale && scale != ~0u && !io.rd(0x61c080));
    }
    // One write, only if the value differs and could be read going down; says what came of it.
    template<class Io, class Say> void put(Io &io, Say &say, uint32_t at, const char *name, uint32_t value) {
        const uint32_t found = io.rd(at);
        faulted(io, say, at);
        if (value != ~0u && found != value) {
            io.wr(at, value);
            faulted(io, say, at);
        }
        say(name, at, value, found, io.rd(at));
        faulted(io, say, at);
    }
    // A source PLL (e820, e8a0): ratio first, then on while still bypassed, then as it was.
    template<class Io, class Say> void vco(Io &io, Say &say, uint32_t ctrl) {
        const uint32_t c = was(ctrl), k = was(ctrl + 4), found = io.rd(ctrl);
        if (c != ~0u && k != ~0u && (found != c || io.rd(ctrl + 4) != k)) {
            io.wr(ctrl + 4, k);
            if (c & 1) {
                io.wr(ctrl, (c | 8) & ~0x10u);
                io.delay(5000);
            }
            io.wr(ctrl, c);
            io.delay(5000);
            faulted(io, say, ctrl);
        }
        say("vco", ctrl, c, found, io.rd(ctrl));
        say("vco ratio", ctrl + 4, k, k, io.rd(ctrl + 4));
    }
    // Core or shader clock, as nouveau's prog_pll: run off the spare source while the PLL is set up again.
    template<class Io, class Say> void pll(Io &io, Say &say, uint32_t ctrl, uint32_t src0, uint32_t src1) {
        const uint32_t c = was(ctrl), k = was(ctrl + 4), s0 = was(src0), s1 = was(src1);
        const uint32_t fc = io.rd(ctrl), fk = io.rd(ctrl + 4), f0 = io.rd(src0), f1 = io.rd(src1);
        if (c != ~0u && k != ~0u && s0 != ~0u && s1 != ~0u && (fc != c || fk != k || f0 != s0 || f1 != s1)) {
            io.wr(src1, s1);
            io.wr(ctrl, fc | 8); // bypass
            io.delay(20);
            io.wr(src0, s0);
            io.wr(ctrl + 4, k);
            if (!(c & 8)) { // it ran from the PLL: switch it on behind the bypass and wait for lock
                io.wr(ctrl, c | 0x1d);
                io.wr(ctrl, (c | 0x0d) & ~0x10u);
                for (unsigned i = 0; i < 2000 && !(io.rd(ctrl) & 0x00020000); ++i) io.delay(100);
            }
            io.wr(ctrl, c);
            faulted(io, say, ctrl);
        }
        say("pll", ctrl, c, fc, io.rd(ctrl));
        say("pll ratio", ctrl + 4, k, fk, io.rd(ctrl + 4));
        say("pll source", src0, s0, f0, io.rd(src0));
        say("pll spare", src1, s1, f1, io.rd(src1));
    }
    // nv50_disp_init: tell the display engine what hardware it has.
    template<class Io, class Say> static void caps(Io &io, Say &say) {
        const auto copy = [&](uint32_t from, uint32_t to) {
            const uint32_t value = io.rd(from);
            faulted(io, say, from);
            io.wr(to, value);
            faulted(io, say, to);
            say("caps", to, value, from, io.rd(to));
        };
        copy(0x614004, 0x610184);
        for (uint32_t head = 0; head < 2; ++head)
            for (uint32_t i = 0; i < 4; ++i) copy(0x616100 + head * 0x800 + 4 * i, 0x610190 + head * 0x10 + 4 * i);
        for (uint32_t i = 0; i < 3; ++i) copy(0x61a000 + i * 0x800, 0x6101d0 + 4 * i);
        for (uint32_t i = 0; i < 2; ++i) copy(0x61c000 + i * 0x800, 0x6101e0 + 4 * i);
        for (uint32_t i = 0; i < 3; ++i) copy(0x61e000 + i * 0x800, 0x6101f0 + 4 * i);
    }
    // say(name, address, before the sleep, found cold, read back after writing).
    // For "FAULT": (name, address accessed, 0x9084, 0x9088, 0x1100).
    template<class Io, class Say> void restore(Io &io, Say say) {
        unsigned n;
        const Reg *r = list(n);
        uint32_t w[Watch];
        const unsigned m = watched(w);
        for (unsigned i = 0; i < m; ++i) {
            const uint32_t now = io.rd(w[i]);
            faulted(io, say, w[i]);
            if (now != seen[i]) say("watched", w[i], seen[i], now, now);
        }
        io.wr(0x001100, 0xffffffff); // faults from the cold chip are old news
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t at = r[i].at, value = kept[i];
            if (at == 0x000200) {
                if (value == ~0u) continue;
                const uint32_t found = io.rd(at);
                // Both graphics switches and the video engines (hw/video.c) stay off, gpu_preflight insists. gpu_up and
                // reloadVideo switch them on. Going down, the engines can still be on (2027-01-01: "reason 0x100").
                io.wr(at, value & ~0x00201000u & ~0x05428002u);
                io.delay(1000);
                say(r[i].name, at, value, found, io.rd(at));
            } else if (at == 0x00e820 || at == 0x00e8a0) {
                vco(io, say, at);
            } else if (at == 0x004200) {
                pll(io, say, at, 0x004120, 0x004160);
            } else if (at == 0x004220) {
                pll(io, say, at, 0x004124, 0x004164);
            } else if (at == 0x00e824 || at == 0x00e8a4 || at == 0x004204 || at == 0x004120 || at == 0x004160 ||
                       at == 0x004224 || at == 0x004124 || at == 0x004164) {
                continue; // done with its PLL
            } else if (at == 0x61c004 || at == 0x61c084) {
                put(io, say, at, r[i].name, applied(at, value));
            } else {
                if (at == 0x610010) caps(io, say);
                put(io, say, at, r[i].name, value);
            }
        }
        // An empty scheduler and no interrupts, as at a start: gpu_preflight insists on it, and this driver only polls.
        // The reset is nv50_fifo_init's; without it and the two masks a cold chip was refused (2026-12-31, reason 0x101).
        static const uint32_t masks[] = { 0x000140, 0x002140 };
        for (uint32_t mask : masks) {
            const uint32_t found = io.rd(mask);
            io.wr(mask, 0);
            say("interrupts off", mask, 0, found, io.rd(mask));
        }
        const uint32_t on = io.rd(0x000200);
        io.wr(0x000200, on & ~0x100u);
        io.delay(1000);
        io.wr(0x000200, on);
        io.delay(1000);
        io.wr(0x002500, 0);
        for (uint32_t i = 0; i < 128; ++i) io.wr(0x002600 + 4 * i, 0);
        io.wr(0x0032f4, 0);
        if (io.rd(0x0032ec)) io.wr(0x0032ec, 0); // writing it starts a list fetch, which leaves 0x1000 behind
        faulted(io, say, 0x002500);
        io.wr(0x002100, 0xffffffff);
        io.wr(0x001100, 0xffffffff);
        io.wr(0x002140, 0); // once more: the reset may have set it
        static const uint32_t insisted[] = { 0x000140, 0x001140, 0x002140, 0x002100, 0x100c90, 0x003228, 0x0032ec, 0x001540,
                                             0x002500, 0x002600, 0x0032f4, 0x100c08, 0x100c14, 0x000200, 0x001100 };
        for (uint32_t a : insisted) say("start check", a, 0, 0, io.rd(a)); // what gpu_preflight will read
        saved = false;
    }
    // Bit 31 makes the panel take a new power or light value. A light of 0 needs it too: the firmware lights the panel fully,
    // and without it a dark wake stayed lit with an empty screen (2027-01-01, 1.3.59).
    static uint32_t applied(uint32_t at, uint32_t value) {
        return value != ~0u && (value || at == 0x61c084) ? value | 1u << 31 : value;
    }
    // Only the display's own registers, on a chip that is already warm: what a replay puts back before each try.
    template<class Io, class Say> void display(Io &io, Say &say) {
        unsigned n;
        const Reg *r = list(n);
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t at = r[i].at;
            uint32_t value = kept[i];
            if (at < 0x610000) continue;
            if (at == 0x61c004 || at == 0x61c084) value = applied(at, value);
            if (at == 0x610010) caps(io, say);
            put(io, say, at, r[i].name, value);
        }
    }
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
};

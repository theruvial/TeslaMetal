// Puts the built-in panel's picture back after a system sleep, on a chip Wake.h has already warmed.
// Why (2026-12-31): the 07:46 sleep test woke with a dead display engine and nothing to restart it.
// The display core channel keeps, for each of its methods, a register holding the value in use. Those are saved going
// down and sent again as methods, so no mode is computed here: it is the one the firmware set. The supervisor steps the
// engine then asks for are answered as in Linux nouveau (MIT, v6.12): nvkm disp/nv50.c (core_init, mthd tables,
// super), bios/disp.c and bios/init.c. The panel's scripts are read from the chip's own video BIOS copy at run time;
// only the five instructions they use are known, and anything else stops the script and says so.
// Pure apart from io, so the PC tests run it. SPDX-License-Identifier: MIT
#pragma once
#include "Wake.h"

struct TVKRelight {
    struct Method { uint16_t method; uint32_t mirror; }; // the value in use is at mirror + 4
    enum : unsigned { Most = 64, Panel = 26, Page = 0x1000 };
    static constexpr uint32_t Push = 0x0f800000; // a page just past our arena, borrowed and put back

    static unsigned methods(Method *out) {
        static const Method head[] = { // head 0
            { 0x800, 0x610ad8 }, { 0x804, 0x610ad0 }, { 0x808, 0x610a48 }, { 0x80c, 0x610a78 }, { 0x810, 0x610ac0 },
            { 0x814, 0x610af8 }, { 0x818, 0x610b00 }, { 0x81c, 0x610ae8 }, { 0x820, 0x610af0 }, { 0x824, 0x610b08 },
            { 0x828, 0x610b10 }, { 0x82c, 0x610a68 }, { 0x830, 0x610a60 }, { 0x838, 0x610a40 }, { 0x840, 0x610a24 },
            { 0x844, 0x610a2c }, { 0x848, 0x610aa8 }, { 0x84c, 0x610ab0 }, { 0x860, 0x610a84 }, { 0x864, 0x610a90 },
            { 0x868, 0x610b18 }, { 0x86c, 0x610b20 }, { 0x870, 0x610ac8 }, { 0x874, 0x610a38 }, { 0x880, 0x610a58 },
            { 0x884, 0x610a9c }, { 0x8a0, 0x610a70 }, { 0x8a4, 0x610a50 }, { 0x8a8, 0x610ae0 }, { 0x8c0, 0x610b28 },
            { 0x8c4, 0x610b30 }, { 0x8c8, 0x610b40 }, { 0x8d4, 0x610b38 }, { 0x8d8, 0x610b48 }, { 0x8dc, 0x610b50 },
            { 0x900, 0x610a18 }, { 0x904, 0x610ab8 },
        };
        unsigned n = 0;
        for (const Method &m : head) out[n++] = m;
        for (uint16_t i = 0; i < 3; ++i) out[n++] = { uint16_t(0x400 + i * 0x80), 0x610b58u + i * 8 }; // DACs
        for (uint16_t i = 0; i < 4; ++i) out[n++] = { uint16_t(0x600 + i * 0x40), 0x610b70u + i * 8 }; // SORs
        for (uint16_t i = 0; i < 3; ++i) out[n++] = { uint16_t(0x700 + i * 0x40), 0x610b80u + i * 8 }; // PIORs
        return n;
    }
    // The panel output's own registers: what its scripts and power sequencer use. Written back as they were.
    static uint32_t panelRegister(unsigned i) {
        static const uint32_t other[] = { 0x61c00c, 0x61c010, 0x61c014, 0x61c018, 0x61c01c,
                                          0x61c118, 0x61c11c, 0x61c198, 0x61c19c, 0x00e100 };
        return i < 16 ? 0x61c040 + 4 * i : other[i - 16];
    }
    uint32_t value[Most] = {}, panel[Panel] = {}, borrowed[128] = {}; // members: kernel stacks are small
    bool saved = false;

    template<class Io, class Say> void save(Io &io, Say say) {
        Method m[Most];
        const unsigned n = methods(m);
        for (unsigned i = 0; i < n; ++i) {
            value[i] = io.rd(m[i].mirror + 4);
            if (TVKWake::faulted(io, say, m[i].mirror + 4)) value[i] = ~0u;
            say("method", m[i].method, value[i], 0, 0);
        }
        for (unsigned i = 0; i < Panel; ++i) {
            panel[i] = io.rd(panelRegister(i));
            if (TVKWake::faulted(io, say, panelRegister(i))) panel[i] = ~0u;
            say("panel", panelRegister(i), panel[i], 0, 0);
        }
        saved = true;
    }

    // --- the video BIOS ---
    struct Rom {
        const uint8_t *p; unsigned size;
        uint32_t r8(uint32_t a) const { return a < size ? p[a] : 0; }
        uint32_t r16(uint32_t a) const { return r8(a) | r8(a + 1) << 8; }
        uint32_t r32(uint32_t a) const { return r16(a) | r16(a + 2) << 16; }
    };
    // The script run when the panel is attached to head 0 at this pixel clock, or 0. Output type 3 is LVDS; 0x141 is
    // head 0, link 0, output 0; setting 0 is 18-bit single link, which this panel is.
    static uint32_t attachScript(const Rom &rom, uint32_t khz) {
        uint32_t bit = 0;
        for (uint32_t a = 0; a + 12 < rom.size && !bit; ++a)
            if (rom.r8(a) == 0xff && rom.r8(a + 1) == 0xb8 && rom.r32(a + 2) == 0x00544942) bit = a;
        if (!bit) return 0;
        uint32_t table = 0;
        for (uint32_t i = 0; i < rom.r8(bit + 10); ++i) {
            const uint32_t e = bit + 12 + i * rom.r8(bit + 9);
            if (rom.r8(e) == 'U' && rom.r8(e + 1) == 1) table = rom.r16(rom.r16(e + 4));
        }
        const uint32_t version = rom.r8(table);
        if (!table || version < 0x20 || version > 0x22) return 0;
        const uint32_t header = rom.r8(table + 4);
        for (uint32_t i = 0; i < rom.r8(table + 3); ++i) {
            const uint32_t out = rom.r16(table + rom.r8(table + 1) + i * rom.r8(table + 2));
            if (!out || rom.r16(out) != 3 || (rom.r32(out + 2) & 0x141) != 0x141) continue;
            for (uint32_t j = 0; j < rom.r8(out + 5); ++j) {
                const uint32_t config = out + header + j * 6;
                if ((rom.r8(config) != 0 && rom.r8(config) != 0xff) || rom.r8(config + 1) != 0) continue;
                uint32_t clocks = rom.r16(config + 2);
                for (unsigned k = 0; clocks && k < 16; ++k, clocks += 4)
                    if (khz / 10 >= rom.r16(clocks)) return rom.r16(clocks + 2);
            }
        }
        return 0;
    }
    // Instructions: 0x71 end, 0x5b call, 0x58 write a run of registers, 0x6e mask and set one, 0x74 wait.
    // In a register address, bit 30 means "of this output" (output 0 here, so the bit is just dropped).
    template<class Io, class Say> static bool script(Io &io, const Rom &rom, uint32_t at, Say &say, unsigned depth) {
        for (unsigned steps = 0; steps < 64 && at && at < rom.size; ++steps) {
            const uint32_t op = rom.r8(at);
            if (op == 0x71) return true;
            if (op == 0x5b) {
                if (depth >= 4 || !script(io, rom, rom.r16(at + 1), say, depth + 1)) return false;
                at += 3;
            } else if (op == 0x58) {
                uint32_t reg = rom.r32(at + 1) & 0x00fffffc;
                const uint32_t count = rom.r8(at + 5);
                at += 6;
                for (uint32_t i = 0; i < count; ++i, at += 4, reg += 4) {
                    io.wr(reg, rom.r32(at));
                    TVKWake::faulted(io, say, reg);
                }
            } else if (op == 0x6e) {
                const uint32_t reg = rom.r32(at + 1) & 0x00fffffc;
                io.wr(reg, (io.rd(reg) & rom.r32(at + 5)) | rom.r32(at + 9));
                TVKWake::faulted(io, say, reg);
                at += 13;
            } else if (op == 0x74) {
                const uint32_t us = rom.r16(at + 1);
                io.delay(us < 20000 ? us : 20000);
                at += 3;
            } else {
                say("unknown script instruction", at, op, 0, 0);
                return false;
            }
        }
        say("script did not end", at, 0, 0, 0);
        return false;
    }

    // --- the core channel ---
    template<class Io, class Say> void supervise(Io &io, const Rom &rom, const TVKWake &wake, uint32_t stage,
                                                 uint32_t attach, Say &say) {
        const uint32_t heads = io.rd(0x610030);
        say("supervisor", 0x610030, stage, heads, 0);
        if (stage == 0x20 && (heads & 0x200)) { // head 0's pixel clock, as it was
            io.wr(0x614100, 0x50000610);
            if (wake.was(0x614104) != ~0u) io.wr(0x614104, wake.was(0x614104));
            if (wake.was(0x614108) != ~0u) io.wr(0x614108, wake.was(0x614108));
        }
        if (stage == 0x20 && (heads & 0x80)) { // attach the panel
            const bool ran = script(io, rom, attach, say, 0);
            say("panel script", attach, ran, 0, 0);
            const uint32_t divider = wake.was(0x614200), output = wake.was(0x614300);
            if (divider != ~0u) io.wr(0x614200, (io.rd(0x614200) & ~0xfu) | (divider & 0xf));
            if (output != ~0u) io.wr(0x614300, (io.rd(0x614300) & ~0x707u) | (output & 0x707));
        }
        TVKWake::faulted(io, say, 0x610030);
        io.wr(0x610030, 0x80000000); // done with this step
    }
    // True when the engine took the whole list. Says everything it sees on the way.
    template<class Io, class Say> bool light(Io &io, const uint8_t *image, unsigned size, const TVKWake &wake, Say say) {
        if (!saved) return false;
        Method m[Most];
        const unsigned n = methods(m);
        uint32_t clock = ~0u;
        for (unsigned i = 0; i < n; ++i)
            if (m[i].method == 0x804) clock = value[i];
        const Rom rom{image, image ? size : 0};
        const uint32_t attach = clock == ~0u || !(clock & 0x3fffff) ? 0 : attachScript(rom, clock & 0x3fffff);
        say("panel script found", attach, clock, size, 0);
        if (!attach) return false; // nothing is touched without it
        saved = false;

        for (unsigned i = 0; i < Panel; ++i) {
            const uint32_t at = panelRegister(i), found = io.rd(at);
            if (panel[i] != ~0u && found != panel[i]) io.wr(at, panel[i]);
            TVKWake::faulted(io, say, at);
            say("panel", at, panel[i], found, io.rd(at));
        }
        // The list goes into a borrowed page, reached through the register window.
        static_assert((Push & 0xffff) == 0, "the page starts a window");
        const uint32_t window = io.rd(0x001700);
        io.wr(0x001700, Push >> 16);
        for (unsigned i = 0; i < 128; ++i) borrowed[i] = io.rd(0x700000 + 4 * i);
        uint32_t words = 0;
        for (unsigned i = 0; i < n; ++i) {
            io.wr(0x700000 + 4 * words++, 1u << 18 | m[i].method);
            io.wr(0x700000 + 4 * words++, value[i] == ~0u ? 0 : value[i]);
        }
        for (uint32_t off = 0x84; off <= 0x88; off += 4) { // no notifier: a cold engine could hold any address there
            io.wr(0x700000 + 4 * words++, 1u << 18 | off);
            io.wr(0x700000 + 4 * words++, 0);
        }
        io.wr(0x700000 + 4 * words++, 1u << 18 | 0x80); // update
        io.wr(0x700000 + 4 * words++, 0);
        io.wr(0x070000, 1); // flush to memory
        for (unsigned i = 0; i < 2000 && (io.rd(0x070000) & 2); ++i) io.delay(1);

        // nv50_disp_core_init
        uint32_t control = io.rd(0x610200);
        say("channel before", 0x610200, control, io.rd(0x610204), io.rd(0x640004));
        if ((control & 0x009f0000) == 0x00020000) io.wr(0x610200, control | 0x00800000);
        control = io.rd(0x610200);
        if ((control & 0x003f0000) == 0x00030000) io.wr(0x610200, control | 0x00600000);
        io.wr(0x610204, Push >> 8 | 1);
        io.wr(0x610208, 0x00010000);
        io.wr(0x61020c, 0);
        io.wr(0x610200, io.rd(0x610200) | 0x10);
        io.wr(0x640000, 0);
        io.wr(0x610200, 0x01000013);
        for (unsigned i = 0; i < 2000 && (io.rd(0x610200) & 0x80000000); ++i) io.delay(100);
        say("channel started", 0x610200, io.rd(0x610200), io.rd(0x610020), io.rd(0x610024));
        TVKWake::faulted(io, say, 0x610200);
        io.wr(0x640000, 4 * words);

        bool attached = false;
        unsigned quiet = 0;
        for (unsigned i = 0; i < 20000 && quiet < 2000; ++i) { // up to 2 s; done after 200 ms of nothing
            const uint32_t events = io.rd(0x610020), pending = io.rd(0x610024) & 0x70;
            if (events & 0x001f0000) { // the channel refused something; say what and go on
                const uint32_t where = io.rd(0x610080), data = io.rd(0x610084);
                say("display error", where & 0xffc, where, data, events);
                io.wr(0x610020, 0x00010000);
                io.wr(0x610080, 0x90000000);
                quiet = 0;
            }
            if (pending) {
                const uint32_t stage = pending & (~pending + 1);
                io.wr(0x610024, stage);
                supervise(io, rom, wake, stage, attach, say);
                if (stage == 0x40) attached = true;
                quiet = 0;
            }
            if (io.rd(0x640004) == 4 * words && !pending) ++quiet;
            io.delay(100);
        }
        const uint32_t took = io.rd(0x640004);
        say("channel end", 0x640004, 4 * words, took, io.rd(0x610200));
        say("head in use", 0x610b1c, 0, io.rd(0x610b1c), io.rd(0x610b74));
        say("light", 0x61c084, io.rd(0x61c004), io.rd(0x61c030), io.rd(0x61c084));
        io.wr(0x001700, Push >> 16);
        for (unsigned i = 0; i < 128; ++i) io.wr(0x700000 + 4 * i, borrowed[i]);
        io.wr(0x001700, window);
        TVKWake::faulted(io, say, 0x001700);
        return took == 4 * words && attached;
    }
};

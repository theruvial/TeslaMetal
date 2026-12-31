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
#include "Post.h"

struct TVKRelight {
    struct Method { uint16_t method; uint32_t mirror; }; // the value in use is at mirror + 4
    enum : unsigned { Most = 64, Panel = 26, Page = 0x1000, Table = 0x4000 /* words: 64 KiB, up to the picture */ };
    // The list the channel reads. It stays in use after a wake: the accelerator adds its picture switches to it (Feed.h
    // there knows this place), because the command port does nothing on a chip that has been cold (2026-12-31 10:27: with
    // our table the list was taken and the screen was on, and going back to the port emptied it).
    static constexpr uint32_t Push = 0x02920000; // just past our table, below the arena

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
            // g84.c's own additions. 0x85c is the colour table's memory: with Night Shift on, 0x840 asked for a table and
            // nothing said where, and the engine refused the update (2026-12-31 09:16, bad state, code 0x0b).
            { 0x85c, 0x610c5c }, { 0x878, 0x610c50 }, { 0x89c, 0x610c68 }, { 0x910, 0x610c70 }, { 0x914, 0x610c78 },
        };
        unsigned n = 0;
        for (const Method &m : head) out[n++] = m;
        for (uint16_t i = 0; i < 3; ++i) out[n++] = { uint16_t(0x400 + i * 0x80), 0x610b58u + i * 8 }; // DACs
        for (uint16_t i = 0; i < 4; ++i) out[n++] = { uint16_t(0x600 + i * 0x40), 0x610794u + i * 8 }; // SORs: g94.c's place.
        // 0x610b70, where the older chips have them, holds noise here (2026-12-31 08:55: 0x600 and 0x640 refused).
        for (uint16_t i = 0; i < 3; ++i) out[n++] = { uint16_t(0x700 + i * 0x40), 0x610b80u + i * 8 }; // PIORs
        return n;
    }
    // The panel output's own registers: what its scripts and power sequencer use. Written back as they were.
    static uint32_t panelRegister(unsigned i) {
        static const uint32_t other[] = { 0x61c00c, 0x61c010, 0x61c014, 0x61c018, 0x61c01c,
                                          0x61c118, 0x61c11c, 0x61c198, 0x61c19c, 0x00e100 };
        return i < 16 ? 0x61c040 + 4 * i : other[i - 16];
    }
    uint32_t value[Most] = {}, panel[Panel] = {}; // members: kernel stacks are small
    uint32_t *table = nullptr, last = 0; // table: Table words from the caller, too big for the driver's object; last: the supervisor step seen last
    bool saved = false, attached = false;
    unsigned errors = 0;
    uint32_t settled = 0; // the script for the last supervisor step, 0 if the BIOS has none
    uint32_t list[128] = {};
    // What a replay (Replay.h) chooses. All zero is exactly what a wake does.
    unsigned route = 0;     // 0 every way in turn, 1 command port only, 2 list buffer only
    unsigned variant = 0;   // 0 every kind of memory object in turn, or 1..Kinds for that one
    uint32_t inst = ~0u;    // 0x610010 for this try; all ones: our own table
    bool every = false;     // log each method sent, not only after a refusal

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
        keepTable(io);
        say("core channel", 0x610200, io.rd(0x610200), io.rd(0x610300), io.rd(0x610010));
        uint32_t used = 0;
        for (uint32_t i = 0; table && i < Table; ++i) {
            used += table[i] != 0;
            if (table[i] == 0x636f7265) say("handle in the table", 4 * i, table[i], i + 1 < Table ? table[i + 1] : 0, 0);
        }
        say("table words in use", 0, used, 0, 0);
        TVKWake::faulted(io, say, 0x700000);
        saved = true;
    }

    // --- the video BIOS ---
    // A script of the panel output: the one run at start (khz 0), or the one run when it is attached to head 0 at this
    // pixel clock. Output type 3 is LVDS; 0x141 is head 0, link 0, output 0; setting 0 is 18-bit single link, which
    // this panel is. 0 if the BIOS has none.
    static uint32_t panelScript(const TVKRom &rom, uint32_t khz, unsigned step = 0) { // step 1: once the head is on
        const uint32_t entry = rom.bit('U');
        const uint32_t table = entry ? rom.r16(entry) : 0, version = rom.r8(table);
        if (!table || version < 0x20 || version > 0x22) return 0;
        const uint32_t header = rom.r8(table + 4);
        for (uint32_t i = 0; i < rom.r8(table + 3); ++i) {
            const uint32_t out = rom.r16(table + rom.r8(table + 1) + i * rom.r8(table + 2));
            if (!out || rom.r16(out) != 3 || (rom.r32(out + 2) & 0x141) != 0x141) continue;
            if (!khz) return rom.r16(out + 6);
            for (uint32_t j = 0; j < rom.r8(out + 5); ++j) {
                const uint32_t config = out + header + j * 6;
                if ((rom.r8(config) != 0 && rom.r8(config) != 0xff) || rom.r8(config + 1) != 0) continue;
                uint32_t clocks = rom.r16(config + 2 + 2 * step);
                for (unsigned k = 0; clocks && k < 16; ++k, clocks += 4)
                    if (khz / 10 >= rom.r16(clocks)) return rom.r16(clocks + 2);
            }
        }
        return 0;
    }
    // Before Wake.h writes the registers back: the chip is made ready the way a resume on Linux does it.
    template<class Io, class Say> static bool post(Io &io, const uint8_t *image, unsigned size, Say say) {
        const TVKRom rom{image, image ? size : 0};
        TVKScript<Io, Say> run{io, rom, say};
        return run.post(panelScript(rom, 0));
    }
    // The display's instance memory: the table where it looks up the memory a method names ("core", 636f7265), and the
    // objects themselves. It did not survive a sleep (2026-12-31 09:31: checksum c341e8ac going down, 327868ac after), so
    // 0x874 could not be read and the update was refused. Kept going down, and only what differs is put back.
    template<class Io> void keepTable(Io &io) {
        if (!table) return;
        const uint32_t window = io.rd(0x001700);
        io.wr(0x001700, 0);
        for (uint32_t i = 0; i < Table; ++i) table[i] = io.rd(0x700000 + 4 * i);
        io.wr(0x001700, window);
    }
    template<class Io, class Say> void putTable(Io &io, Say &say) {
        if (!table) return;
        const uint32_t window = io.rd(0x001700);
        io.wr(0x001700, 0);
        uint32_t changed = 0, wrong = 0;
        for (uint32_t i = 0; i < Table; ++i) {
            const uint32_t found = io.rd(0x700000 + 4 * i);
            if (found == table[i]) continue;
            io.wr(0x700000 + 4 * i, table[i]);
            const uint32_t now = io.rd(0x700000 + 4 * i);
            wrong += now != table[i];
            if (changed++ < 16) say("display table", 4 * i, table[i], found, now);
        }
        flush(io);
        io.wr(0x001700, window);
        say("display table put back", 0, changed, wrong, 0);
    }
    // A word for the accelerator, in the page after the list: who may talk to the display engine. Two drivers on one
    // channel would answer each other's steps, and the accelerator gives up for good on a switch that fails in between.
    enum : uint32_t { Word = Push + 0x1000, Free = 0 /* the command port, as after a start */, Busy = 0x79737562, Ready = 0x79646572 };
    template<class Io> static void tell(Io &io, uint32_t state) {
        const uint32_t window = io.rd(0x001700);
        io.wr(0x001700, Word >> 16);
        io.wr(0x700000 + (Word & 0xffff), state);
        flush(io);
        io.wr(0x001700, window);
    }
    // After a wake: the list only when it is in use, whichever way the screen came back.
    template<class Io> static uint32_t inUse(Io &io) {
        return io.rd(0x610204) == (Push >> 8 | 1) && (io.rd(0x610200) & 0x10) ? uint32_t(Ready) : uint32_t(Free);
    }
    template<class Io> static void flush(Io &io) { // to memory
        io.wr(0x070000, 1);
        for (unsigned i = 0; i < 2000 && (io.rd(0x070000) & 2); ++i) io.delay(1);
    }

    // --- a table of our own ---
    // The display looks up the memory a method names in a hash table at 0x610010. The firmware's "core" is in none (the
    // first 64 KiB hold 0x3fd1 used words and no such name, 2026-12-31 10:09), so once the chip has been cold the name
    // means nothing. nouveau makes a table, and so does this: core/ramht.c the hash, engine/disp/nv50.c the place and the
    // entry, engine/dma/usernv50.c the object. It covers all of the graphics memory, for reading and writing.
    enum : uint32_t { Own = 0x02910000 /* past the colour tables, below the arena; display.h knows it */,
                      Core = 0x636f7265, Object = 0x1000, Limit = 0x0fffffff };
    enum : unsigned { Kinds = 5 };
    // Flags of the object: 0x3d any use, 0x10000 graphics memory, 0x80000 read and write, bit 20 user, bits 22-28 the
    // memory kind. 7a is what nouveau gives a 32-bit tiled picture, 70 other tiled ones, 0 plain rows.
    static uint32_t kind(unsigned i) {
        static const uint32_t flags[Kinds] = { 0x1e89003d, 0x1e99003d, 0x1c09003d, 0x1c19003d, 0x0009003d };
        return flags[i];
    }
    static uint32_t slot(uint32_t handle) { // channel 0, 512 entries
        uint32_t hash = 0;
        for (; handle; handle >>= 9) hash ^= handle & 511;
        return hash;
    }
    template<class Io> static void ownTable(Io &io, uint32_t flags) { // with the channel off
        io.wr(0x001700, Own >> 16);
        const auto put = [&](uint32_t at, uint32_t value) {
            if (io.rd(0x700000 + at) != value) io.wr(0x700000 + at, value);
        };
        const uint32_t entry = slot(Core) * 8;
        for (uint32_t at = 0; at < 0x10000; at += 4)
            if (at != entry && at != entry + 4 && (at < Object || at >= Object + 24)) put(at, 0);
        put(Object, flags);
        put(Object + 4, Limit);
        put(Object + 8, 0);
        put(Object + 12, 0);
        put(Object + 16, 0);
        put(Object + 20, 0x00010000);
        put(entry, Core);
        put(entry + 4, Object << 10);
        flush(io);
        io.wr(0x610010, Own >> 8 | 9);
    }

    // --- the core channel ---
    template<class Io, class Say> void supervise(Io &io, const TVKRom &rom, const TVKWake &wake, uint32_t stage,
                                                 uint32_t attach, Say &say) {
        const uint32_t heads = io.rd(0x610030);
        say("supervisor", 0x610030, stage, heads, 0);
        if (stage == 0x20 && (heads & 0x200)) { // head 0's pixel clock, as it was
            io.wr(0x614100, 0x50000610);
            if (wake.was(0x614104) != ~0u) io.wr(0x614104, wake.was(0x614104));
            if (wake.was(0x614108) != ~0u) io.wr(0x614108, wake.was(0x614108));
        }
        if (stage == 0x20 && (heads & 0x80)) { // attach the panel
            TVKScript<Io, Say> run{io, rom, say};
            run.conditions = rom.r16(rom.bit('I') + 6);
            const bool ran = run.script(attach);
            say("panel script", attach, ran, 0, 0);
            const uint32_t divider = wake.was(0x614200), output = wake.was(0x614300);
            if (divider != ~0u) io.wr(0x614200, (io.rd(0x614200) & ~0xfu) | (divider & 0xf));
            if (output != ~0u) io.wr(0x614300, (io.rd(0x614300) & ~0x707u) | (output & 0x707));
        }
        if (stage == 0x40 && (heads & 0x80) && settled) { // nouveau's super_3_0: the panel's second script
            TVKScript<Io, Say> run{io, rom, say};
            run.conditions = rom.r16(rom.bit('I') + 6);
            const bool ran = run.script(settled);
            say("panel script", settled, ran, 0, 0);
        }
        TVKWake::faulted(io, say, 0x610030);
        io.wr(0x610030, 0x80000000); // done with this step
    }
    static const char *errorName(uint32_t type) { // nouveau nv50_disp_intr_error_type
        return type == 1 ? "display error: cannot read the list" : type == 2 ? "display error: trap"
             : type == 3 ? "display error: method refused, reserved" : type == 4 ? "display error: method refused, bad value"
             : type == 5 ? "display error: method refused, bad state" : type == 7 ? "display error: cannot read its memory"
             : "display error";
    }
    // Acknowledges whatever the engine is waiting on. True if there was anything.
    template<class Io, class Say> bool attend(Io &io, const TVKRom &rom, const TVKWake &wake, uint32_t attach,
                                              Say &say) {
        bool any = false;
        const uint32_t events = io.rd(0x610020);
        if (events & 0x001f0000) { // the channel refused something
            const uint32_t where = io.rd(0x610080), data = io.rd(0x610084);
            say(errorName(where >> 12 & 7), where & 0xffc, where, data, events);
            io.wr(0x610020, 0x00010000);
            io.wr(0x610080, 0x90000000);
            ++errors;
            any = true;
        }
        const uint32_t pending = io.rd(0x610024) & 0x70;
        if (pending) {
            const uint32_t stage = pending & (~pending + 1);
            io.wr(0x610024, stage);
            supervise(io, rom, wake, stage, attach, say);
            last = stage;
            if (stage == 0x40) attached = true;
            any = true;
        }
        return any;
    }
    // Done after 200 ms of nothing, but the last step comes later with the panel attached (more than 245 ms, 2026-12-31).
    // Nothing at all after a refusal: 20 ms, so that the next try comes soon.
    unsigned still() const { return errors && !last ? 200 : last == 0x10 || last == 0x20 ? 15000 : 2000; }
    // The start of nv50_disp_core_init: out of the two states a channel can be stuck in.
    template<class Io, class Say> static void wakeChannel(Io &io, Say &say) {
        uint32_t control = io.rd(0x610200);
        say("channel before", 0x610200, control, io.rd(0x610204), io.rd(0x640004));
        if ((control & 0x009f0000) == 0x00020000) io.wr(0x610200, control | 0x00800000);
        control = io.rd(0x610200);
        if ((control & 0x003f0000) == 0x00030000) io.wr(0x610200, control | 0x00600000);
    }
    // The list, as nouveau sends it: from a buffer the channel reads. True if the engine took it.
    template<class Io, class Say> bool fed(Io &io, const TVKRom &rom, const TVKWake &wake, uint32_t attach,
                                           unsigned words, Say &say) {
        wakeChannel(io, say);
        io.wr(0x610204, Push >> 8 | 1);
        io.wr(0x610208, 0x00010000);
        io.wr(0x61020c, 0);
        io.wr(0x610200, io.rd(0x610200) | 0x10);
        io.wr(0x640000, 0);
        io.wr(0x610200, 0x01000013);
        for (unsigned i = 0; i < 2000 && (io.rd(0x610200) & 0x80000000); ++i) {
            attend(io, rom, wake, attach, say);
            io.delay(100);
        }
        const uint32_t started = io.rd(0x610200);
        say("channel started", 0x610200, started, io.rd(0x610020), io.rd(0x610024));
        TVKWake::faulted(io, say, 0x610200);
        if (started & 0x80000000) return false;
        errors = 0;
        last = 0;
        io.wr(0x640000, 4 * words);
        unsigned quiet = 0;
        for (unsigned i = 0; i < 20000 && quiet < still() && errors < 8; ++i) { // up to 2 s
            if (attend(io, rom, wake, attach, say)) quiet = 0;
            else if (io.rd(0x640004) == 4 * words) ++quiet;
            io.delay(100);
        }
        say("channel end", 0x640004, 4 * words, io.rd(0x640004), io.rd(0x610200));
        return !errors && io.rd(0x640004) == 4 * words;
    }
    // nv50_disp_dmac_fini: leave no channel running and nothing pending.
    template<class Io> void stop(Io &io) {
        io.wr(0x610200, (io.rd(0x610200) & ~0x00001010u) | 0x00001000);
        io.wr(0x610200, io.rd(0x610200) & ~3u);
        for (unsigned i = 0; i < 2000 && (io.rd(0x610200) & 0x001e0000); ++i) io.delay(100);
        io.wr(0x610020, 0x001f0000);
    }
    // The other way in, the one the firmware and the screen driver use on this machine: one method at a time through
    // the command port (0x610300, nouveau PIO_CTRL; accelerator Flip.h shows it working here).
    template<class Io, class Say> bool poked(Io &io, const TVKRom &rom, const TVKWake &wake, uint32_t attach,
                                             unsigned words, Say &say) {
        errors = 0;
        last = 0;
        const uint32_t was = io.rd(0x610300);
        for (unsigned i = 0; i + 1 < words; i += 2) {
            const uint32_t method = list[i] & 0x1ffc;
            io.wr(0x610304, list[i + 1]);
            io.wr(0x610300, 0x80010001 | method);
            unsigned turns = 0;
            for (; turns < 4000 && (io.rd(0x610300) & 0x80000000); ++turns) {
                attend(io, rom, wake, attach, say);
                io.delay(25);
            }
            if (turns == 4000) {
                say("command port stuck", method, list[i + 1], io.rd(0x610300), io.rd(0x610200));
                return false;
            }
            attend(io, rom, wake, attach, say);
            if (errors >= 8) return false;
        }
        // The update's supervisor steps may still be coming. At most 4 s: an event that never clears must not hang her.
        for (unsigned quiet = 0, turns = 0; quiet < still() && turns < 40000; ++quiet, ++turns) {
            if (attend(io, rom, wake, attach, say)) quiet = 0;
            io.delay(100);
        }
        io.wr(0x610300, was & ~0x80000000u);
        return !errors;
    }
    // Attached in this very try, and the picture's memory is the one in use. No complaint alone proves nothing.
    template<class Io> bool shown(Io &io) const { return attached && io.rd(0x610a3c) == Core; }
    // True when the engine took the whole list and attached the head. Says everything it sees on the way.
    template<class Io, class Say> bool light(Io &io, const uint8_t *image, unsigned size, const TVKWake &wake, Say say) {
        if (!saved) return false;
        Method m[Most];
        const unsigned n = methods(m);
        uint32_t clock = ~0u;
        for (unsigned i = 0; i < n; ++i)
            if (m[i].method == 0x804) clock = value[i];
        const TVKRom rom{image, image ? size : 0};
        const uint32_t attach = clock == ~0u || !(clock & 0x3fffff) ? 0 : panelScript(rom, clock & 0x3fffff);
        say("panel script found", attach, clock, size, 0);
        if (!attach) return false; // nothing is touched without it
        settled = panelScript(rom, clock & 0x3fffff, 1);
        say("panel script at the end", settled, 0, 0, 0);
        saved = false;
        attached = false;
        putTable(io, say);

        for (unsigned i = 0; i < Panel; ++i) {
            const uint32_t at = panelRegister(i), found = io.rd(at);
            if (panel[i] != ~0u && found != panel[i]) io.wr(at, panel[i]);
            TVKWake::faulted(io, say, at);
            say("panel", at, panel[i], found, io.rd(at));
        }
        // The list goes to its page, reached through the register window.
        static_assert((Push & 0xffff) == 0, "the page starts a window");
        const uint32_t window = io.rd(0x001700);
        io.wr(0x001700, Push >> 16);
        unsigned words = 0;
        for (unsigned i = 0; i < n; ++i) {
            list[words++] = 1u << 18 | m[i].method;
            list[words++] = value[i] == ~0u ? 0 : value[i];
        }
        for (uint32_t off = 0x84; off <= 0x88; off += 4) { // no notifier: a cold engine could hold any address there
            list[words++] = 1u << 18 | off;
            list[words++] = 0;
        }
        list[words++] = 1u << 18 | 0x80; // update
        list[words++] = 0;
        unsigned wrong = 0;
        for (unsigned i = 0; i < words; ++i) io.wr(0x700000 + 4 * i, list[i]);
        flush(io);
        for (unsigned i = 0; i < words; ++i) wrong += io.rd(0x700000 + 4 * i) != list[i];
        say("list written", Push, words, wrong, 0);
        for (unsigned i = 0; every && i + 1 < words; i += 2) say("send", list[i] & 0x1ffc, list[i + 1], 0, 0);

        const uint32_t before = io.rd(0x610024); // nv50_disp_init, before the instance memory
        if (before & 0x100) {
            io.wr(0x610024, 0x100);
            io.wr(0x6194e8, io.rd(0x6194e8) & ~1u);
            for (unsigned i = 0; i < 2000 && (io.rd(0x6194e8) & 2); ++i) io.delay(1000);
        }
        say("vga off", 0x6194e8, before, io.rd(0x6194e8), 0);
        // The buffer, then the port, with each kind of memory object until the engine takes one.
        bool took = false;
        for (unsigned i = variant ? variant - 1 : 0; !took && i < (variant ? variant : unsigned(Kinds)); ++i) {
            stop(io);
            ownTable(io, kind(i));
            if (inst != ~0u) io.wr(0x610010, inst);
            say("our table", Own, kind(i), io.rd(0x610010), 0);
            io.wr(0x001700, Push >> 16); // the list again: the window was on the table
            if (route != 1) {
                attached = false;
                took = fed(io, rom, wake, attach, words, say) && shown(io);
                say("memory in use", 0x610a3c, attached, io.rd(0x610a3c), io.rd(0x610b1c));
                if (took) break; // and the channel stays on, reading its list
                stop(io);
            }
            if (route != 2) {
                wakeChannel(io, say);
                io.wr(0x610200, 1); // on, without a buffer
                attached = false;
                took = poked(io, rom, wake, attach, words, say) && shown(io);
                say("command port", 0x610200, errors, took, io.rd(0x610200));
                say("memory in use", 0x610a3c, attached, io.rd(0x610a3c), io.rd(0x610b1c));
            }
        }
        say("head in use", 0x610b1c, 0, io.rd(0x610b1c), io.rd(0x610798));
        say("light", 0x61c084, io.rd(0x61c004), io.rd(0x61c030), io.rd(0x61c084));
        const bool lit = took;
        if (!lit) stop(io); // leave nothing that could trouble the rest of the chip
        io.wr(0x001700, window);
        TVKWake::faulted(io, say, 0x001700);
        return lit;
    }
};

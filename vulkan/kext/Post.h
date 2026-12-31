// Runs the chip's own video BIOS scripts, as Linux nouveau does at every resume (MIT, v6.12: nvkm bios/init.c
// nvbios_post, then devinit nv50_devinit_init's first script of each output).
// Why (2026-12-31 08:27): after a real sleep the display refused every core channel method. These scripts are what
// powers the display engine up (instruction 0x69 on port 0x3c3 resets and clocks it), and nothing ran them.
// The scripts are read at run time from the chip's memory; no BIOS bytes are in the driver. Only the instructions this
// BIOS's scripts use are known; anything else stops that script and says so. Clocks the scripts set are the BIOS's
// boot values, and Wake.h writes the values from before the sleep over them afterwards.
// Pure apart from io, so the PC tests run it. SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

struct TVKRom {
    const uint8_t *p; unsigned size;
    uint32_t r8(uint32_t a) const { return a < size ? p[a] : 0; }
    uint32_t r16(uint32_t a) const { return r8(a) | r8(a + 1) << 8; }
    uint32_t r32(uint32_t a) const { return r16(a) | r16(a + 2) << 16; }
    // Where the entry of this letter keeps its data, or 0.
    uint32_t bit(char letter, uint32_t *length = nullptr) const {
        for (uint32_t a = 0; a + 12 < size; ++a) {
            if (r8(a) != 0xff || r8(a + 1) != 0xb8 || r32(a + 2) != 0x00544942) continue;
            for (uint32_t i = 0; i < r8(a + 10); ++i) {
                const uint32_t e = a + 12 + i * r8(a + 9);
                if (r8(e) != uint32_t(letter)) continue;
                if (length) *length = r16(e + 2);
                return r16(e + 4);
            }
            return 0;
        }
        return 0;
    }
};

// io: rd, wr (32-bit), rd8, wr8 (the VGA ports, one byte wide) and delay in microseconds.
template<class Io, class Say> struct TVKScript {
    Io &io; const TVKRom &rom; Say &say;
    bool skip = false;         // a condition failed: go on reading, touch nothing, until "resume"
    uint32_t conditions = 0;   // the table conditions are looked up in
    unsigned steps = 0;
    enum End { Failed, Done, Repeat };

    static uint32_t reg(uint32_t raw) { return raw & 0x00fffffc; } // top bits pick head, output, link: all 0 here
    uint32_t read(uint32_t a) { return io.rd(a); }
    void write(uint32_t a, uint32_t v) {
        if (skip) return;
        io.wr(a, v);
        const uint32_t bus = io.rd(0x001100);
        if (bus != ~0u && (bus & 8)) {
            say("FAULT", a, io.rd(0x009084), io.rd(0x009088), bus);
            io.wr(0x001100, 8);
        }
    }
    void mask(uint32_t a, uint32_t clear, uint32_t set) { if (!skip) write(a, (read(a) & ~clear) | set); }
    void wait(uint32_t us) {
        if (skip) return;
        for (; us > 1000; us -= 1000) io.delay(1000);
        io.delay(us);
    }
    bool met(uint32_t which) {
        const uint32_t e = conditions + which * 12;
        return conditions && (read(reg(rom.r32(e))) & rom.r32(e + 4)) == rom.r32(e + 8);
    }
    // nv50: the VGA ports are at 0x601000 + port.
    void port(uint32_t p, uint8_t v) { if (!skip) io.wr8(0x601000 + p, v); }
    uint8_t cr(uint8_t index) { if (skip) return 0; port(0x3d4, index); return io.rd8(0x6013d5); }
    void cr(uint8_t index, uint8_t v) { port(0x3d4, index); port(0x3d5, v); }

    // Powers the display engine down and up again. Also used alone by a replay (Replay.h).
    void reset(uint32_t at) {
        say("display engine reset", at, 0, 0, 0);
        mask(0x614100, 0xf0800000, 0x00800000);
        mask(0x00e18c, 0x00020000, 0x00020000);
        mask(0x614900, 0xf0800000, 0x00800000);
        mask(0x000200, 0x40000000, 0);
        wait(10000);
        mask(0x00e18c, 0x00020000, 0);
        mask(0x000200, 0x40000000, 0x40000000);
        write(0x614100, 0x00800018);
        write(0x614900, 0x00800018);
        wait(10000);
        write(0x614100, 0x10000018);
        write(0x614900, 0x10000018);
    }
    End run(uint32_t at, unsigned depth) {
        for (; at && at < rom.size; ) {
            if (++steps > 20000) break;
            const uint32_t op = rom.r8(at);
            switch (op) {
            case 0x71: return Done;
            case 0x36: return Repeat; // end of a repeated block
            case 0x38: skip = !skip; ++at; break;
            case 0x72: skip = false; ++at; break;
            case 0x8c: case 0x8d: ++at; break;
            case 0x8e: say("script GPIO reset left out", at, 0, 0, 0); ++at; break;
            case 0x33: { // repeat the block that follows
                const uint32_t count = rom.r8(at + 1);
                if (depth >= 6 || !count) return Failed;
                const uint32_t body = at + 2;
                uint32_t end = body;
                for (uint32_t i = 0; i < count; ++i) {
                    end = body;
                    if (block(end, depth + 1) != Repeat) return Failed;
                }
                at = end + 1;
                break;
            }
            case 0x5b:
                if (depth >= 6 || run(rom.r16(at + 1), depth + 1) != Done) return Failed;
                at += 3; break;
            case 0x56: { // wait for a condition, up to two seconds
                if (!skip) {
                    const uint32_t which = rom.r8(at + 1), tries = rom.r8(at + 2);
                    uint32_t turns = tries * 50 < 100 ? tries * 50 : 100;
                    bool ok = false;
                    while (turns-- && !(ok = met(which))) wait(20000);
                    if (!ok) { say("script condition never met", at, which, 0, 0); skip = true; }
                }
                at += 3; break;
            }
            case 0x75: if (!skip && !met(rom.r8(at + 1))) skip = true; at += 2; break;
            case 0x57: wait(rom.r16(at + 1) * 1000); at += 3; break;
            case 0x74: wait(rom.r16(at + 1)); at += 3; break;
            case 0x7a: write(reg(rom.r32(at + 1)), rom.r32(at + 5)); at += 9; break;
            case 0x6e: mask(reg(rom.r32(at + 1)), ~rom.r32(at + 5), rom.r32(at + 9)); at += 13; break;
            case 0x58: {
                uint32_t a = reg(rom.r32(at + 1));
                const uint32_t count = rom.r8(at + 5);
                at += 6;
                for (uint32_t i = 0; i < count; ++i, at += 4, a += 4) write(a, rom.r32(at));
                break;
            }
            case 0x5f: { // copy a masked, shifted register into another
                if (!skip) {
                    uint32_t data = read(reg(rom.r32(at + 1)));
                    const uint32_t shift = rom.r8(at + 5);
                    data = shift < 0x80 ? data >> (shift & 31) : data << ((0x100 - shift) & 31);
                    mask(reg(rom.r32(at + 14)), ~rom.r32(at + 18), (data & rom.r32(at + 6)) ^ rom.r32(at + 10));
                }
                at += 22; break;
            }
            case 0x69: { // an I/O port write; on 0x3c3 with data 1, nouveau first resets and powers the display
                const uint32_t p = rom.r16(at + 1), keep = rom.r8(at + 3), data = rom.r8(at + 4);
                if (p == 0x3c3 && data == 1 && !skip) reset(at);
                if (!skip) port(p, uint8_t((io.rd8(0x601000 + p) & keep) | data));
                at += 5; break;
            }
            case 0x53: cr(uint8_t(rom.r8(at + 1)), uint8_t(rom.r8(at + 2))); at += 3; break;
            case 0x52: {
                const uint8_t index = uint8_t(rom.r8(at + 1));
                cr(index, uint8_t((cr(index) & rom.r8(at + 2)) | rom.r8(at + 3)));
                at += 4; break;
            }
            case 0x51: {
                const uint8_t a0 = uint8_t(rom.r8(at + 1)), a1 = uint8_t(rom.r8(at + 2));
                uint8_t base = uint8_t(rom.r8(at + 3));
                const uint32_t count = rom.r8(at + 4);
                at += 5;
                const uint8_t old = cr(a0);
                for (uint32_t i = 0; i < count; ++i, ++at) { cr(a0, base++); cr(a1, uint8_t(rom.r8(at))); }
                cr(a0, old);
                break;
            }
            default:
                say("unknown script instruction", at, op, 0, 0);
                return Failed;
            }
        }
        say("script did not end", at, steps, 0, 0);
        return Failed;
    }
    // Like run, but leaves `at` on the instruction that ended the block.
    End block(uint32_t &at, unsigned depth) {
        for (;;) {
            const uint32_t op = rom.r8(at);
            if (op == 0x36) return Repeat;
            const uint32_t length = op == 0x6e ? 13 : op == 0x7a ? 9 : op == 0x74 || op == 0x57 ? 3 : 0;
            if (!length || depth >= 7) return Failed; // the blocks this BIOS repeats hold only these
            if (op == 0x6e) mask(reg(rom.r32(at + 1)), ~rom.r32(at + 5), rom.r32(at + 9));
            else if (op == 0x7a) write(reg(rom.r32(at + 1)), rom.r32(at + 5));
            else wait(rom.r16(at + 1) * (op == 0x57 ? 1000 : 1));
            at += length;
        }
    }
    // One script from a clean start.
    bool script(uint32_t at) {
        skip = false;
        steps = 0;
        return run(at, 0) == Done;
    }
    // Everything nouveau runs at a resume, in its order. panel is the panel output's first script, or 0.
    bool post(uint32_t panel) {
        uint32_t length = 0;
        const uint32_t init = rom.bit('I', &length);
        if (!init) { say("no start-up scripts", 0, 0, 0, 0); return false; }
        const uint32_t table = rom.r16(init);
        conditions = rom.r16(init + 6);
        bool all = true;
        for (uint32_t i = 0; table && i < 16 && rom.r16(table + 2 * i); ++i) {
            const uint32_t at = rom.r16(table + 2 * i);
            const bool ok = script(at);
            say("start-up script", at, i, ok, 0);
            all = all && ok;
        }
        const uint32_t late = length >= 16 ? rom.r16(init + 14) : 0;
        if (late) {
            const bool ok = script(late);
            say("late script", late, 0, ok, 0);
            all = all && ok;
        }
        if (panel) {
            const bool ok = script(panel);
            say("panel first script", panel, 0, ok, 0);
            all = all && ok;
        }
        return all;
    }
};

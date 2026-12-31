// What the chip holds before system sleep, compared with what it holds after.
// Why (2026-12-31): real sleep (the lid too) was blocked by this driver, and nobody knows which display registers
// the test Mac loses in it. This reads and never writes. The list is only registers our code already reads, plus the clocks
// and the panel's output that nouveau writes for this chip (gt215 devinit PLLs, nv50 SOR), so that a read cannot
// trip over an address that does not exist. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

static const uint32_t tvkSleepRegisters[] = {
    0x000000, 0x000200, 0x001100, 0x002500, 0x002600, 0x002604, 0x0032f4,  // identity, units on, bus fault, FIFO
    0x100e10, 0x100e14,                                                    // where the stolen memory is
    0x610010, 0x610a3c, 0x610a88, 0x610a94, 0x610acc, 0x610b1c, 0x610b24,  // the picture head 0 scans out
    0x614100, 0x614104, 0x614108, 0x614200, 0x614300,                      // head and output clocks
    0x61c004, 0x61c080, 0x61c084,                                          // panel output power and light
};
enum { TVKS_SLEEP_REGISTERS = sizeof tvkSleepRegisters / sizeof *tvkSleepRegisters };

struct TVKSleepRecord {
    uint32_t before[TVKS_SLEEP_REGISTERS];
    bool taken;
    template<class Read> void take(Read rd) {
        for (unsigned i = 0; i < TVKS_SLEEP_REGISTERS; ++i) before[i] = rd(tvkSleepRegisters[i]);
        taken = true;
    }
    // Calls say(address, before, after) for each difference and returns how many. One record, one comparison.
    template<class Read, class Say> unsigned changed(Read rd, Say say) {
        unsigned n = 0;
        for (unsigned i = 0; taken && i < TVKS_SLEEP_REGISTERS; ++i) {
            const uint32_t after = rd(tvkSleepRegisters[i]);
            if (after != before[i]) { say(tvkSleepRegisters[i], before[i], after); ++n; }
        }
        taken = false;
        return n;
    }
};

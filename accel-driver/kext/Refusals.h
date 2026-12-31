// How often each refused display control command came, without a line for every one.
// Why (2026-12-31): AGPM logs "Sensor read had err = 0xe00002c7" ten times a second from 17 ms
// after two commands we refuse. Logging each command once could not show which one repeats.
#pragma once
// Counts cmd in the first free or matching slot. Returns the count when it is worth a line
// (1, 10, 100, 1000, ...: at ten a second that is at once, then 1 s, 10 s, 100 s), else 0.
static inline unsigned tvkRefused(unsigned *command, unsigned *times, unsigned slots, unsigned cmd) {
    for (unsigned i = 0; cmd && i < slots; ++i) {
        unsigned seen = 0;
        if (!__atomic_compare_exchange_n(&command[i], &seen, cmd, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED) &&
            seen != cmd) continue;
        const unsigned count = __atomic_add_fetch(&times[i], 1u, __ATOMIC_RELAXED);
        unsigned ten = 1;
        while (ten < count && ten < 1000000000u) ten *= 10;
        return ten == count ? count : 0;
    }
    return 0; // command 0, or more kinds than slots
}

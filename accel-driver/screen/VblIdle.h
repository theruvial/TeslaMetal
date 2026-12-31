// SPDX-License-Identifier: MIT
// The software vblank timer woke a processor 60 times a second even while macOS had the interrupt off (found
// 2026-12-31). This decides when it may stop and who starts it again. Off unless tvkvblidle=1.
#pragma once

struct TVKVblIdle {
    bool on = false;          // the boot argument, read when macOS registers
    int running = 0;          // 1 while somebody owns the timer: it is waiting, or its call is running
    unsigned stops = 0;

    void begin(bool idleStops) {
        on = idleStops;
        __atomic_store_n(&running, 1, __ATOMIC_SEQ_CST);
    }
    void end() { __atomic_store_n(&running, 0, __ATOMIC_SEQ_CST); }

    // In the timer call, having seen the interrupt off. True: don't set the timer again.
    // The second look closes the gap where it is switched on between the first look and giving the timer up.
    bool mayStop(const int *enabled) {
        if (!on) return false;
        __atomic_store_n(&running, 0, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(enabled, __ATOMIC_SEQ_CST) && !__atomic_exchange_n(&running, 1, __ATOMIC_SEQ_CST))
            return false; // on again and nobody else has started it: carry on
        ++stops;
        return true;
    }
    // After switching the interrupt on. True: the caller sets the timer.
    bool mustStart() { return on && !__atomic_exchange_n(&running, 1, __ATOMIC_SEQ_CST); }
};

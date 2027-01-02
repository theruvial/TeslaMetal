// Waits for a delayed call that is already running, with the calls macOS lets every kext use.
// Why (2027-01-01): a timer must not read its object after the driver stopped. thread_call_cancel_wait does that, but macOS
// offers it to no kext of ours: the installer refused the screen driver ("could not find a kext which exports this symbol").
// One word holds both facts, so that stop() can never see a call between "due" and "running", or one that arms itself again.
// They are counts, not bits: one call can be on its way (off the queue, its first line not yet run) while the same
// call is queued again. With one "due" bit, cancelling the second forgot the first (review 2027-01-02).
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

class TVKFlight {
    // Low 16 bits: calls due, queued or on their way. Above them: calls running.
    enum : int { Due = 1, Running = 0x10000 };
    int state = 0;
public:
    void arm(thread_call_t call, uint64_t when) {
        __atomic_fetch_add(&state, Due, __ATOMIC_SEQ_CST); // before the call can begin
        // True: it was still queued and only got a new time, so there is no second call to count.
        if (thread_call_enter_delayed(call, when)) __atomic_fetch_sub(&state, Due, __ATOMIC_SEQ_CST);
    }
    void cancel(thread_call_t call) {
        if (call && thread_call_cancel(call)) __atomic_fetch_sub(&state, Due, __ATOMIC_SEQ_CST);
    }
    // False after two seconds: whoever stops us may hold what the call waits for, and a hang would be worse.
    bool finish(thread_call_t call) {
        for (int ms = 0; ms < 2000; ++ms) {
            cancel(call);
            if (!__atomic_load_n(&state, __ATOMIC_SEQ_CST)) return true;
            IOSleep(1);
        }
        return false;
    }
    // The first line of the call. Only for calls entered with arm(): it takes one from the due count.
    struct Run {
        TVKFlight &f;
        explicit Run(TVKFlight &flight) : f(flight) { __atomic_fetch_add(&f.state, Running - Due, __ATOMIC_SEQ_CST); }
        ~Run() { __atomic_fetch_sub(&f.state, Running, __ATOMIC_SEQ_CST); }
    };
};

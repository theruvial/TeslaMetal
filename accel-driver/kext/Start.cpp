// The kernel's side of Start.h: who is asking, what time it is, and the one lock. Off unless the boot argument
// tvkstartlog=1 is set, and only with the screen path at level 2. SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>
#include <sys/proc.h>
#include "../Gate.h"
#include "Display.h"
#include "Start.h"

static TVKStart state;
// Ours alone: no present path and no family call takes it.
static IOLock *startLock;

static unsigned long long startClock() {
    uint64_t at, ns;
    clock_get_uptime(&at);
    absolutetime_to_nanoseconds(at, &ns);
    return ns;
}

// Without the lock there is no log. The driver starts all the same.
void tvkStartReady() {
    if (tvkPipeLevel != 2) return;
    if (!startLock) startLock = IOLockAlloc();
    int wanted = 0;
    if (startLock && PE_parse_boot_argn("tvkstartlog", &wanted, sizeof wanted) && wanted == 1) tvkStartOn(&state);
}

// Called from places that are not per frame, or that cost one compare once WindowServer is known.
void tvkStartSee() {
    if (!__atomic_load_n(&state.on, __ATOMIC_ACQUIRE) || !tvkLive()) return;
    const int pid = proc_selfpid();
    if (pid <= 0 || pid == __atomic_load_n(&state.pid, __ATOMIC_RELAXED)) return;
    char name[33] = {};
    proc_selfname(name, sizeof name);
    if (!tvkEqual(name, "WindowServer")) return;
    IOLockLock(startLock);
    const int begun = tvkStartNew(&state, startClock(), pid);
    const unsigned number = state.start;
    IOLockUnlock(startLock);
    if (begun) IOLog("TVKAccel start %u: WindowServer pid %d\n", number, pid);
}

bool tvkStartLine(unsigned long long *site, unsigned most, unsigned *start, unsigned *number, unsigned *ms) {
    if (!__atomic_load_n(&state.began, __ATOMIC_RELAXED)) return false; // the usual case, one load
    return tvkStartMay(&state, startClock(), site, most, start, number, ms) != 0;
}

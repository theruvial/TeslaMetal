// When the framebuffer answer of tvkscan=1 is withdrawn again (2026-12-30). A wrong answer can leave WindowServer
// restarting or a screen that no picture reaches, and nobody may be there to take the boot argument out.
// No I/O, so the PC tests run the same code the kext runs. SPDX-License-Identifier: GPL-3.0-only
#pragma once

#define TVK_MINUTE 60000000000ull // ns: two WindowServer restarts inside this end it
#define TVK_OWED 20000000000ull   // ns: the longest a picture may be owed to the panel

struct TVKFallback {
    int pid[3];               // the last WindowServers, newest first
    unsigned long long at[3]; // when each was first seen, ns
    unsigned long long owed;  // since when a picture has been owed, 0 when none is
};

// True when this is the second restart within a minute. The same process asking again is not a restart.
static inline bool tvkServerStarted(TVKFallback &f, int pid, unsigned long long now) {
    if (pid == f.pid[0]) return false;
    for (int i = 2; i; --i) {
        f.pid[i] = f.pid[i - 1];
        f.at[i] = f.at[i - 1];
    }
    f.pid[0] = pid;
    f.at[0] = now;
    return f.pid[2] && now - f.at[2] <= TVK_MINUTE;
}

static inline bool tvkOverdue(const TVKFallback &f, unsigned long long now) {
    return f.owed && now - f.owed >= TVK_OWED;
}

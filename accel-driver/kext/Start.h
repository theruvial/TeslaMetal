// The start log (2026-12-30): macOS asks how the screen works only while WindowServer starts, and most of those
// questions went to Apple's base class without a line in any log. A round of one-question trials armed afterwards
// (07:42) found nothing asking. This is the bookkeeping only: no I/O, times in nanoseconds are passed in, so the PC
// tests run it. Plain C as well, the test tool may include it. SPDX-License-Identifier: GPL-3.0-only
#pragma once

#define TVK_START_SPAN 20000000000ull // a start was over within 11 s on 2026-12-30 (08:08:22 to 08:08:33)
enum {
    TVK_START_LINES = 300, // per start
    TVK_START_MOST = 8,    // starts logged, until armed again: early.sh alone restarts WindowServer several times
    TVK_START_PIDS = 8     // remembered, so a dying WindowServer's last calls don't count as another start
};

struct TVKStart {
    unsigned long long began; // 0 while no start is being logged
    unsigned start, lines, left;
    int on, pid, next;
    int seen[TVK_START_PIDS];
};

static inline void tvkStartOn(struct TVKStart *s) {
    s->left = TVK_START_MOST;
    __atomic_store_n(&s->on, 1, __ATOMIC_RELEASE);
}

static inline int tvkStartKnown(const struct TVKStart *s, int pid) {
    for (int i = 0; i < TVK_START_PIDS; ++i)
        if (s->seen[i] == pid) return 1;
    return 0;
}

static inline void tvkStartRemember(struct TVKStart *s, int pid) {
    s->seen[s->next] = pid;
    s->next = (s->next + 1) % TVK_START_PIDS;
}

// The caller holds the start lock and has seen that pid is a WindowServer. 1 if this is a new start.
static inline int tvkStartNew(struct TVKStart *s, unsigned long long now, int pid) {
    if (tvkStartKnown(s, pid)) return 0;
    tvkStartRemember(s, pid);
    __atomic_store_n(&s->pid, pid, __ATOMIC_RELAXED);
    __atomic_store_n(&s->lines, 0u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s->start, 1u, __ATOMIC_RELAXED);
    const int log = s->left != 0;
    if (log) --s->left;
    __atomic_store_n(&s->began, log ? now | 1 : 0, __ATOMIC_RELEASE);
    return 1;
}

// May this place write a line now? No lock: the present paths come through here. site belongs to one place in the
// code and holds the start it last counted in (high half) and its lines in that start (low half). A race costs or
// loses a line.
static inline int tvkStartMay(struct TVKStart *s, unsigned long long now, unsigned long long *site, unsigned most,
                              unsigned *start, unsigned *number, unsigned *ms) {
    unsigned long long began = __atomic_load_n(&s->began, __ATOMIC_ACQUIRE);
    if (!began) return 0;
    const unsigned long long gone = now > began ? now - began : 0;
    if (gone >= TVK_START_SPAN) {
        __atomic_compare_exchange_n(&s->began, &began, 0ull, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        return 0;
    }
    const unsigned current = __atomic_load_n(&s->start, __ATOMIC_RELAXED);
    if (__atomic_load_n(site, __ATOMIC_RELAXED) >> 32 != current)
        __atomic_store_n(site, (unsigned long long)current << 32, __ATOMIC_RELAXED);
    if ((unsigned)__atomic_fetch_add(site, 1ull, __ATOMIC_RELAXED) >= most) return 0;
    const unsigned line = __atomic_fetch_add(&s->lines, 1u, __ATOMIC_RELAXED);
    if (line >= TVK_START_LINES) return 0;
    *start = current;
    *number = line + 1;
    *ms = (unsigned)(gone / 1000000);
    return 1;
}

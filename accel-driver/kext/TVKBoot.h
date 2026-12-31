// tvkboot=1 (2026-12-30): the kexts put the desktop on our driver before WindowServer starts, so it starts once.
// Only the decisions, no I/O: times are passed in, in nanoseconds, and the PC tests run what the kexts run.
// Only TVKAccel has it. TVKGPU (MIT) reads the finished answer, one number. SPDX-License-Identifier: GPL-3.0-only
#pragma once

enum TVKWay {
    TVKWayNone,     // no tvkboot=1, or the kill switch: nothing of this file happens
    TVKWayScript,   // tvkscript=1 beats tvkboot=1
    TVKWayDirect,
    TVKWayFellBack  // too many bad starts in a row
};
enum { TVK_BAD_STARTS = 2, TVK_LOOP_STARTS = 3 };
#define TVK_LOOP_SPAN 120000000000ull // three starts inside it are let pass, the fourth switches the desktop off
#define TVK_GOOD_AFTER 60000000000ull // one WindowServer this long on our driver makes a good start

static inline enum TVKWay tvkBootWay(int boot, int script, int off, unsigned bad) {
    if (off || boot != 1) return TVKWayNone;
    if (script == 1) return TVKWayScript;
    return bad >= TVK_BAD_STARTS ? TVKWayFellBack : TVKWayDirect;
}

// The count is raised before the screen is touched, so a panic counts too. A good start sets it to 0.
static inline unsigned tvkBadRead(const void *bytes, unsigned length) { // anything but our one byte is no count
    return bytes && length == 1 ? *(const unsigned char *)bytes : 0;
}
static inline unsigned char tvkBadRaise(unsigned bad) { return (unsigned char)(bad < 255 ? bad + 1 : 255); }

// The WindowServers that opened the accelerator, newest first. The caller holds a lock.
struct TVKLoop {
    int pid[TVK_LOOP_STARTS + 1];
    unsigned long long at[TVK_LOOP_STARTS + 1];
    int tripped; // once a boot: what root switches on by hand afterwards stays on
};
// 1 when this one is a start too many. A dying WindowServer's last calls are not another start.
static inline int tvkLoopSaw(struct TVKLoop *l, int pid, unsigned long long now) {
    if (pid <= 0) return 0;
    for (int i = 0; i <= TVK_LOOP_STARTS; ++i)
        if (l->pid[i] == pid) return 0;
    for (int i = TVK_LOOP_STARTS; i; --i) {
        l->pid[i] = l->pid[i - 1];
        l->at[i] = l->at[i - 1];
    }
    l->pid[0] = pid;
    l->at[0] = now;
    if (l->tripped || !l->pid[TVK_LOOP_STARTS] || now - l->at[TVK_LOOP_STARTS] > TVK_LOOP_SPAN) return 0;
    return l->tripped = 1;
}
static inline int tvkGoodStart(const struct TVKLoop *l, int pid, unsigned long long now) {
    return !l->tripped && pid > 0 && l->pid[0] == pid && now - l->at[0] >= TVK_GOOD_AFTER;
}

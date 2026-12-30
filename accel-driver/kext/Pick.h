// Which of WindowServer's screen-sized pictures belongs on the screen. No I/O, so
// the PC tests run the same code the kext runs.
// Why: on 2026-12-29 the kext kept the picture it found at the login screen. After
// the login the display stayed there while the desktop ran in another picture.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

enum { TVK_PICTURES = 8, TVK_LIVELY = 3 }; // a screenshot never changes, so three changes mean a live picture

struct TVKPick {
    unsigned current; // surface number, 0 for none
    bool shown;       // some picture was current before
    unsigned id[TVK_PICTURES], changes[TVK_PICTURES];
    unsigned long long hash[TVK_PICTURES];
};

// Takes this round's pictures (number and a hash of sampled points) and returns
// the number to show, 0 for none. Stays with the current one while it changes.
// Once a picture was shown, a new one must change before it is taken: it starts
// empty, and the display flashed black with every screenshot (2026-12-29).
static inline unsigned tvkPick(struct TVKPick *p, const unsigned *id, const unsigned long long *hash, unsigned n) {
    struct TVKPick now = {};
    now.shown = p->shown;
    if (n > TVK_PICTURES) n = TVK_PICTURES;
    bool present = false, alive = false;
    for (unsigned i = 0; i < n; ++i) {
        now.id[i] = id[i];
        now.hash[i] = hash[i];
        for (unsigned k = 0; k < TVK_PICTURES; ++k)
            if (p->id[k] == id[i] && id[i]) {
                now.changes[i] = p->changes[k] + (p->hash[k] != hash[i]);
                if (id[i] == p->current) alive = p->hash[k] != hash[i];
            }
        if (id[i] == p->current && id[i]) present = true;
    }
    now.current = present ? p->current : 0;
    if (alive) {
        for (unsigned i = 0; i < n; ++i) now.changes[i] = 0;
    } else {
        unsigned best = n;
        for (unsigned i = 0; i < n; ++i)
            if (id[i] != now.current && (best == n || now.changes[i] > now.changes[best])) best = i;
        // Without a current picture take the liveliest, the lowest number first.
        if (best < n && (!present || now.changes[best] >= TVK_LIVELY) &&
            (present || !p->shown || now.changes[best])) {
            now.current = id[best];
            now.shown = true;
            for (unsigned i = 0; i < n; ++i) now.changes[i] = 0;
        }
    }
    *p = now;
    return now.current;
}

// Which of three frame buffers may be written: not the newest and not the one being read (either may be -1).
// No I/O, so the PC tests run the same code the kext runs. SPDX-License-Identifier: GPL-3.0-only
#pragma once
static inline int tvkSpare(int latest, int reading) {
    int at = 0;
    while (at == latest || at == reading) ++at;
    return at;
}

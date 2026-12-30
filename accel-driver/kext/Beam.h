// When a copy to the panel may start without showing half of two pictures (2026-12-30: a window was seen to flash; the copy
// started anywhere in the refresh). The copy runs top to bottom about four times faster than the panel reads, so it must
// not catch up with the line being read. Register meaning from nouveau's nv50_head_state and nv50_head_rgpos (MIT).
// No I/O, so the PC tests run the same code the kext runs. SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The picture row the panel reads at a raster line, or rows and more while it is between two pictures.
static inline unsigned tvkBeamRow(unsigned line, unsigned blankEnd, unsigned total) {
    const unsigned first = blankEnd + 1;
    return line >= first ? line - first : line + total - first;
}

// Whether copying rows first to last may start now. Before the first row the copy stays ahead. From row p inside the
// range it would catch up at first + (p - first) / (1 - its share of a refresh), a share of 0.15 or more: past the end from 85% on.
static inline bool tvkBeamClear(unsigned row, unsigned first, unsigned last) {
    return row < first || row >= first + (last - first + 1) * 85 / 100;
}

// Watches one copy against the panel's reading (2026-12-30: breaks still showed although every copy started in time).
// Within one refresh the copy must stay on one side of the line being read. A change of side shows half of two pictures.
struct TVKScan {
    bool seen, ahead;
    unsigned torn; // the picture row where the copy and the panel met, plus 1
    void at(unsigned y, unsigned row, unsigned rows) {
        if (row >= rows) { seen = false; return; } // between two pictures
        const bool now = y > row;
        if (seen && now != ahead) torn = y + 1;
        seen = true;
        ahead = now;
    }
};

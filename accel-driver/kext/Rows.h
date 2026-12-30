// SPDX-License-Identifier: GPL-3.0-only
// Compare one captured row, never a sample or a second read of a live surface.
// Caller validates both extents and supplies (height + 1) packed rows.
#pragma once

static inline bool tvkSameRow(const unsigned char *a, const unsigned char *b, unsigned bytes) {
    while (bytes >= 8) {
        unsigned long long x, y;
        __builtin_memcpy(&x, a, 8);
        __builtin_memcpy(&y, b, 8);
        if (x != y) return false;
        bytes -= 8;
        a += 8;
        b += 8;
    }
    for (unsigned i = 0; i < bytes; ++i)
        if (a[i] != b[i]) return false;
    return true;
}

template<class Read>
static bool tvkRows(Read read, unsigned char *screen, unsigned pitch, unsigned bytes,
                    unsigned height, unsigned char *cache, bool valid, unsigned &written) {
    unsigned char *row = cache + height * bytes;
    for (unsigned y = 0; y < height; ++y) {
        if (!read(y, row)) return false;
        unsigned char *old = cache + y * bytes;
        if (valid && tvkSameRow(old, row, bytes)) continue;
        __builtin_memcpy(screen + y * pitch, row, bytes);
        __builtin_memcpy(old, row, bytes);
        ++written;
    }
    return true;
}

// The chip's colour table: macOS's gamma table turned into what the display engine reads, and the methods that show it.
// Why (2026-12-31): our screen driver accepted and dropped the tables, so colour calibration and tints did nothing on the test Mac.
// Pure apart from the Io calls, so tests run it on the PC. Facts from nouveau (MIT): cl827d.h the methods 0x840, 0x844 and
// 0x85c, head507d.c the entry layout (257 entries of four 16-bit words, 11 bits shifted up by 3, the last one twice),
// g84.c where the armed methods can be read back (one word above the address listed there).
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

enum {
    TVK_LUT_ENTRIES = 257, TVK_LUT_WORDS = TVK_LUT_ENTRIES * 4, TVK_LUT_BYTES = TVK_LUT_WORDS * 2,
    TVK_LUT_WIDTH = 11, // bits asked of macOS (IOFBGammaWidth), what the chip's table holds
    // Two places, so the table on the screen is never written. Stolen memory, just past the four present pictures
    // (0x1000000 + 4 * 0x640000) and below the chip driver's arena at 0x4000000. TVKGPU's display.h allows only these.
    TVK_LUT_PLACE = 0x2900000, TVK_LUT_STEP = 0x1000,
};
enum TVKColourKind { TVK_COLOUR_IGNORE, TVK_COLOUR_NEUTRAL, TVK_COLOUR_TABLE };

// data: red, then green, then blue, 256 values each, right aligned; bytes up to 8 bits, words above.
// An all-black table is ignored: IOFramebuffer sends one when its user closes it, and the screen would stay black.
static inline TVKColourKind tvkColourBuild(const void *data, unsigned channels, unsigned count, unsigned width, uint16_t *out) {
    if (!data || !out || channels != 3 || count != 256 || width < 8 || width > 14) return TVK_COLOUR_IGNORE;
    const uint32_t full = (1u << width) - 1;
    bool black = true, neutral = true;
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) {
            const unsigned at = c * 256 + i;
            uint32_t v = width > 8 ? static_cast<const uint16_t *>(data)[at] : static_cast<const uint8_t *>(data)[at];
            if (v > full) v = full;
            v = (v * 2047 + full / 2) / full;
            if (v) black = false;
            const uint32_t same = (i * 257) >> 5; // macOS's straight line, cut to 11 bits
            if (v > same + 1 || v + 1 < same) neutral = false;
            out[i * 4 + c] = uint16_t(v << 3);
        }
    for (unsigned i = 0; i < 256; ++i) out[i * 4 + 3] = 0;
    for (unsigned c = 0; c < 4; ++c) out[256 * 4 + c] = out[255 * 4 + c];
    return black ? TVK_COLOUR_IGNORE : neutral ? TVK_COLOUR_NEUTRAL : TVK_COLOUR_TABLE;
}

struct TVKColourHead {
    enum : uint32_t { Lut = 0x840, LutAt = 0x844, LutMemory = 0x85c, Update = 0x80,
        On = 0xc0000000u /* enabled, the mode for 32-bit pictures */, Core = 0x636f7265 /* the firmware's memory object */,
        ArmedLut = 0x610a28, ArmedMemory = 0x610c60 };
    // at: where the table lies in stolen memory, 0 for no table (the picture goes out as it is, as the firmware left it).
    // Io has send(method, value) and rd(address). True once the screen has taken it.
    template<class Io, class Wait> static bool show(Io &io, uint32_t at, Wait wait) {
        const uint32_t lut = at ? On : 0, memory = at ? Core : 0;
        bool sent = io.send(Lut, lut);
        if (at) sent = sent && io.send(LutAt, at >> 8);
        sent = sent && io.send(LutMemory, memory) && io.send(Update, 0);
        if (!sent) return false;
        for (unsigned i = 0; i < 4000; ++i) { // 100 ms
            if (io.rd(ArmedLut) == lut && io.rd(ArmedMemory) == memory) return true;
            wait();
        }
        return false;
    }
};

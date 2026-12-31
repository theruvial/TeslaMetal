// Host checks of kext/Colour.h. Returns 0, or the line that failed.
#include "Colour.h"
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static uint16_t words[768], out[TVK_LUT_WORDS];
static uint8_t bytes[768];

struct Screen {
    mutable uint32_t methods[8], values[8], count, lut, memory, fail;
    bool send(uint32_t m, uint32_t v) const {
        if (m == fail) return false;
        methods[count] = m; values[count] = v; ++count;
        if (m == 0x80) for (unsigned i = 0; i < count; ++i) {
            if (methods[i] == 0x840) lut = values[i];
            if (methods[i] == 0x85c) memory = values[i];
        }
        return true;
    }
    uint32_t rd(uint32_t a) const { return a == 0x610a28 ? lut : a == 0x610c60 ? memory : ~0u; }
};

extern "C" __declspec(dllexport) int check() {
    // macOS's straight line at 11 bits is neutral, and lands in the chip's layout.
    for (unsigned c = 0; c < 3; ++c) for (unsigned i = 0; i < 256; ++i) words[c * 256 + i] = uint16_t((i * 257) >> 5);
    CHECK(tvkColourBuild(words, 3, 256, 11, out) == TVK_COLOUR_NEUTRAL);
    CHECK(out[0] == 0 && out[255 * 4] == 2047 << 3 && out[256 * 4] == 2047 << 3 && out[3] == 0);

    // Channels are planar in, interleaved out: a warm tint keeps red and lowers blue.
    for (unsigned i = 0; i < 256; ++i) words[512 + i] = uint16_t(((i * 257) >> 5) / 2);
    CHECK(tvkColourBuild(words, 3, 256, 11, out) == TVK_COLOUR_TABLE);
    CHECK(out[255 * 4] == 2047 << 3 && out[255 * 4 + 1] == 2047 << 3 && out[255 * 4 + 2] == 1023 << 3);
    CHECK(out[256 * 4 + 2] == out[255 * 4 + 2]);

    // 8-bit tables fill the same range.
    for (unsigned c = 0; c < 3; ++c) for (unsigned i = 0; i < 256; ++i) bytes[c * 256 + i] = uint8_t(i);
    CHECK(tvkColourBuild(bytes, 3, 256, 8, out) == TVK_COLOUR_NEUTRAL);
    CHECK(out[255 * 4] == 2047 << 3);

    // Refused shapes and the black table IOFramebuffer sends when it is closed.
    CHECK(tvkColourBuild(nullptr, 3, 256, 8, out) == TVK_COLOUR_IGNORE);
    CHECK(tvkColourBuild(bytes, 1, 256, 8, out) == TVK_COLOUR_IGNORE);
    CHECK(tvkColourBuild(bytes, 3, 1024, 8, out) == TVK_COLOUR_IGNORE);
    CHECK(tvkColourBuild(words, 3, 256, 16, out) == TVK_COLOUR_IGNORE);
    for (unsigned i = 0; i < 768; ++i) bytes[i] = 0;
    CHECK(tvkColourBuild(bytes, 3, 256, 8, out) == TVK_COLOUR_IGNORE);

    static Screen s;
    const auto wait = [] {};
    CHECK(TVKColourHead::show(s, TVK_LUT_PLACE, wait));
    CHECK(s.count == 4 && s.methods[0] == 0x840 && s.values[0] == 0xc0000000u);
    CHECK(s.methods[1] == 0x844 && s.values[1] == TVK_LUT_PLACE >> 8);
    CHECK(s.methods[2] == 0x85c && s.values[2] == 0x636f7265 && s.methods[3] == 0x80);
    s.count = 0;
    CHECK(TVKColourHead::show(s, 0, wait)); // off: table and memory both zero, as the firmware had it
    CHECK(s.count == 3 && s.values[0] == 0 && s.values[1] == 0 && s.lut == 0 && s.memory == 0);
    s.count = 0; s.fail = 0x85c;
    CHECK(!TVKColourHead::show(s, TVK_LUT_PLACE, wait) && s.count == 2); // nothing committed after a refused method
    return 0;
}

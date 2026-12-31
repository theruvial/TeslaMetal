#include "Follow.h"
#include "Colour.h"
extern "C" int _fltused = 0;
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static float line[256], warm[256];
static uint16_t words[TVK_FOLLOW_WORDS], lut[TVK_LUT_WORDS];
static TVKColourKind build() { return tvkColourBuild(words, 3, 256, 14, lut); }

extern "C" __declspec(dllexport) int check() {
    for (int i = 0; i < 256; ++i) { line[i] = float(i) / 255; warm[i] = line[i] * 0.6f; }
    // macOS's plain table must count as "no table", or the chip gets one for nothing.
    CHECK(tvkFollowTable(line, line, line, 256, words) && build() == TVK_COLOUR_NEUTRAL);
    const float plain[2] = { 0, 1 };
    CHECK(tvkFollowTable(plain, plain, plain, 2, words) && build() == TVK_COLOUR_NEUTRAL);
    CHECK(words[0] == 0 && words[255] == 16383 && words[767] == 16383);
    CHECK(tvkFollowTable(line, line, warm, 256, words) && build() == TVK_COLOUR_TABLE);
    CHECK(lut[255 * 4] == 2047 << 3 && lut[255 * 4 + 2] == 1228 << 3);
    CHECK(!tvkFollowTable(line, line, line, 1, words) && !tvkFollowTable(line, nullptr, line, 256, words));
    const float odd[2] = { -1, 7 };
    CHECK(tvkFollowTable(odd, odd, odd, 2, words) && words[0] == 0 && words[255] == 16383);
    return 0;
}

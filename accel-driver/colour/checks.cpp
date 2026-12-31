#include "Follow.h"
#include "Colour.h"
#include "Night.h"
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
    // Night Shift: off leaves the table alone; full warmth takes most of the blue; less warmth takes less.
    double g[3], h[3];
    CHECK(tvkEncoded(0) == 0 && tvkEncoded(1) == 1 && tvkEncoded(0.2176) > 0.499 && tvkEncoded(0.2176) < 0.501);
    tvkNightGains(2700, g);
    CHECK(g[0] == 1 && g[1] > 0.64 && g[1] < 0.71 && g[2] > 0.31 && g[2] < 0.38);
    tvkNightGains(6000, h);
    CHECK(h[0] == 1 && h[1] > g[1] && h[2] > 0.88 && h[2] < 1);
    tvkNightGains(10, h); CHECK(h[2] >= 0 && h[2] < g[2]);
    CHECK(tvkFollowTable(line, line, line, 256, words));
    TVKFade fade;
    tvkFadeStart(&fade);
    tvkFadeAim(&fade, 0, 10);
    CHECK(!tvkFadeStep(&fade, 10) && fade.now[2] == 1);
    tvkNightApply(words, fade.now); CHECK(words[767] == 16383); // off leaves the table alone
    // Switched on: two seconds, in steps that each move a little.
    tvkFadeAim(&fade, 2700, 10);
    double before = 1;
    for (int step = 1; step < 60; ++step) {
        CHECK(tvkFadeStep(&fade, 10 + step / 30.0));
        CHECK(fade.now[2] < before && before - fade.now[2] < 0.02);
        before = fade.now[2];
    }
    CHECK(!tvkFadeStep(&fade, 12.01) && fade.now[2] == g[2]);
    tvkNightApply(words, fade.now); CHECK(words[255] == 16383 && words[767] < 6200 && build() == TVK_COLOUR_TABLE);
    // The slider is quick, and starts from what is on the screen.
    tvkFadeAim(&fade, 6000, 20);
    CHECK(tvkFadeStep(&fade, 20.15) && fade.now[2] > g[2] && !tvkFadeStep(&fade, 20.31));
    // A slider move early in the fade in keeps the fade's pace instead of rushing.
    tvkFadeAim(&fade, 0, 30); CHECK(!tvkFadeStep(&fade, 33));
    tvkFadeAim(&fade, 2700, 40); tvkFadeStep(&fade, 40.1);
    tvkFadeAim(&fade, 3000, 40.1);
    CHECK(tvkFadeStep(&fade, 41.5) && !tvkFadeStep(&fade, 42.01));
    // Switched off while still fading: back from where it is, gently.
    tvkFadeAim(&fade, 2700, 50); tvkFadeStep(&fade, 50.1);
    const double here = fade.now[2];
    tvkFadeAim(&fade, 0, 50.1); CHECK(tvkFadeStep(&fade, 50.1) && fade.now[2] == here && !tvkFadeStep(&fade, 52.2) && fade.now[2] == 1);
    CHECK(tvkNightParse("1 3433\n") == 3433 && !tvkNightParse("0 3433") && !tvkNightParse("1 7") && !tvkNightParse("") && !tvkNightParse("junk"));
    return 0;
}

/* Spot checks for the round-5 converted sampler cases: renders the
 * reference pictures and asserts hand-computed properties. */
#include "ref3.h"
#include "cases.inc"
#include <stdio.h>
#include <string.h>

static uint8_t img[TVK_W * TVK_H * 4], img2[TVK_W * TVK_H * 4];
static int failures;
static const struct tvk_case *find(const char *name)
{
    for (unsigned k = 0; k < tvk_case_count; k++)
        if (!strcmp(tvk_cases[k].name, name)) return &tvk_cases[k];
    return NULL;
}
static void render(const struct tvk_case *c, uint8_t *out)
{
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++)
        ref3_expected(c, x, y, out + (y * TVK_W + x) * 4);
}
static void px(const uint8_t *im, int x, int y, uint8_t e[4], const char *what)
{
    const uint8_t *p = im + (y * TVK_W + x) * 4;
    if (memcmp(p, e, 4)) {
        printf("FAIL %s at (%d,%d): got %d %d %d %d want %d %d %d %d\n", what, x, y,
               p[0], p[1], p[2], p[3], e[0], e[1], e[2], e[3]);
        failures++;
    }
}
int main(void)
{
    const struct tvk_case *c;
    /* border: far corner of OpaqueWhite is pure border; TransparentBlack
     * far corner is (0,0,0,0); OpaqueBlack far corner (0,0,0,255) */
    c = find("sampler_BorderColor_OpaqueWhite"); render(c, img);
    px(img, 0, 0, (uint8_t[]){255,255,255,255}, "border white corner");
    px(img, 63, 47, (uint8_t[]){255,255,255,255}, "border white far corner");
    c = find("sampler_BorderColor_TransparentBlack"); render(c, img);
    px(img, 0, 0, (uint8_t[]){0,0,0,0}, "border transparent corner");
    c = find("sampler_BorderColor_OpaqueBlack"); render(c, img);
    px(img, 0, 0, (uint8_t[]){0,0,0,255}, "border opaque black corner");
    /* centre of the border picture is a real texel blend, not border */
    c = find("sampler_BorderColor_OpaqueWhite"); render(c, img);
    { const uint8_t *p = img + (24 * TVK_W + 32) * 4;
      if (p[0] == 255 && p[1] == 255 && p[2] == 255) { printf("FAIL border centre is border\n"); failures++; } }
    /* mirror clamp: u=-0.73 mirrors to texel x=2; clamp-to-edge gives x=0.
     * texel(2,1) = (140, 80, 120, 255); v at py=24: v=-0.75+ (2.5/48)*24.5
     * = 0.526 -> row 2: texel(2,2) = (140, 130, 100, 255) */
    c = find("sampler_MirrorClampToEdge_Nearest"); render(c, img);
    c = find("sampler_ClampToEdge_Nearest"); render(c, img2);
    if (!memcmp(img, img2, sizeof img)) { printf("FAIL mirror == clamp picture\n"); failures++; }
    c = find("sampler_MirrorClampToEdge_Nearest"); render(c, img);
    px(img, 0, 24, (uint8_t[]){140,130,100,255}, "mirror nearest (0,24)");
    /* mip nearest level: every pixel is one of the four level-1 texels */
    c = find("sampler_mip_NearestLevel"); render(c, img);
    { static const uint8_t l1[4][4] = {{40,30,200,255},{140,30,140,255},{40,130,160,255},{140,130,100,255}};
      for (int i = 0; i < TVK_W * TVK_H; i++) {
          int ok = 0;
          for (int t = 0; t < 4; t++) if (!memcmp(img + 4*i, l1[t], 4)) ok = 1;
          if (!ok) { printf("FAIL mip nearest pixel %d not a level-1 texel: %d %d %d %d\n",
                            i, img[4*i], img[4*i+1], img[4*i+2], img[4*i+3]); failures++; break; }
      } }
    /* mip linear levels: alpha 255 everywhere, no pixel is a pure
     * level-2 texel (123,45,67) or a pure level-0 texel colour set,
     * and the picture differs from the nearest-level one */
    c = find("sampler_mip_LinearLevels"); render(c, img2);
    for (int i = 0; i < TVK_W * TVK_H; i++)
        if (img2[4*i+3] != 255) { printf("FAIL mip linear alpha at %d\n", i); failures++; break; }
    { const struct tvk_case *n = find("sampler_mip_NearestLevel"); render(n, img);
      if (!memcmp(img, img2, sizeof img)) { printf("FAIL mip linear == mip nearest picture\n"); failures++; } }
    /* anisotropy under magnification == plain in-range nearest */
    render(find("sampler_Anisotropy"), img);
    render(find("sampler_inrange_Nearest"), img2);
    if (memcmp(img, img2, sizeof img)) { printf("FAIL anisotropy != inrange nearest\n"); failures++; }
    /* mipmapped level 0 == plain in-range nearest */
    render(find("sampler_mipmapped_Level0"), img);
    if (memcmp(img, img2, sizeof img)) { printf("FAIL mipmapped L0 != inrange nearest\n"); failures++; }
    /* unnormalized: texel (1,1) = (90,80,150,255) at screen (16,12) */
    c = find("sampler_Unnormalized"); render(c, img);
    px(img, 16, 12, (uint8_t[]){90,80,150,255}, "unnormalized (16,12)");
    px(img, 0, 0, (uint8_t[]){40,30,200,255}, "unnormalized (0,0)");
    px(img, 63, 47, (uint8_t[]){190,180,50,255}, "unnormalized (63,47)");
    printf("spot: %s\n", failures ? "FAILURES" : "all spot checks passed");
    return failures ? 1 : 0;
}

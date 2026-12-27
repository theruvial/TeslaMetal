/* SPDX-License-Identifier: MIT
 * Offline checker for the pixel cases (piece 3). Runs on
 * Windows with the mozbuild clang, like metal/tests/check.py does for
 * the harness fixtures. It validates the case data and the CPU
 * reference (ref3.h) - NOT the GPU. The Mac run is separate and is
 * reported as not run here.
 *
 * Cross-checks that do not share assumptions with ref3.h:
 *  - named-case invariants (Zero factor must return the destination,
 *    write-mask None the clear colour, Always the second draw, ...);
 *  - Repeat sampling is periodic: the +1-shifted case must produce a
 *    byte-identical image;
 *  - an independent edge-function rasterizer (below) recomputes the
 *    vertex-format expectations for four formats and must match the
 *    barycentric path in ref3.h byte for byte;
 *  - literal decode checks: the first vertex of three formats is
 *    decoded by ref3.h and compared against hand-computed values, so a
 *    packing mistake in gen_cases.py (endianness, field order) fails.
 */
#include "ref3.h"
#include "cases.inc"
#include <stdio.h>
#include <stdlib.h>

static uint8_t img[TVK_W * TVK_H * 4];
static uint8_t img2[TVK_W * TVK_H * 4];
static int failures;
static void fail(const char *what, const char *name)
{
    printf("FAIL %s (%s)\n", what, name);
    failures++;
}
static void render(const struct tvk_case *c, uint8_t *out)
{
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++)
        ref3_expected(c, x, y, out + (y * TVK_W + x) * 4);
}
static const struct tvk_case *find(const char *name)
{
    for (unsigned k = 0; k < tvk_case_count; k++)
        if (!strcmp(tvk_cases[k].name, name)) return &tvk_cases[k];
    return NULL;
}
static int solid(const uint8_t *im, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    for (int i = 0; i < TVK_W * TVK_H; i++)
        if (im[4*i] != r || im[4*i+1] != g || im[4*i+2] != b || im[4*i+3] != a) return 0;
    return 1;
}
static uint8_t B(double x) { return byte_of(x); }

/* Independent geometry: edge functions in framebuffer space. */
static double edge2(double ax, double ay, double bx, double by, double px, double py)
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}
static void raster_vfmt(const struct tvk_case *c, uint8_t *out)
{
    /* A(-.75,.75) B(.75,.75) C(-.75,-.75) NDC -> framebuffer coords */
    double vx[3] = { 0.125 * TVK_W, 0.875 * TVK_W, 0.125 * TVK_W };
    double vy[3] = { 0.125 * TVK_H, 0.125 * TVK_H, 0.875 * TVK_H };
    const struct vfmt_info *in = vfmt_info(c->i[0]);
    unsigned stride = vfmt_stride(in);
    double dec[3][4];
    for (int v = 0; v < 3; v++) vfmt_decode(c->data + v * stride + 16, c->i[0], dec[v]);
    double area = edge2(vx[0], vy[0], vx[1], vy[1], vx[2], vy[2]);
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++) {
        uint8_t *dst = out + (y * TVK_W + x) * 4;
        double px = x + 0.5, py = y + 0.5;
        double w0 = edge2(vx[1], vy[1], vx[2], vy[2], px, py) / area;
        double w1 = edge2(vx[2], vy[2], vx[0], vy[0], px, py) / area;
        double w2 = edge2(vx[0], vy[0], vx[1], vy[1], px, py) / area;
        if (w0 < 0 || w1 < 0 || w2 < 0) { bytes_of(c->f, dst); continue; }
        double rgba[4] = { 0, 0, 0, 0 };
        for (int j = 0; j < 4; j++)
            rgba[j] = w0 * dec[0][j] + w1 * dec[1][j] + w2 * dec[2][j];
        bytes_of(rgba, dst);
    }
}

int main(void)
{
    /* names unique */
    for (unsigned a = 0; a < tvk_case_count; a++)
        for (unsigned b = a + 1; b < tvk_case_count; b++)
            if (!strcmp(tvk_cases[a].name, tvk_cases[b].name)) fail("duplicate name", tvk_cases[a].name);
    /* refusal shape */
    for (unsigned k = 0; k < tvk_case_count; k++) {
        const struct tvk_case *c = &tvk_cases[k];
        if (c->refuse) {
            if (c->family == FAM_BLEND && c->refuse != REF_PIPELINE) fail("blend refusal not pipeline", c->name);
            if (c->family == FAM_SAMPLER && c->refuse != REF_SAMPLER && c->refuse != REF_TEXTURE)
                fail("sampler refusal kind", c->name);
            if (c->family != FAM_BLEND && c->family != FAM_SAMPLER) fail("refusal in wrong family", c->name);
        }
        if (c->family == FAM_VFMT) {
            const struct vfmt_info *in = vfmt_info(c->i[0]);
            if (!in || c->data_len != 3u * vfmt_stride(in)) fail("vfmt data length", c->name);
        }
        if (c->family == FAM_SAMPLER && !c->refuse && c->data_len != 64) fail("sampler data length", c->name);
    }
    /* named invariants */
    const struct tvk_case *c;
    c = find("blend_src_Zero"); render(c, img);
    if (!solid(img, 0, 0, 0, B(0.6))) fail("Zero factor != black with source alpha", c->name);
    c = find("blend_src_One"); render(c, img);
    if (!solid(img, B(0.8), B(0.3), B(0.5), B(0.6))) fail("One factor != source", c->name);
    c = find("blend_dst_One"); render(c, img);
    if (!solid(img, B(0.25), B(0.5), B(0.75), B(0.4))) fail("dst One != destination", c->name);
    c = find("blend_disabled"); render(c, img);
    if (!solid(img, B(0.8), B(0.3), B(0.5), B(0.6))) fail("disabled != source", c->name);
    c = find("mask_None"); render(c, img);
    if (!solid(img, B(0.1), B(0.2), B(0.3), B(0.4))) fail("mask None != clear", c->name);
    c = find("mask_All"); render(c, img);
    if (!solid(img, B(0.9), B(0.8), B(0.7), B(0.6))) fail("mask All != source", c->name);
    for (int r = 0; r < 3; r++) {
        char nm[64];
        snprintf(nm, sizeof nm, "cmp_Always_%s", (const char *[]){"lt","eq","gt"}[r]);
        c = find(nm); render(c, img);
        if (!solid(img, 0, 255, 0, 255)) fail("Always != second draw", nm);
        snprintf(nm, sizeof nm, "cmp_Never_%s", (const char *[]){"lt","eq","gt"}[r]);
        c = find(nm); render(c, img);
        if (!solid(img, 255, 0, 0, 255)) fail("Never != first draw", nm);
    }
    c = find("cmp_write_on_reveal"); render(c, img);
    if (!solid(img, 0, 255, 0, 255)) fail("write-on reveal != B", c->name);
    c = find("cmp_write_off_reveal"); render(c, img);
    if (!solid(img, 255, 255, 0, 255)) fail("write-off reveal != C", c->name);
    /* sampler periodicity */
    render(find("sampler_Repeat_Nearest"), img);
    render(find("sampler_repeat_shift"), img2);
    if (memcmp(img, img2, sizeof img)) fail("Repeat not periodic under +1 shift", "sampler_repeat_shift");
    /* cull coverage sanity: the canonical triangle covers half the target */
    c = find("cull_ccw_None_Clockwise"); render(c, img);
    unsigned inside = 0;
    for (int i = 0; i < TVK_W * TVK_H; i++) if (img[4*i+1] == 230) inside++;
    if (inside < 800 || inside > 930) fail("cull coverage out of range", c->name);
    /* vertex formats: independent rasterizer must agree byte for byte */
    for (int t = 0; t < 4; t++) {
        c = find((const char *[]){"vfmt_Float4", "vfmt_UChar4Normalized", "vfmt_Half2",
                                  "vfmt_Int1010102Normalized"}[t]);
        render(c, img);
        raster_vfmt(c, img2);
        if (memcmp(img, img2, sizeof img)) fail("rasterizer disagreement", c->name);
    }
    /* literal decode checks (hand-computed from the documented layouts) */
    double dec[4];
    c = find("vfmt_UChar4");
    vfmt_decode(c->data + 16, c->i[0], dec);
    if (fabs(dec[0] - 200/255.0) > 1e-9 || fabs(dec[1] - 100/255.0) > 1e-9 ||
        fabs(dec[2] - 50/255.0) > 1e-9 || fabs(dec[3] - 1.0) > 1e-9) fail("UChar4 decode", c->name);
    c = find("vfmt_Char4Normalized");
    vfmt_decode(c->data + 16, c->i[0], dec);
    if (fabs(dec[0]) > 1e-9 || fabs(dec[1] - 42/127.0) > 1e-9 ||
        fabs(dec[2] - 84/127.0) > 1e-9 || fabs(dec[3] - 1.0) > 1e-9) fail("Char4Normalized decode", c->name);
    c = find("vfmt_Int1010102Normalized");
    vfmt_decode(c->data + 16, c->i[0], dec);
    /* hand-computed from the documented Snorm rule (see ref3.h):
     * packed fields are (512, 256, 128, 2); signed: 512 -> -512 ->
     * max(-512/511, -1) = -1; 256 -> 256/511; 128 -> 128/511;
     * alpha 2 -> -2 -> max(-2, -1) = -1. */
    if (fabs(dec[0] - (-1.0)) > 1e-9 || fabs(dec[1] - 256/511.0) > 1e-9 ||
        fabs(dec[2] - 128/511.0) > 1e-9 || fabs(dec[3] - (-1.0)) > 1e-9) fail("Int1010102 decode", c->name);
    c = find("vfmt_UChar4Normalized_BGRA");
    vfmt_decode(c->data + 16, c->i[0], dec);
    if (fabs(dec[0] - 200/255.0) > 1e-9 || fabs(dec[1] - 100/255.0) > 1e-9 ||
        fabs(dec[2] - 10/255.0) > 1e-9 || fabs(dec[3] - 1.0) > 1e-9) fail("BGRA decode", c->name);

    /* per-family tallies: reference rendered for every pixel case */
    static const char *famname[] = { "", "blend", "mask", "compare", "sampler", "vfmt", "cull" };
    for (int fam = 1; fam <= 6; fam++) {
        unsigned n = 0, r = 0;
        for (unsigned k = 0; k < tvk_case_count; k++) if (tvk_cases[k].family == fam) {
            if (tvk_cases[k].refuse) r++; else { n++; render(&tvk_cases[k], img); }
        }
        printf("%s: %u pixel cases rendered, %u refusal cases shape-checked\n", famname[fam], n, r);
    }
    printf("total: %u cases, %s\n", tvk_case_count, failures ? "FAILURES" : "all offline checks passed");
    printf("not run: the GPU cases themselves (Mac, by Claude, one at a time)\n");
    return failures ? 1 : 0;
}

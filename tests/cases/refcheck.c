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

/* Independent painter for the desktop draw lists: scan the list
 * BACKWARDS and take the first rectangle covering the pixel - the
 * same documented painter's order, formulated the other way round,
 * sharing no code with ref3.h's forward scan. `upto` limits the
 * scan to a prefix of the list (the screenshot case's stages). */
static void render_rev(const struct tvk_case *c, unsigned upto, uint8_t *out)
{
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++) {
        uint8_t *dst = out + (y * TVK_W + x) * 4;
        bytes_of(c->f, dst);
        unsigned n = c->data_len / 8;
        if (upto < n) n = upto;
        for (unsigned k = n; k-- > 0;) {
            const uint8_t *d = c->data + 8 * k;
            if (x >= d[0] && x < d[2] && y >= d[1] && y < d[3]) { memcpy(dst, d + 4, 4); break; }
        }
    }
}
static void render_upto(const struct tvk_case *c, unsigned upto, uint8_t *out)
{
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++)
        desktop_paint(c, x, y, upto, out + (y * TVK_W + x) * 4);
}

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
        if (c->family == FAM_SAMPLER && !c->refuse) {
            /* single-level cases carry the 4x4 blob (64 bytes);
             * mipmapped cases (i[9]) carry 4x4 + 2x2 + 1x1 (84) */
            unsigned want = c->i[9] ? 84u : 64u;
            if (c->data_len != want) fail("sampler data length", c->name);
        }
        if (c->family == FAM_DESKTOP) {
            /* painter subkinds carry 8 bytes per draw (count in
             * i[2], except wrap, whose draw count is i[1]); churn
             * carries one RGBA8 colour per texture (i[1]) */
            unsigned want;
            if (c->i[0] == 1) want = 4u * (unsigned)c->i[1];
            else if (c->i[0] == 2) want = 8u * (unsigned)c->i[1];
            else want = 8u * (unsigned)c->i[2];
            if (c->data_len != want) fail("desktop data length", c->name);
        }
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

    /* desktop: independent reverse painter must agree with ref3.h */
    for (unsigned k = 0; k < tvk_case_count; k++) {
        const struct tvk_case *d = &tvk_cases[k];
        if (d->family != FAM_DESKTOP || d->i[0] == 1) continue;
        render(d, img);
        render_rev(d, d->data_len / 8, img2);
        if (memcmp(img, img2, sizeof img)) fail("reverse painter disagreement", d->name);
    }
    /* desktop passes: the last draw of each pass (base/rem split,
     * recomputed here) is that pass's sentinel - column p, full
     * height - and it survives in the rendered picture, because no
     * other draw covers columns 0..20. */
    for (int rep = 0; rep < 2; rep++) {
        {
            const struct tvk_case *d = find(rep ? "desktop_passes_1000" : "desktop_passes_300");
            unsigned passes = (unsigned)d->i[1], total = d->data_len / 8;
            unsigned base = total / passes, rem = total % passes, first = 0;
            render(d, img);
            for (unsigned p = 0; p < passes; p++) {
                unsigned n = base + (p < rem ? 1 : 0);
                const uint8_t *s = d->data + 8 * (first + n - 1);
                if (!(s[0] == p && s[1] == 0 && s[2] == p + 1 && s[3] == TVK_H))
                    fail("sentinel is not the last draw of its pass", d->name);
                const uint8_t *top = img + p * 4, *bot = img + ((TVK_H - 1) * TVK_W + p) * 4;
                if (memcmp(top, s + 4, 4) || memcmp(bot, s + 4, 4))
                    fail("sentinel missing from the picture", d->name);
                first += n;
            }
        }
    }
    /* desktop churn: every grid cell is solid in its texture colour */
    c = find("desktop_churn"); render(c, img);
    for (int cell = 0; cell < 32; cell++) {
        const uint8_t *want = c->data + 4 * cell;
        for (int y = (cell / 8) * 12; y < (cell / 8) * 12 + 12; y++)
            for (int x = (cell % 8) * 8; x < (cell % 8) * 8 + 8; x++) {
                const uint8_t *px = img + (y * TVK_W + x) * 4;
                if (memcmp(px, want, 4)) { fail("churn cell not solid in its colour", c->name); y = TVK_H; break; }
            }
    }
    /* desktop screenshot: the stage pictures agree between the two
     * painters, and stage 2 changes some but not nearly all pixels -
     * otherwise the case could not detect leakage (too few) or a
     * dropped stage-2 load (too many). */
    c = find("desktop_screenshot");
    render_upto(c, (unsigned)c->i[1], img);
    render_rev(c, (unsigned)c->i[1], img2);
    if (memcmp(img, img2, sizeof img)) fail("screenshot stage-1 painter disagreement", c->name);
    render(c, img2);
    unsigned changed = 0;
    for (int i = 0; i < TVK_W * TVK_H; i++) if (memcmp(img + 4 * i, img2 + 4 * i, 4)) changed++;
    if (changed < (unsigned)TVK_W * TVK_H / 20 || changed > (unsigned)TVK_W * TVK_H * 19 / 20)
        fail("screenshot stage-2 coverage out of range", c->name);

    /* per-family tallies: reference rendered for every pixel case */
    static const char *famname[] = { "", "blend", "mask", "compare", "sampler", "vfmt", "cull", "desktop" };
    for (int fam = 1; fam <= 7; fam++) {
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

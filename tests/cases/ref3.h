/* SPDX-License-Identifier: MIT
 * Independent CPU reference for the pixel cases (piece 3:
 * blend, write mask, depth compare, sampler, vertex formats, cull).
 *
 * Independence: nothing here calls the conversion tables of piece 1, the
 * translator, or any driver code. Every rule is implemented from the
 * public documentation: the Metal Shading Language / Metal feature set
 * documentation for blend factors and operations, compare functions,
 * sampler addressing and filtering, vertex-format conversion (fetch
 * converts normalised and packed formats; missing components read as
 * (0,0,0,1)), and front-face determination. Coordinates are Metal pixel
 * centres on a 64x48 RGBA8Unorm target, like metal/tests/reference.h.
 * The vertex data bytes and texture bytes a case carries are INPUTS
 * (produced by gen_cases.py); this file decodes them from the documented
 * layouts with its own code.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { TVK_W = 64, TVK_H = 48 };
enum { FAM_BLEND = 1, FAM_MASK, FAM_COMPARE, FAM_SAMPLER, FAM_VFMT, FAM_CULL, FAM_DESKTOP };
enum { REF_NONE = 0, REF_PIPELINE = 1, REF_SAMPLER = 2, REF_TEXTURE = 3 };

struct tvk_case {
    const char *name;
    int family, refuse;
    int i[10];
    double f[16];
    const uint8_t *data;
    unsigned data_len;
};

static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static uint8_t byte_of(double x) { return (uint8_t)(clamp01(x) * 255.0 + 0.5); }
static void bytes_of(const double rgba[4], uint8_t out[4])
{
    for (int j = 0; j < 4; j++) out[j] = byte_of(rgba[j]);
}

/* ------------------------------------------------------------ blend */
/* The blend factor as a vec4, from the documented definitions. The
 * alpha blend uses component 3 of the source/destination factor vec4. */
static void blend_factor_vec(int f, const double s[4], const double d[4],
                             const double bc[4], double v[4])
{
    switch (f) {
    case 0:  for (int j = 0; j < 4; j++) v[j] = 0; break;
    case 1:  for (int j = 0; j < 4; j++) v[j] = 1; break;
    case 2:  for (int j = 0; j < 4; j++) v[j] = s[j]; break;
    case 3:  for (int j = 0; j < 4; j++) v[j] = 1 - s[j]; break;
    case 4:  for (int j = 0; j < 4; j++) v[j] = s[3]; break;
    case 5:  for (int j = 0; j < 4; j++) v[j] = 1 - s[3]; break;
    case 6:  for (int j = 0; j < 4; j++) v[j] = d[j]; break;
    case 7:  for (int j = 0; j < 4; j++) v[j] = 1 - d[j]; break;
    case 8:  for (int j = 0; j < 4; j++) v[j] = d[3]; break;
    case 9:  for (int j = 0; j < 4; j++) v[j] = 1 - d[3]; break;
    case 10: { double m = s[3] < 1 - d[3] ? s[3] : 1 - d[3];
               v[0] = v[1] = v[2] = m; v[3] = 1; } break;
    case 11: for (int j = 0; j < 4; j++) v[j] = bc[j]; break;
    case 12: for (int j = 0; j < 4; j++) v[j] = 1 - bc[j]; break;
    case 13: for (int j = 0; j < 4; j++) v[j] = bc[3]; break;
    case 14: for (int j = 0; j < 4; j++) v[j] = 1 - bc[3]; break;
    default: for (int j = 0; j < 4; j++) v[j] = 0; break;
    }
}
static double blend_op_apply(int op, double s, double sf, double d, double df)
{
    switch (op) {
    case 0: return s * sf + d * df;   /* Add */
    case 1: return s * sf - d * df;   /* Subtract */
    case 2: return d * df - s * sf;   /* ReverseSubtract */
    case 3: return s < d ? s : d;     /* Min: factors ignored */
    case 4: return s > d ? s : d;     /* Max: factors ignored */
    }
    return s;
}
static void blend_expected(const struct tvk_case *c, uint8_t out[4])
{
    const double *s = c->f, *d = c->f + 4, *bc = c->f + 8;
    double rgba[4];
    if (!c->i[6]) { bytes_of(s, out); return; }
    double sf[4], df[4], saf[4], daf[4];
    blend_factor_vec(c->i[0], s, d, bc, sf);
    blend_factor_vec(c->i[1], s, d, bc, df);
    blend_factor_vec(c->i[2], s, d, bc, saf);
    blend_factor_vec(c->i[3], s, d, bc, daf);
    for (int j = 0; j < 3; j++)
        rgba[j] = blend_op_apply(c->i[4], s[j], sf[j], d[j], df[j]);
    rgba[3] = blend_op_apply(c->i[5], s[3], saf[3], d[3], daf[3]);
    bytes_of(rgba, out);
}

/* ------------------------------------------------------------ write mask */
/* MTLColorWriteMask bits: Red=8, Green=4, Blue=2, Alpha=1. */
static void mask_expected(const struct tvk_case *c, uint8_t out[4])
{
    static const int bit[4] = { 8, 4, 2, 1 };
    double rgba[4];
    for (int j = 0; j < 4; j++)
        rgba[j] = (c->i[0] & bit[j]) ? c->f[j] : c->f[4 + j];
    bytes_of(rgba, out);
}

/* ------------------------------------------------------------ depth compare */
static int compare_passes(int fn, double incoming, double stored)
{
    switch (fn) {
    case 0: return 0;                    /* Never */
    case 1: return incoming < stored;    /* Less */
    case 2: return incoming == stored;   /* Equal */
    case 3: return incoming <= stored;   /* LessEqual */
    case 4: return incoming > stored;    /* Greater */
    case 5: return incoming != stored;   /* NotEqual */
    case 6: return incoming >= stored;   /* GreaterEqual */
    case 7: return 1;                    /* Always */
    }
    return 0;
}
static void compare_expected(const struct tvk_case *c, uint8_t out[4])
{
    double stored = c->f[0];             /* draw 1: Always + write, depth f[0] */
    const double *col = c->f + 4;        /* A */
    if (c->i[4]) {                       /* draw 2 without a depth state */
        col = c->f + 8;                  /* B wins, no depth write */
    } else if (compare_passes(c->i[0], c->f[1], stored)) {
        col = c->f + 8;                  /* B */
        if (c->i[1]) stored = c->f[1];
    }
    if (c->i[2] && compare_passes(c->i[3], c->f[2], stored))
        col = c->f + 12;                 /* C */
    bytes_of(col, out);
}

/* ------------------------------------------------------------ sampler */
/* Texture data is the case's RGBA8 blob, row 0 first (v small): a
 * single 4x4 level, or - when i[9] marks a mipmapped texture - the
 * levels 4x4, 2x2, 1x1 concatenated in that order. Level contents are
 * case input data; the reference samples the same bytes.
 * Address modes (MTLSamplerAddressMode): 0 ClampToEdge, 1
 * MirrorClampToEdge, 2 Repeat, 3 MirrorRepeat, 4 ClampToZero,
 * 5 ClampToBorderColor. MirrorClampToEdge follows the public wrap
 * definition wrap(u) = min(1-1/(2*size), max(1/(2*size), |u|))
 * (GL_ARB_texture_mirror_clamp_to_edge, whose definition the Vulkan
 * mode of the same name shares: mirrored once, in the negative
 * direction only, then clamped to the edge texel centres). For texel
 * selection that is exactly "mirror a negative tap index once, clamp
 * positive indices to the edge", and "clamp |u| to [0,1]" for nearest.
 * Border colours are the documented MTLSamplerBorderColor values:
 * TransparentBlack (0,0,0,0), OpaqueBlack (0,0,0,1), OpaqueWhite
 * (1,1,1,1); ClampToZero is defined as the transparent-black border.
 * Level of detail follows the public Vulkan texel-filtering rules,
 * which Metal follows: lambda = log2 of the largest texel footprint,
 * mipFilter Nearest takes the nearest level, Linear blends the two
 * bracketing levels with weight frac(lambda); the available levels
 * clamp the result. Anisotropy (i[6]) is documented to apply only
 * under minification; the anisotropy case here magnifies, where the
 * plain magFilter result is the documented one.
 * Every linear case in this set uses one address mode for both axes
 * (the generator guarantees s==t); linear taps take the s mode, as
 * before. Nearest resolves each axis by its own mode. */
static const uint8_t *sampler_level_base(const struct tvk_case *c, int level, int *size)
{
    const uint8_t *p = c->data;
    int s = 4;
    for (int l = 0; l < level; l++) { p += s * s * 4; s = s > 1 ? s / 2 : 1; }
    *size = s;
    return p;
}
static void sampler_border(const struct tvk_case *c, int mode, double rgba[4])
{
    rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0;
    if (mode == 5) {
        if (c->i[5] == 1) rgba[3] = 1;                             /* OpaqueBlack */
        else if (c->i[5] == 2) rgba[0] = rgba[1] = rgba[2] = rgba[3] = 1; /* OpaqueWhite */
    }
}
/* Resolve one texel index under the address mode for a level of the
 * given size; returns 0 and sets *idx, or 1 for the border. */
static int sampler_wrap_idx(int mode, int size, long ix, int *idx)
{
    switch (mode) {
    case 0: *idx = (int)(ix < 0 ? 0 : ix > size - 1 ? size - 1 : ix); return 0;
    case 1: { long a = ix < 0 ? -ix - 1 : ix;
              *idx = (int)(a > size - 1 ? size - 1 : a); } return 0;
    case 2: *idx = (int)(((ix % size) + size) % size); return 0;
    case 3: { long m = ((ix % (2L * size)) + 2L * size) % (2L * size);
              *idx = (int)(m < size ? m : 2L * size - 1 - m); } return 0;
    case 4: case 5: if (ix < 0 || ix > size - 1) return 1; *idx = (int)ix; return 0;
    }
    return 1;
}
/* One tap of a linear filter at integer texel coords (ix,iy) of one
 * level; border taps take the border colour with their weight. */
static void sampler_tap(const uint8_t *base, int size, const struct tvk_case *c,
                        int mode, int ix, int iy, double rgba[4])
{
    int ax, ay;
    if (sampler_wrap_idx(mode, size, ix, &ax) || sampler_wrap_idx(mode, size, iy, &ay)) {
        sampler_border(c, mode, rgba);
        return;
    }
    const uint8_t *t = base + (ay * size + ax) * 4;
    for (int j = 0; j < 4; j++) rgba[j] = t[j] / 255.0;
}
/* Sample one level at normalized (u,v) with the given filter
 * (0 Nearest, 1 Linear); result as doubles in [0,1]. */
static void sampler_sample_level(const struct tvk_case *c, int level,
                                 double u, double v, int filter, double rgba[4])
{
    int size;
    const uint8_t *base = sampler_level_base(c, level, &size);
    if (filter == 0) {
        /* nearest index per axis under that axis's own mode, in
         * continuous form: clamp/mirror first, then floor */
        const int modes[2] = { c->i[0], c->i[1] };
        const double coord[2] = { u, v };
        int idx[2];
        for (int a = 0; a < 2; a++) {
            double uu = coord[a];
            long t = (long)floor(uu * size);
            if (modes[a] == 0) {
                double cc = uu < 0 ? 0 : uu > 1 ? 1 : uu;
                idx[a] = (int)floor(cc * size); if (idx[a] > size - 1) idx[a] = size - 1;
            } else if (modes[a] == 1) {
                double cc = fabs(uu); if (cc > 1) cc = 1;
                idx[a] = (int)floor(cc * size); if (idx[a] > size - 1) idx[a] = size - 1;
            } else if (sampler_wrap_idx(modes[a], size, t, &idx[a])) {
                sampler_border(c, modes[a], rgba);
                return;
            }
        }
        const uint8_t *t = base + (idx[1] * size + idx[0]) * 4;
        for (int j = 0; j < 4; j++) rgba[j] = t[j] / 255.0;
        return;
    }
    double x = u * size - 0.5, y = v * size - 0.5;
    int ix = (int)floor(x), iy = (int)floor(y);
    double fx = x - ix, fy = y - iy;
    double t00[4], t10[4], t01[4], t11[4];
    sampler_tap(base, size, c, c->i[0], ix, iy, t00);
    sampler_tap(base, size, c, c->i[0], ix + 1, iy, t10);
    sampler_tap(base, size, c, c->i[0], ix, iy + 1, t01);
    sampler_tap(base, size, c, c->i[0], ix + 1, iy + 1, t11);
    for (int j = 0; j < 4; j++) {
        double top = t00[j] * (1 - fx) + t10[j] * fx;
        double bot = t01[j] * (1 - fx) + t11[j] * fx;
        rgba[j] = top * (1 - fy) + bot * fy;
    }
}
static void sampler_expected(const struct tvk_case *c, int px, int py, uint8_t out[4])
{
    double u = c->f[0] + c->f[2] * (px + 0.5);
    double v = c->f[1] + c->f[3] * (py + 0.5);
    /* footprint in level-0 texels per pixel; unnormalized coordinates
     * are already texel units, normalized ones scale by the size */
    double foot = fabs(c->f[2]), fv = fabs(c->f[3]);
    if (c->i[7]) { foot *= 4.0; fv *= 4.0; }
    if (fv > foot) foot = fv;
    if (!c->i[7]) { u /= 4.0; v /= 4.0; }   /* texel units -> normalized */
    double rgba[4];
    if (!c->i[9] || foot <= 1.0 || c->i[4] == 0) {
        /* single level, magnification, or mipFilter NotMipmapped:
         * level 0 with the mag or min filter as the footprint says */
        int filter = (foot <= 1.0) ? c->i[3] : c->i[2];
        sampler_sample_level(c, 0, u, v, filter, rgba);
    } else if (c->i[4] == 1) {              /* mipFilter Nearest */
        int level = (int)floor(log2(foot) + 0.5);
        if (level < 0) level = 0;
        if (level > 2) level = 2;
        sampler_sample_level(c, level, u, v, c->i[2], rgba);
    } else {                                /* mipFilter Linear */
        double lam = log2(foot);
        int level = (int)floor(lam);
        double frac = lam - level;
        if (level > 1) { level = 1; frac = 1.0; }
        if (level < 0) { level = 0; frac = 0.0; }
        double lo[4], hi[4];
        sampler_sample_level(c, level, u, v, c->i[2], lo);
        sampler_sample_level(c, level + 1, u, v, c->i[2], hi);
        for (int j = 0; j < 4; j++) rgba[j] = lo[j] * (1 - frac) + hi[j] * frac;
    }
    bytes_of(rgba, out);
}

/* ------------------------------------------------------------ vertex formats */
/* Kinds for the decoder, from MTLVertexDescriptor.h + the MSL vertex
 * format table: the fetch converts normalised and packed formats to
 * float (UInt1010102Normalized included - it is normalised, so it too
 * arrives as float4, never as a packed uint); plain integer formats
 * are delivered to the shader as integers, and the case shaders then
 * map them with (v)/255 resp. (v+128)/255 - see fixtures/vfmt_*.metal. */
enum { K_U8, K_S8, K_U16, K_S16, K_U32, K_S32, K_UN8, K_SN8, K_UN16, K_SN16,
       K_HALF, K_FLOAT, K_PKF, K_PKU, K_BGRA };
struct vfmt_info { int kind, count, size; };
static const struct vfmt_info *vfmt_info(int format)
{
    static const struct vfmt_info table[] = {
        {K_U8,2,2},{K_U8,3,3},{K_U8,4,4},          /* 1-3 */
        {K_S8,2,2},{K_S8,3,3},{K_S8,4,4},          /* 4-6 */
        {K_UN8,2,2},{K_UN8,3,3},{K_UN8,4,4},       /* 7-9 */
        {K_SN8,2,2},{K_SN8,3,3},{K_SN8,4,4},       /* 10-12 */
        {K_U16,2,4},{K_U16,3,6},{K_U16,4,8},       /* 13-15 */
        {K_S16,2,4},{K_S16,3,6},{K_S16,4,8},       /* 16-18 */
        {K_UN16,2,4},{K_UN16,3,6},{K_UN16,4,8},    /* 19-21 */
        {K_SN16,2,4},{K_SN16,3,6},{K_SN16,4,8},    /* 22-24 */
        {K_HALF,2,4},{K_HALF,3,6},{K_HALF,4,8},    /* 25-27 */
        {K_FLOAT,1,4},{K_FLOAT,2,8},{K_FLOAT,3,12},{K_FLOAT,4,16}, /* 28-31 */
        {K_S32,1,4},{K_S32,2,8},{K_S32,3,12},{K_S32,4,16},         /* 32-35 */
        {K_U32,1,4},{K_U32,2,8},{K_U32,3,12},{K_U32,4,16},         /* 36-39 */
        {K_PKF,4,4},{K_PKU,4,4},{K_BGRA,4,4},      /* 40-42 */
        {0,0,0},{0,0,0},                            /* 43-44 unused */
        {K_U8,1,1},{K_S8,1,1},{K_UN8,1,1},{K_SN8,1,1},             /* 45-48 */
        {K_U16,1,2},{K_S16,1,2},{K_UN16,1,2},{K_SN16,1,2},{K_HALF,1,2}, /* 49-53 */
    };
    if (format < 1 || format > 53) return NULL;
    return &table[format - 1];
}
/* Per-vertex stride of a vfmt case record: 16 bytes of position
 * (float4) plus the attribute slot padded up to a multiple of 4,
 * because Metal requires the vertex layout stride to be a multiple
 * of 4 bytes. gen_cases.py pads the case data the same way and the
 * runner takes the stride as data_len/3, so all three agree; the
 * attribute offset within the record stays 16. See the fix-5
 * section of status-piece3.md for the documentation trail. */
static unsigned vfmt_stride(const struct vfmt_info *in)
{
    unsigned s = in ? (unsigned)in->size : 0;
    return 16 + ((s + 3) & ~3u);
}
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static double half_to_double(uint16_t h)
{
    int sign = (h >> 15) & 1, exp = (h >> 10) & 0x1f, frac = h & 0x3ff;
    double v;
    if (exp == 0) v = (frac / 1024.0) * ldexp(1.0, -14);
    else if (exp == 31) v = frac ? NAN : HUGE_VAL;
    else v = (1.0 + frac / 1024.0) * ldexp(1.0, exp - 15);
    return sign ? -v : v;
}
/* Decode one vertex attribute (raw bytes at p) to the float4 the
 * fragment stage receives after the case shader runs. */
static void vfmt_decode(const uint8_t *p, int format, double out[4])
{
    const struct vfmt_info *in = vfmt_info(format);
    out[0] = out[1] = out[2] = 0; out[3] = 1;
    if (!in) return;
    int k = in->kind, n = in->count;
    if (k == K_PKU) {
        /* UInt1010102Normalized: unsigned fields, uniform in [0,1]
         * over [0, MAX_UINT] (Apple's Unorm mapping): /1023, /3. */
        uint32_t w = rd32(p);
        out[0] = (w & 0x3ff) / 1023.0;
        out[1] = ((w >> 10) & 0x3ff) / 1023.0;
        out[2] = ((w >> 20) & 0x3ff) / 1023.0;
        out[3] = (w >> 30) / 3.0;
        return;
    }
    if (k == K_PKF) {
        /* Int1010102Normalized: the three 10-bit fields and the 2-bit
         * alpha are SIGNED, sign-extended, and converted as Snorm.
         * Derivation from Apple's documented Snorm mapping
         * (MTLPixelFormat documentation): floats in [-1,1] map to
         * [MIN_INT, MAX_INT] of the field width; positive values and
         * zero distribute uniformly in [0,1], so MAX_INT (= 2^(b-1)-1)
         * maps to 1 and f = c/MAX_INT for c >= 0; negative values
         * above MIN_INT distribute uniformly in (-1,0), the same
         * linear rule; MIN_INT itself is the -1 endpoint, which the
         * linear rule would overshoot (-512/511), hence the clamp:
         * f = max(c/MAX_INT, -1). For b=10: max(c/511, -1); for the
         * 2-bit alpha MAX_INT is 1: max(c, -1). */
        uint32_t w = rd32(p);
        int c10[3], ca = (int)(w >> 30);
        c10[0] = (int)(w & 0x3ff);
        c10[1] = (int)((w >> 10) & 0x3ff);
        c10[2] = (int)((w >> 20) & 0x3ff);
        for (int j = 0; j < 3; j++) {
            if (c10[j] >= 512) c10[j] -= 1024;   /* sign-extend 10 bits */
            double v = c10[j] / 511.0;
            out[j] = v < -1 ? -1 : v;
        }
        if (ca >= 2) ca -= 4;                   /* sign-extend 2 bits */
        out[3] = ca < -1 ? -1 : ca;             /* max(ca/1, -1) */
        return;
    }
    if (k == K_BGRA) {           /* memory order B,G,R,A; shader sees R,G,B,A */
        out[0] = p[2] / 255.0; out[1] = p[1] / 255.0;
        out[2] = p[0] / 255.0; out[3] = p[3] / 255.0;
        return;
    }
    for (int j = 0; j < n; j++) {
        double v = 0;
        switch (k) {
        case K_U8:   v = p[j] / 255.0; break;
        case K_S8:   v = ((int8_t)p[j] + 128) / 255.0; break;
        case K_UN8:  v = p[j] / 255.0; break;
        case K_SN8:  v = (int8_t)p[j] / 127.0; if (v < -1) v = -1; break;
        case K_U16:  v = rd16(p + 2 * j) / 255.0; break;
        case K_S16:  v = ((int16_t)rd16(p + 2 * j) + 128) / 255.0; break;
        case K_UN16: v = rd16(p + 2 * j) / 65535.0; break;
        case K_SN16: v = (int16_t)rd16(p + 2 * j) / 32767.0; if (v < -1) v = -1; break;
        case K_U32:  v = (double)rd32(p + 4 * j) / 255.0; break;
        case K_S32:  v = ((int32_t)rd32(p + 4 * j) + 128) / 255.0; break;
        case K_HALF: v = half_to_double(rd16(p + 2 * j)); break;
        case K_FLOAT: { uint32_t bits = rd32(p + 4 * j); float fv; memcpy(&fv, &bits, 4); v = fv; } break;
        }
        out[j] = v;
    }
}
/* The canonical triangle of metal/tests: A(-.75,.75) B(.75,.75)
 * C(-.75,-.75) in NDC, y up. s runs left->right, t top->bottom. */
static int tri_weights(int px, int py, double w[3])
{
    double xn = (px + 0.5) * 2.0 / TVK_W - 1.0;
    double yn = 1.0 - (py + 0.5) * 2.0 / TVK_H;
    double s = (xn + 0.75) / 1.5, t = (0.75 - yn) / 1.5;
    if (s < 0 || t < 0 || s + t > 1) return 0;
    w[0] = 1 - s - t; w[1] = s; w[2] = t;
    return 1;
}
static void vfmt_expected(const struct tvk_case *c, int px, int py, uint8_t out[4])
{
    double w[3];
    if (!tri_weights(px, py, w)) { bytes_of(c->f, out); return; }  /* clear colour */
    const struct vfmt_info *in = vfmt_info(c->i[0]);
    unsigned stride = vfmt_stride(in);
    double rgba[4] = { 0, 0, 0, 0 };
    for (int vtx = 0; vtx < 3; vtx++) {
        double one[4];
        vfmt_decode(c->data + vtx * stride + 16, c->i[0], one);
        for (int j = 0; j < 4; j++) rgba[j] += w[vtx] * one[j];
    }
    bytes_of(rgba, out);
}

/* ------------------------------------------------------------ cull */
/* Vertices (NDC, y up): order 0 = (-.75,-.75) (.75,-.75) (-.75,.75),
 * counter-clockwise (signed area > 0); order 1 = reversed. A triangle
 * is front-facing when its NDC orientation matches the winding state:
 * the layer's negative-height viewport flips framebuffer orientation
 * once, which preserves Metal's own rule. */
static void cull_expected(const struct tvk_case *c, int px, int py, uint8_t out[4])
{
    double xn = (px + 0.5) * 2.0 / TVK_W - 1.0;
    double yn = 1.0 - (py + 0.5) * 2.0 / TVK_H;
    int inside = xn >= -0.75 && yn >= -0.75 && xn + yn <= 0;
    int front = (c->i[2] == 0) == (c->i[1] == 1);   /* CCW order == CCW winding */
    int drawn = c->i[0] == 0 || (c->i[0] == 2 && front) || (c->i[0] == 1 && !front);
    bytes_of(inside && drawn ? c->f : c->f + 4, out);
}

/* ------------------------------------------------------------ desktop */
/* Round 6, piece 2: cases in the shape of what the desktop does.
 * For the painter subkinds (i[0] = 0 passes, 2 wrap, 3 screenshot)
 * the case data is a draw list produced by gen_cases.py: 8-byte
 * records x0,y0,x1,y1,r,g,b,a - an axis-aligned rectangle in target
 * pixels (y down) filled with one RGBA8 colour, drawn with blending
 * off. The documented result of a sequence of such draws is
 * painter's order: a pixel takes the colour of the last draw whose
 * rectangle contains it, or the clear colour (f[0..3]) when none
 * does. Rectangles align to pixel boundaries, so coverage is exact:
 * the runner draws each as two triangles whose shared diagonal
 * cannot change the union, and no pixel centre lies on an edge.
 * Draw colours are stored as the exact bytes; the runner passes
 * them as byte/255 floats, inside the +-1 verify tolerance.
 * i[] per subkind: 0: i[1]=passes, i[2]=draws (the pass structure
 * does not change the picture, only how the runner encodes it).
 * 2: i[1]=draws, i[2]=passes; the wrappers share one storage, so
 * which wrapper a pass rendered through is likewise invisible.
 * 3: i[1]=stage-1 draws, i[2]=total draws; ref3_verify_upto checks
 * the picture after a prefix of the list (the mid-stream
 * screenshot). Subkind 1 (churn) has no draw list: data is one
 * RGBA8 colour per texture, and the target is an 8x4 grid of 8x12
 * cells; cell k shows texture k's colour - each texture is a
 * constant colour sampled with Nearest, so every tap is that
 * colour, by the sampler rules above. */
static void desktop_paint(const struct tvk_case *c, int px, int py,
                          unsigned upto, uint8_t out[4])
{
    bytes_of(c->f, out);
    unsigned n = c->data_len / 8;
    if (upto < n) n = upto;
    for (unsigned k = 0; k < n; k++) {
        const uint8_t *d = c->data + 8 * k;
        if (px >= d[0] && px < d[2] && py >= d[1] && py < d[3])
            memcpy(out, d + 4, 4);
    }
}
static void desktop_expected(const struct tvk_case *c, int px, int py, uint8_t out[4])
{
    if (c->i[0] == 1) {
        int cell = (py / 12) * 8 + (px / 8);
        memcpy(out, c->data + 4 * (unsigned)cell, 4);
        return;
    }
    desktop_paint(c, px, py, c->data_len / 8, out);
}
/* Verify a stage picture: the result of only the first `upto`
 * draws of a painter case (the screenshot subkind's mid-stream
 * readback). Same +-1 tolerance as ref3_verify. */
static int ref3_verify_upto(const struct tvk_case *c, const uint8_t *pixels, unsigned upto)
{
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++) {
        uint8_t target[4];
        desktop_paint(c, x, y, upto, target);
        for (int j = 0; j < 4; j++) {
            int diff = (int)pixels[(y * TVK_W + x) * 4 + j] - target[j];
            if (diff < -1 || diff > 1) return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------ dispatch */
static void ref3_expected(const struct tvk_case *c, int px, int py, uint8_t out[4])
{
    switch (c->family) {
    case FAM_BLEND:   blend_expected(c, out); break;
    case FAM_MASK:    mask_expected(c, out); break;
    case FAM_COMPARE: compare_expected(c, out); break;
    case FAM_SAMPLER: sampler_expected(c, px, py, out); break;
    case FAM_VFMT:    vfmt_expected(c, px, py, out); break;
    case FAM_CULL:    cull_expected(c, px, py, out); break;
    case FAM_DESKTOP: desktop_expected(c, px, py, out); break;
    default: out[0] = out[1] = out[2] = out[3] = 0; break;
    }
}
/* Same tolerance as metal/tests/reference.h: +-1 per channel and at
 * least 99% of pixels must have an expectation. */
static int ref3_verify(const struct tvk_case *c, const uint8_t *pixels)
{
    unsigned count = 0;
    for (int y = 0; y < TVK_H; y++) for (int x = 0; x < TVK_W; x++) {
        uint8_t target[4];
        ref3_expected(c, x, y, target);
        count++;
        for (int j = 0; j < 4; j++) {
            int diff = (int)pixels[(y * TVK_W + x) * 4 + j] - target[j];
            if (diff < -1 || diff > 1) return 0;
        }
    }
    return count > (unsigned)TVK_W * TVK_H * 99 / 100;
}

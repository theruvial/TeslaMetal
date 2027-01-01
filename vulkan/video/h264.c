/* See h264.h. The input is untrusted (web video): every read is bounds checked, and a
 * value outside the specification's range fails the header. SPDX-License-Identifier: MIT */
#include "h264.h"
#include <string.h>

/* ---- bits (7.3.1: emulation prevention bytes are skipped while reading) ---- */
struct bits {
    const uint8_t *p;
    size_t n, at;
    unsigned left, zeros, bad;
    uint8_t byte;
};

static unsigned u1(struct bits *b)
{
    if (!b->left) {
        if (b->at < b->n && b->zeros >= 2 && b->p[b->at] == 3) { b->at++; b->zeros = 0; }
        if (b->at >= b->n) { b->bad = 1; return 0; }
        b->byte = b->p[b->at++];
        b->zeros = b->byte ? 0 : b->zeros + 1;
        b->left = 8;
    }
    return (b->byte >> --b->left) & 1;
}
static uint32_t u(struct bits *b, unsigned n)
{
    uint32_t v = 0;
    while (n--) v = v << 1 | u1(b);
    return v;
}
static uint32_t ue(struct bits *b)
{
    unsigned z = 0;
    while (!u1(b)) if (++z > 31 || b->bad) { b->bad = 1; return 0; }
    return (uint32_t)((1ull << z) - 1 + u(b, z));
}
static int32_t se(struct bits *b)
{
    const uint32_t v = ue(b);
    return v & 1 ? (int32_t)(v / 2 + 1) : -(int32_t)(v / 2);
}
static uint32_t ue_max(struct bits *b, uint32_t max)
{
    const uint32_t v = ue(b);
    if (v > max) { b->bad = 1; return 0; }
    return v;
}

/* ---- scaling lists (7.3.2.1.1.1, tables 7-3 and 7-4; stored raster, 8.5.6 zigzag) ---- */
static const uint8_t zz4[16] = { 0,1,4,8,5,2,3,6,9,12,13,10,7,11,14,15 };
static const uint8_t zz8[64] = {
     0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };
static const uint8_t default4[2][16] = {
    { 6,13,13,20,20,20,28,28,28,28,32,32,32,37,37,42 },
    { 10,14,14,20,20,20,24,24,24,24,27,27,27,30,30,34 } };
static const uint8_t default8[2][64] = {
    { 6,10,10,13,11,13,16,16,16,16,18,18,18,18,18,23,23,23,23,23,23,25,25,25,25,25,25,25,27,27,27,27,
      27,27,27,27,29,29,29,29,29,29,29,31,31,31,31,31,31,33,33,33,33,33,36,36,36,36,38,38,38,40,40,42 },
    { 9,13,13,15,13,15,17,17,17,17,19,19,19,19,19,21,21,21,21,21,21,22,22,22,22,22,22,22,24,24,24,24,
      24,24,24,24,25,25,25,25,25,25,25,27,27,27,27,27,27,28,28,28,28,28,30,30,30,30,32,32,32,33,33,35 } };

static void raster(uint8_t *out, const uint8_t *scan, const uint8_t *order, unsigned n)
{
    for (unsigned i = 0; i < n; i++) out[order[i]] = scan[i];
}

/* Read `lists` scaling lists. A list that is absent takes the fall-back: base4/base8 for the
 * first of each kind (NULL means the default table), otherwise the list before it. */
static void scaling(struct bits *b, unsigned lists, uint8_t sl4[6][16], uint8_t sl8[2][64],
                    const uint8_t (*base4)[16], const uint8_t (*base8)[64])
{
    for (unsigned i = 0; i < 8; i++) {
        const unsigned size = i < 6 ? 16 : 64, kind = i < 6 ? i / 3 : i - 6;
        const uint8_t *order = i < 6 ? zz4 : zz8;
        const uint8_t *def = i < 6 ? default4[kind] : default8[kind];
        uint8_t *out = i < 6 ? sl4[i] : sl8[kind];
        const unsigned present = i < lists ? u1(b) : 0;
        if (present) {
            uint8_t scan[64];
            int last = 8, next = 8;
            unsigned j;
            for (j = 0; j < size && !b->bad; j++) {
                if (next) {
                    const int32_t delta = se(b);
                    if (delta < -128 || delta > 127) b->bad = 1;
                    next = (last + delta + 256) % 256;
                    if (!j && !next) break;
                }
                scan[j] = (uint8_t)(next ? next : last);
                last = scan[j];
            }
            raster(out, !j && !next ? def : scan, order, size);
        } else if (i == 0 || i == 3 || i >= 6) {
            const uint8_t *from = i < 6 ? (base4 ? base4[i] : 0) : (base8 ? base8[kind] : 0);
            if (from) memcpy(out, from, size);
            else raster(out, def, order, size);
        } else
            memcpy(out, sl4[i - 1], size);
    }
}

static int is_high(unsigned profile)
{
    return profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
           profile == 83 || profile == 86 || profile == 118 || profile == 128;
}

/* ---- 7.3.2.1.1 ---- */
static int sps_rbsp(struct h264_stream *s, struct bits *b)
{
    struct h264_sps q;
    memset(&q, 0, sizeof q);
    q.profile_idc = (uint8_t)u(b, 8);
    u(b, 8);
    q.level_idc = (uint8_t)u(b, 8);
    const uint32_t id = ue_max(b, 31);
    q.chroma_format_idc = 1;
    memset(q.sl4, 16, sizeof q.sl4);
    memset(q.sl8, 16, sizeof q.sl8);
    if (is_high(q.profile_idc)) {
        q.chroma_format_idc = (uint8_t)ue_max(b, 3);
        if (q.chroma_format_idc != 1) return H264_UNSUPPORTED; /* the chip does 4:2:0 */
        const uint32_t luma = ue_max(b, 6), chroma = ue_max(b, 6);
        const unsigned bypass = u1(b);
        if (luma || chroma || bypass) return H264_UNSUPPORTED; /* 8 bits only */
        q.has_matrix = (uint8_t)u1(b);
        if (q.has_matrix) scaling(b, 8, q.sl4, q.sl8, 0, 0);
    }
    q.log2_max_frame_num_minus4 = (uint8_t)ue_max(b, 12);
    q.poc_type = (uint8_t)ue_max(b, 2);
    if (q.poc_type == 0)
        q.log2_max_poc_lsb_minus4 = (uint8_t)ue_max(b, 12);
    else if (q.poc_type == 1) {
        q.delta_pic_order_always_zero = (uint8_t)u1(b);
        q.offset_non_ref = se(b);
        q.offset_top_to_bottom = se(b);
        q.cycle = (uint8_t)ue_max(b, 255);
        for (unsigned i = 0; i < q.cycle; i++) q.offset_ref[i] = se(b);
    }
    q.max_num_ref_frames = (uint8_t)ue_max(b, 16);
    q.gaps_allowed = (uint8_t)u1(b);
    q.width_mbs = (uint16_t)(ue_max(b, 127) + 1); /* the chip stops at 2048 */
    const uint32_t units = ue_max(b, 127) + 1;
    q.frame_mbs_only = (uint8_t)u1(b);
    q.height_mbs = (uint16_t)(units * (2 - q.frame_mbs_only));
    if (!q.frame_mbs_only) q.mbaff = (uint8_t)u1(b);
    q.direct_8x8 = (uint8_t)u1(b);
    q.width = (uint16_t)(q.width_mbs * 16);
    q.height = (uint16_t)(q.height_mbs * 16);
    if (u1(b)) { /* cropping, in chroma units (7.4.2.1.1) */
        const uint32_t l = ue_max(b, 2048), r = ue_max(b, 2048), t = ue_max(b, 2048), bo = ue_max(b, 2048);
        const uint32_t x = 2 * (l + r), y = 2 * (2 - q.frame_mbs_only) * (t + bo);
        if (x >= q.width || y >= q.height) return H264_BAD;
        q.width = (uint16_t)(q.width - x);
        q.height = (uint16_t)(q.height - y);
    }
    if (b->bad) return H264_BAD;
    if (q.height_mbs > 128 || (uint32_t)q.width_mbs * q.height_mbs > 8192) return H264_UNSUPPORTED;
    q.valid = 1; /* the VUI that may follow is not needed */
    s->sps[id] = q;
    return H264_OK;
}

/* 7.2: is there anything left before the trailing bits? */
static int more_rbsp(const struct bits *b)
{
    size_t end = b->n;
    while (end && !b->p[end - 1]) end--;
    if (!end) return 0;
    unsigned stop = 0; /* position of the last set bit from the bottom of the last byte */
    while (!(b->p[end - 1] >> stop & 1)) stop++;
    if (b->at + 1 < end) return 1;
    /* The last byte may be unread: then only bits above its stop bit are data, and a stop bit at
     * the top of the byte means there is none left beyond what is still in hand. */
    if (b->at < end) return b->left > 0 || stop < 7;
    return b->left > stop + 1;
}

/* ---- 7.3.2.2 ---- */
static int pps_rbsp(struct h264_stream *s, struct bits *b)
{
    struct h264_pps q;
    memset(&q, 0, sizeof q);
    const uint32_t id = ue_max(b, 255);
    q.sps_id = (uint8_t)ue_max(b, 31);
    const struct h264_sps *sps = &s->sps[q.sps_id];
    if (!sps->valid) return H264_BAD;
    q.entropy = (uint8_t)u1(b);
    q.bottom_field_poc = (uint8_t)u1(b);
    if (ue(b)) return H264_UNSUPPORTED; /* slice groups: baseline only, unseen on the web */
    q.num_l0_minus1 = (uint8_t)ue_max(b, 31);
    q.num_l1_minus1 = (uint8_t)ue_max(b, 31);
    q.weighted_pred = (uint8_t)u1(b);
    q.weighted_bipred = (uint8_t)u(b, 2);
    q.qp_minus26 = (int8_t)se(b);
    se(b); /* pic_init_qs */
    q.chroma_qp_offset = (int8_t)se(b);
    q.second_chroma_qp_offset = q.chroma_qp_offset;
    q.deblock_control = (uint8_t)u1(b);
    q.constrained_intra = (uint8_t)u1(b);
    q.redundant = (uint8_t)u1(b);
    memcpy(q.sl4, sps->sl4, sizeof q.sl4);
    memcpy(q.sl8, sps->sl8, sizeof q.sl8);
    if (more_rbsp(b)) {
        q.transform_8x8 = (uint8_t)u1(b);
        if (u1(b))
            scaling(b, 6 + 2 * q.transform_8x8, q.sl4, q.sl8,
                    sps->has_matrix ? (const uint8_t (*)[16])sps->sl4 : 0, /* table 7-2, rules A and B */
                    sps->has_matrix ? (const uint8_t (*)[64])sps->sl8 : 0);
        q.second_chroma_qp_offset = (int8_t)se(b);
    }
    if (b->bad) return H264_BAD;
    q.valid = 1;
    s->pps[id] = q;
    return H264_OK;
}

int h264_parameter_set(struct h264_stream *s, const uint8_t *nal, size_t n)
{
    if (n < 4 || (nal[0] & 0x80)) return H264_BAD;
    struct bits b = { nal + 1, n - 1, 0, 0, 0, 0, 0 };
    switch (nal[0] & 0x1f) {
    case 7: return sps_rbsp(s, &b);
    case 8: return pps_rbsp(s, &b);
    default: return H264_BAD;
    }
}

/* ---- 7.3.3 ---- */
static void skip_weights(struct bits *b, unsigned entries)
{
    for (unsigned i = 0; i < entries && !b->bad; i++) {
        if (u1(b)) { se(b); se(b); }
        if (u1(b)) { se(b); se(b); se(b); se(b); }
    }
}

int h264_slice_header(const struct h264_stream *s, const uint8_t *nal, size_t n, struct h264_slice *q)
{
    memset(q, 0, sizeof *q);
    if (n < 2 || (nal[0] & 0x80)) return H264_BAD;
    q->nal_type = nal[0] & 0x1f;
    q->ref_idc = (nal[0] >> 5) & 3;
    if (q->nal_type != 1 && q->nal_type != 5) return q->nal_type >= 2 && q->nal_type <= 4 ? H264_UNSUPPORTED : H264_BAD;
    struct bits b = { nal + 1, n - 1, 0, 0, 0, 0, 0 };
    q->first_mb = ue_max(&b, 8191);
    q->slice_type = (uint8_t)(ue_max(&b, 9) % 5); /* 0 P, 1 B, 2 I, 3 SP, 4 SI */
    q->pps_id = (uint8_t)ue_max(&b, 255);
    const struct h264_pps *pps = &s->pps[q->pps_id];
    if (b.bad || !pps->valid || !s->sps[pps->sps_id].valid) return H264_BAD;
    const struct h264_sps *sps = &s->sps[pps->sps_id];
    const unsigned p = q->slice_type == 0 || q->slice_type == 3, bi = q->slice_type == 1;
    if (q->slice_type >= 3) return H264_UNSUPPORTED; /* SP and SI */

    q->frame_num = (uint16_t)u(&b, sps->log2_max_frame_num_minus4 + 4);
    if (!sps->frame_mbs_only && u1(&b)) return H264_UNSUPPORTED; /* field pictures */
    if (q->nal_type == 5) q->idr_pic_id = (uint16_t)ue_max(&b, 65535);
    if (sps->poc_type == 0) {
        q->poc_lsb = u(&b, sps->log2_max_poc_lsb_minus4 + 4);
        if (pps->bottom_field_poc) q->delta_poc_bottom = se(&b);
    } else if (sps->poc_type == 1 && !sps->delta_pic_order_always_zero) {
        q->delta_poc[0] = se(&b);
        if (pps->bottom_field_poc) q->delta_poc[1] = se(&b);
    }
    if (pps->redundant && ue(&b)) return H264_UNSUPPORTED;
    if (bi) u1(&b); /* direct_spatial_mv_pred */
    q->num_l0_minus1 = pps->num_l0_minus1;
    q->num_l1_minus1 = pps->num_l1_minus1;
    if ((p || bi) && u1(&b)) {
        q->num_l0_minus1 = (uint8_t)ue_max(&b, 31);
        if (bi) q->num_l1_minus1 = (uint8_t)ue_max(&b, 31);
    }
    for (unsigned list = 0; list < (p ? 1u : bi ? 2u : 0u); list++) { /* 7.3.3.1 */
        if (!u1(&b)) continue;
        for (unsigned i = 0;; i++) {
            const uint32_t idc = ue_max(&b, 3);
            if (b.bad || i > 64) return H264_BAD;
            if (idc == 3) break;
            ue(&b);
        }
    }
    if ((pps->weighted_pred && p) || (pps->weighted_bipred == 1 && bi)) { /* 7.3.3.2 */
        ue(&b);
        ue(&b);
        skip_weights(&b, q->num_l0_minus1 + 1u);
        if (bi) skip_weights(&b, q->num_l1_minus1 + 1u);
    }
    if (q->ref_idc) { /* 7.3.3.3 */
        if (q->nal_type == 5) {
            u1(&b); /* no_output_of_prior_pics */
            q->long_term_reference = (uint8_t)u1(&b);
        } else if ((q->adaptive_marking = (uint8_t)u1(&b))) {
            for (;;) {
                const uint32_t op = ue_max(&b, 6);
                if (b.bad) return H264_BAD;
                if (!op) break;
                if (q->mmco_count >= sizeof q->mmco / sizeof *q->mmco) return H264_BAD;
                q->mmco[q->mmco_count].op = (uint8_t)op;
                if (op == 1 || op == 3) q->mmco[q->mmco_count].a = ue(&b); /* difference_of_pic_nums_minus1 */
                if (op == 2) q->mmco[q->mmco_count].a = ue(&b);            /* long_term_pic_num */
                if (op == 3 || op == 6) q->mmco[q->mmco_count].b = ue_max(&b, 15);
                if (op == 4) q->mmco[q->mmco_count].b = ue_max(&b, 16);
                q->mmco_count++;
            }
        }
    }
    return b.bad ? H264_BAD : H264_OK;
}

static int has_mmco5(const struct h264_slice *s)
{
    for (unsigned i = 0; i < s->mmco_count; i++)
        if (s->mmco[i].op == 5) return 1;
    return 0;
}

/* ---- picture order count (8.2.1) and the current reference set ---- */
int h264_begin_picture(struct h264_dpb *d, const struct h264_sps *sps, const struct h264_slice *s,
                       struct h264_picture *pic)
{
    const int idr = s->nal_type == 5;
    const uint32_t max_frame_num = 1u << (sps->log2_max_frame_num_minus4 + 4);
    memset(pic, 0, sizeof *pic);
    if (!d->started && !idr) return H264_BAD; /* start at a key frame */
    if (idr) {
        memset(d, 0, sizeof *d);
        d->started = 1;
    } else if (s->frame_num != d->prev_frame_num && s->frame_num != (d->prev_frame_num + 1) % max_frame_num)
        return H264_UNSUPPORTED; /* gaps in frame_num: a lost picture, or a stream that leaves them out */
    pic->frame_num = s->frame_num;
    pic->new_sequence = (uint8_t)(idr || has_mmco5(s));

    int32_t top, bottom;
    const int32_t offset = idr ? 0 : (d->prev_mmco5 ? 0 : d->prev_frame_num_offset) +
                                     (d->prev_frame_num > s->frame_num ? (int32_t)max_frame_num : 0);
    if (sps->poc_type == 0) {
        const int32_t max = (int32_t)1 << (sps->log2_max_poc_lsb_minus4 + 4);
        const int32_t lsb = (int32_t)s->poc_lsb;
        int32_t msb = d->prev_poc_msb;
        if (lsb < d->prev_poc_lsb && d->prev_poc_lsb - lsb >= max / 2) msb += max;
        else if (lsb > d->prev_poc_lsb && lsb - d->prev_poc_lsb > max / 2) msb -= max;
        top = msb + lsb;
        bottom = top + s->delta_poc_bottom;
        if (s->ref_idc) { d->prev_poc_msb = msb; d->prev_poc_lsb = lsb; }
    } else if (sps->poc_type == 1) {
        uint32_t abs = sps->cycle ? (uint32_t)offset + s->frame_num : 0;
        if (!s->ref_idc && abs) abs--;
        uint32_t expected = 0; /* unsigned: a hostile stream may overflow it */
        if (abs) {
            uint32_t per_cycle = 0;
            for (unsigned i = 0; i < sps->cycle; i++) per_cycle += (uint32_t)sps->offset_ref[i];
            expected = (abs - 1) / sps->cycle * per_cycle;
            for (unsigned i = 0; i <= (abs - 1) % sps->cycle; i++) expected += (uint32_t)sps->offset_ref[i];
        }
        if (!s->ref_idc) expected += (uint32_t)sps->offset_non_ref;
        top = (int32_t)(expected + (uint32_t)s->delta_poc[0]);
        bottom = (int32_t)((uint32_t)top + (uint32_t)sps->offset_top_to_bottom + (uint32_t)s->delta_poc[1]);
    } else {
        top = bottom = idr ? 0 : 2 * (offset + s->frame_num) - (s->ref_idc ? 0 : 1);
    }
    d->prev_frame_num_offset = offset;
    pic->poc[0] = top;
    pic->poc[1] = bottom;

    const unsigned slots = (sps->max_num_ref_frames < 2 ? 2 : sps->max_num_ref_frames) + 1u;
    unsigned free_slot = slots;
    for (unsigned i = 0; i < 17; i++) {
        if (!d->f[i].ref) {
            if (i < free_slot) free_slot = i;
            continue;
        }
        if (pic->refs == 16 || i >= slots) return H264_BAD;
        pic->ref[pic->refs].slot = (uint8_t)i;
        pic->ref[pic->refs].is_long = d->f[i].ref == 2;
        pic->ref[pic->refs].idx = d->f[i].ref == 2 ? d->f[i].long_idx : d->f[i].frame_num;
        pic->ref[pic->refs].poc[0] = d->f[i].poc[0];
        pic->ref[pic->refs].poc[1] = d->f[i].poc[1];
        pic->refs++;
    }
    if (free_slot >= slots) return H264_BAD;
    pic->slot = (uint8_t)free_slot;
    return H264_OK;
}

/* FrameNumWrap (8.2.4.1) */
static int32_t wrapped(const struct h264_dpb *d, unsigned i, uint16_t current, uint32_t max)
{
    return (int32_t)d->f[i].frame_num - (d->f[i].frame_num > current ? (int32_t)max : 0);
}

static void drop_long(struct h264_dpb *d, uint32_t idx)
{
    for (unsigned i = 0; i < 17; i++)
        if (d->f[i].ref == 2 && d->f[i].long_idx == idx) d->f[i].ref = 0;
}

/* ---- 8.2.5 ---- */
int h264_end_picture(struct h264_dpb *d, const struct h264_sps *sps, const struct h264_slice *s,
                     struct h264_picture *pic)
{
    const uint32_t max = 1u << (sps->log2_max_frame_num_minus4 + 4);
    const int mmco5 = has_mmco5(s);
    d->prev_frame_num = mmco5 ? 0 : s->frame_num;
    d->prev_mmco5 = (uint8_t)mmco5;
    if (!s->ref_idc) return H264_OK;

    uint8_t current = 1;
    uint16_t long_idx = 0;
    if (s->nal_type == 5) {
        if (s->long_term_reference) { current = 2; d->max_long_idx_plus1 = 1; }
    } else if (s->adaptive_marking) {
        for (unsigned m = 0; m < s->mmco_count; m++) {
            const unsigned op = s->mmco[m].op;
            if (op == 1 || op == 3) {
                const int32_t wanted = (int32_t)s->frame_num - (int32_t)(s->mmco[m].a + 1);
                unsigned i = 0;
                while (i < 17 && !(d->f[i].ref == 1 && wrapped(d, i, s->frame_num, max) == wanted)) i++;
                if (i == 17) return H264_BAD;
                if (op == 1) d->f[i].ref = 0;
                else {
                    if (s->mmco[m].b >= d->max_long_idx_plus1) return H264_BAD;
                    drop_long(d, s->mmco[m].b);
                    d->f[i].ref = 2;
                    d->f[i].long_idx = (uint16_t)s->mmco[m].b;
                }
            } else if (op == 2)
                drop_long(d, s->mmco[m].a);
            else if (op == 4) {
                d->max_long_idx_plus1 = (uint16_t)s->mmco[m].b;
                for (unsigned i = 0; i < 17; i++)
                    if (d->f[i].ref == 2 && d->f[i].long_idx >= s->mmco[m].b) d->f[i].ref = 0;
            } else if (op == 5) {
                for (unsigned i = 0; i < 17; i++) d->f[i].ref = 0;
                d->max_long_idx_plus1 = 0;
            } else if (op == 6) {
                if (s->mmco[m].b >= d->max_long_idx_plus1) return H264_BAD;
                drop_long(d, s->mmco[m].b);
                current = 2;
                long_idx = (uint16_t)s->mmco[m].b;
            }
        }
    }

    /* 8.2.5.3: make room by dropping the oldest short-term frame. An adaptive stream must
     * already have left room; a broken one gets the same treatment instead of an overflow. */
    const unsigned limit = sps->max_num_ref_frames ? sps->max_num_ref_frames : 1;
    for (;;) {
        unsigned held = 0, oldest = 17;
        for (unsigned i = 0; i < 17; i++) {
            if (!d->f[i].ref || i == pic->slot) continue;
            held++;
            if (d->f[i].ref == 1 &&
                (oldest == 17 || wrapped(d, i, s->frame_num, max) < wrapped(d, oldest, s->frame_num, max)))
                oldest = i;
        }
        if (held < limit) break;
        if (oldest == 17) return H264_BAD;
        d->f[oldest].ref = 0;
    }

    if (mmco5) { /* 8.2.1: the picture itself restarts the counts */
        const int32_t low = pic->poc[0] < pic->poc[1] ? pic->poc[0] : pic->poc[1];
        pic->poc[0] -= low;
        pic->poc[1] -= low;
        d->prev_poc_msb = 0;
        d->prev_poc_lsb = pic->poc[0];
        d->prev_frame_num_offset = 0;
    }
    d->f[pic->slot].ref = current;
    d->f[pic->slot].frame_num = mmco5 ? 0 : s->frame_num;
    d->f[pic->slot].long_idx = long_idx;
    d->f[pic->slot].poc[0] = pic->poc[0];
    d->f[pic->slot].poc[1] = pic->poc[1];
    return H264_OK;
}

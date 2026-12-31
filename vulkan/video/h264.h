/* H.264 headers and reference pictures: what the chip's per-picture data needs, and no more.
 * Written from the H.264 specification (clause numbers in h264.c). Progressive frames only,
 * MBAFF included; field pictures are refused. SPDX-License-Identifier: MIT */
#ifndef TVKV_H264_H
#define TVKV_H264_H
#include <stddef.h>
#include <stdint.h>

enum { H264_OK = 0, H264_BAD = -1, H264_UNSUPPORTED = -2 };

struct h264_sps {
    uint8_t valid, profile_idc, level_idc, chroma_format_idc;
    uint8_t log2_max_frame_num_minus4, poc_type, log2_max_poc_lsb_minus4, delta_pic_order_always_zero;
    uint8_t max_num_ref_frames, gaps_allowed, frame_mbs_only, mbaff, direct_8x8, cycle, has_matrix;
    int32_t offset_non_ref, offset_top_to_bottom, offset_ref[255];
    uint16_t width_mbs, height_mbs, width, height; /* width and height after cropping */
    uint8_t sl4[6][16], sl8[2][64];                /* raster order */
};

struct h264_pps {
    uint8_t valid, sps_id, entropy, bottom_field_poc, num_l0_minus1, num_l1_minus1;
    uint8_t weighted_pred, weighted_bipred, deblock_control, constrained_intra, redundant, transform_8x8;
    int8_t qp_minus26, chroma_qp_offset, second_chroma_qp_offset;
    uint8_t sl4[6][16], sl8[2][64];
};

struct h264_stream {
    struct h264_sps sps[32];
    struct h264_pps pps[256];
};

struct h264_slice {
    uint8_t nal_type, ref_idc, slice_type, pps_id, num_l0_minus1, num_l1_minus1;
    uint8_t long_term_reference, adaptive_marking, mmco_count;
    uint16_t frame_num, idr_pic_id;
    uint32_t first_mb, poc_lsb;
    int32_t delta_poc_bottom, delta_poc[2];
    struct { uint8_t op; uint32_t a, b; } mmco[34];
};

struct h264_picture {
    uint8_t slot, refs, new_sequence; /* new_sequence: everything before it is shown first */
    uint16_t frame_num;
    int32_t poc[2];
    struct { uint8_t slot, is_long; uint16_t idx; int32_t poc[2]; } ref[16];
};

struct h264_dpb {
    struct { uint8_t ref; /* 0 free, 1 short term, 2 long term */ uint16_t frame_num, long_idx; int32_t poc[2]; } f[17];
    int32_t prev_poc_msb, prev_poc_lsb, prev_frame_num_offset;
    uint16_t prev_frame_num, max_long_idx_plus1;
    uint8_t prev_mmco5, started;
};

/* A sequence or picture parameter set, without its start code. */
int h264_parameter_set(struct h264_stream *, const uint8_t *nal, size_t n);
/* The header of a coded slice (NAL type 1 or 5). */
int h264_slice_header(const struct h264_stream *, const uint8_t *nal, size_t n, struct h264_slice *);
/* Before decoding a picture: its order count, where to put it, and what it may refer to. */
int h264_begin_picture(struct h264_dpb *, const struct h264_sps *, const struct h264_slice *, struct h264_picture *);
/* After decoding it: reference marking. */
int h264_end_picture(struct h264_dpb *, const struct h264_sps *, const struct h264_slice *, struct h264_picture *);
#endif

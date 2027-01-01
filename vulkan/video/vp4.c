/*
 * Ported from Mesa: src/gallium/drivers/nouveau/nouveau_vp3_video.c, _bsp.c, _vp.c and
 * nv50/nv98_video.c, _bsp.c, _vp.c, _ppp.c, H.264 parts only.
 *
 * Copyright 2011-2013 Maarten Lankhorst, Ilia Mirkin
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */
#include "vp4.h"
#include <string.h>

#define SLICE_SIZE 0x200u
#define TILE 1024u /* NV50_TILE_SIZE(0x20) */

static uint32_t up(uint32_t v, uint32_t to) { return (v + to - 1) / to * to; }

void vp4_open(struct vp4_stream *v, const struct h264_sps *sps)
{
    const uint32_t width = sps->width_mbs * 16u, height = sps->height_mbs * 16u;
    memset(v, 0, sizeof *v);
    v->mbw = sps->width_mbs;
    v->mbh = sps->height_mbs;
    v->max_refs = sps->max_num_ref_frames < 2 ? 2 : sps->max_num_ref_frames;
    const uint32_t half = (height + 31) / 32;
    v->tmp_stride = 16 * ((width + 31) / 32) * up(height, 64) * 3 / 2;
    v->ref_stride = v->mbw * 16 * (half * 32 + up(height, 64) / 2);
    v->ref_bytes = v->ref_stride * (v->max_refs + 2) + v->tmp_stride * (v->max_refs + 1);
    v->luma_pitch = up(width, 64);
    v->luma_layer = up(up(height / 2, 16) * v->luma_pitch, TILE);
    v->chroma_pitch = up(width, 64);
    v->chroma_layer = up(up(height / 4, 16) * v->chroma_pitch, TILE);
}

static uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int vp4_firmware(const uint8_t *file, size_t n, uint8_t out[VP4_FW_BYTES], uint32_t *fw_sizes)
{
    if (n < 8 || n >= VP4_FW_BYTES || (n & 0xff)) return -1;
    /* Trailing copies of the last word are padding. */
    size_t at = n - 4;
    while (at >= 4 && word(file + at - 4) == word(file + n - 4)) at -= 4;
    const size_t used = at; /* Mesa: end of the last word that differs */
    if ((used & 0xff) != 0x70 || used < 0x370) return -1;
    memset(out, 0, VP4_FW_BYTES);
    memcpy(out, file, n);
    *fw_sizes = 0x370u << 16 | (uint32_t)(used - 0x370);
    return 0;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static void sizes(const struct vp4_stream *v, uint32_t slices, uint32_t *slice, uint32_t *bucket, uint32_t *ring)
{
    *slice = SLICE_SIZE * slices >> 8;
    *bucket = v->mbw * 3;
    *ring = (VP4_INTER_BYTES >> 8) - *bucket - *slice;
}

/* struct h264_picparm_bsp, at 0 */
static void picparm_bsp(uint8_t *p, const struct vp4_stream *v, const struct h264_sps *sps,
                        const struct h264_pps *pps, const struct h264_slice *s)
{
    const uint32_t w[23] = {
        sps->chroma_format_idc, sps->log2_max_frame_num_minus4, sps->poc_type, sps->log2_max_poc_lsb_minus4,
        sps->delta_pic_order_always_zero, sps->frame_mbs_only, sps->direct_8x8, v->mbw, v->mbh,
        pps->entropy, pps->bottom_field_poc, 0, 0, 0, s->num_l0_minus1, s->num_l1_minus1,
        pps->weighted_pred, pps->weighted_bipred, (uint32_t)pps->qp_minus26, pps->deblock_control,
        pps->redundant, pps->transform_8x8, sps->mbaff,
    };
    for (unsigned i = 0; i < 23; i++) put32(p + 4 * i, w[i]);
}

/* struct h264_picparm_vp, at 0x200. Bit fields are packed by hand, as GCC lays them out. */
static void picparm_vp(uint8_t *p, const struct vp4_stream *v, const struct h264_sps *sps,
                       const struct h264_pps *pps, const struct h264_slice *s,
                       const struct h264_picture *pic, uint32_t slices)
{
    uint32_t slice, bucket, ring;
    sizes(v, slices, &slice, &bucket, &ring);
    const uint32_t height = v->mbh * 16;
    const uint32_t y2 = (height + 31) / 32 * v->mbw, cbcr = y2 * 2, cbcr2 = cbcr + v->mbw * (up(height, 64) >> 6);
    put16(p, v->mbw);
    put16(p + 2, v->mbh);
    put32(p + 4, v->mbw * 16);
    put32(p + 8, v->mbw * 16);
    const uint32_t ofs[6] = { 0, y2, 0, cbcr, cbcr2, cbcr };
    for (unsigned i = 0; i < 6; i++) put32(p + 0x0c + 4 * i, ofs[i]);
    put32(p + 0x24, v->tmp_stride >> 8);
    put32(p + 0x28, bucket);
    put32(p + 0x2c, ring);
    put32(p + 0x30,
          (uint32_t)sps->mbaff | (uint32_t)sps->direct_8x8 << 1 | (uint32_t)pps->weighted_pred << 2 |
          (uint32_t)pps->constrained_intra << 3 | (uint32_t)(s->ref_idc != 0) << 4 |
          (sps->log2_max_frame_num_minus4 & 15u) << 8 | (sps->chroma_format_idc & 3u) << 12 |
          (sps->poc_type & 3u) << 14 | ((uint32_t)pps->qp_minus26 & 63u) << 16 |
          ((uint32_t)pps->chroma_qp_offset & 31u) << 22 | ((uint32_t)pps->second_chroma_qp_offset & 31u) << 27);
    put32(p + 0x34, pps->weighted_bipred | (uint32_t)pic->slot << 9 | (uint32_t)pic->frame_num << 14);
    put32(p + 0x38, (uint32_t)pic->poc[0]);
    put32(p + 0x3c, (uint32_t)pic->poc[1]);
    for (unsigned j = 0; j < pic->refs; j++) {
        uint8_t *r = p + 0x40 + 16 * j;
        const uint32_t mark = 1u + pic->ref[j].is_long;
        put32(r, (j + 1) | (uint32_t)pic->ref[j].slot << 7 | 3u << 12 | (uint32_t)pic->ref[j].is_long << 14 |
                 mark << 17 | mark << 21);
        put32(r + 4, (uint32_t)pic->ref[j].poc[0]);
        put32(r + 8, (uint32_t)pic->ref[j].poc[1]);
        put32(r + 12, pic->ref[j].idx);
    }
    memcpy(p + 0x140, pps->sl4, sizeof pps->sl4);
    memcpy(p + 0x1a0, pps->sl8, sizeof pps->sl8);
}

size_t vp4_picture(uint8_t *bsp, size_t cap, const struct vp4_stream *v, const struct h264_sps *sps,
                   const struct h264_pps *pps, const struct h264_slice *first, const struct h264_picture *pic,
                   const uint8_t *const *slice, const size_t *bytes, uint32_t slices)
{
    static const uint8_t start[3] = { 0, 0, 1 };
    static const uint8_t end[16] = { 0, 0, 1, 0x0b, 0, 0, 0, 0, 0, 0, 1, 0x0b, 0, 0, 0, 0 };
    if (!slices || slices > 0xfff || cap < VP4_BSP_HEADER + sizeof end) return 0;
    size_t at = VP4_BSP_HEADER;
    for (uint32_t i = 0; i < slices; i++) {
        const size_t room = cap - sizeof end - at;
        if (room < sizeof start || bytes[i] > room - sizeof start) return 0;
        memcpy(bsp + at, start, sizeof start);
        memcpy(bsp + at + sizeof start, slice[i], bytes[i]);
        at += sizeof start + bytes[i];
    }
    memcpy(bsp + at, end, sizeof end);
    at += sizeof end;

    memset(bsp, 0, VP4_BSP_HEADER); /* also clears the engines' status block at 0x500 */
    picparm_bsp(bsp, v, sps, pps, first);
    put32(bsp + 0x100, (uint32_t)(at - VP4_BSP_HEADER)); /* strparm_bsp.w0[0]: stream length */
    put32(bsp + 0x110, 1);                               /* strparm_bsp.w1[0] */
    picparm_vp(bsp + 0x200, v, sps, pps, first, pic, slices);
    return at;
}

/* NV04-style method header: count, subchannel, method. */
static uint32_t emit(uint32_t *out, uint32_t n, uint32_t sub, uint32_t method, const uint32_t *data, uint32_t count)
{
    out[n++] = count << 18 | sub << 13 | method;
    for (uint32_t i = 0; i < count; i++) out[n++] = data[i];
    return n;
}
#define SEND(sub, method, ...) do { const uint32_t d_[] = { __VA_ARGS__ }; \
    n = emit(out, n, sub, method, d_, (uint32_t)(sizeof d_ / 4)); } while (0)

enum { BSP = 5, VP = 6, PPP = 7, VRAM = 0xbeef0201 };

uint32_t vp4_setup_commands(uint32_t *out)
{
    uint32_t n = 0;
    SEND(BSP, 0x000, 0xbeef85b1);
    SEND(BSP, 0x180, VRAM, VRAM, VRAM, VRAM, VRAM);
    SEND(VP, 0x000, 0xbeef85b2);
    SEND(VP, 0x180, VRAM, VRAM, VRAM, VRAM, VRAM, VRAM);
    SEND(PPP, 0x000, 0xbeef85b3);
    SEND(PPP, 0x180, VRAM, VRAM, VRAM, VRAM, VRAM);
    SEND(BSP, 0x200, 3, 0); /* codec H.264, no timeout */
    SEND(VP, 0x200, 3, 0);
    SEND(PPP, 0x200, 3, 0);
    return n;
}

uint32_t vp4_picture_commands(uint32_t *out, const struct vp4_stream *v, const struct vp4_buffers *b,
                              const struct h264_picture *pic, uint32_t slices,
                              uint32_t sequence, uint32_t fw_sizes)
{
    uint32_t n = 0, slice, bucket, ring;
    sizes(v, slices, &slice, &bucket, &ring);
    const uint32_t bsp = b->bsp >> 8, inter = b->inter >> 8, comm = b->comm >> 8;
    const uint32_t step = v->ref_stride >> 8, ref = b->ref >> 8;
    const uint32_t target = ref + step * pic->slot;
    /* slice count in bits 4..15; 3 = H.264; bit 17 = watchdog */
    SEND(BSP, 0x700, (slices << 4 & 0xfff0) | 1u << 17 | 3, bsp + 1, bsp + 7, comm, sequence);
    SEND(BSP, 0x400, bsp, inter, slice << 8, inter + slice + bucket, ring << 8, inter + slice, bucket << 8, 0);
    SEND(BSP, 0x300, 0);

    /* Unused entries repeat the last reference; with none, a spare picture. */
    uint32_t list[16], last = ref + step * (v->max_refs + 1);
    for (uint32_t i = 0; i < 16; i++) {
        if (i < pic->refs) last = ref + step * pic->ref[i].slot;
        list[i] = last;
    }
    SEND(VP, 0x700, 0x1113, sequence, 0, fw_sizes, bsp + 2, inter, inter + slice + bucket);
    SEND(VP, 0x71c, ref + step * (v->max_refs + 2), inter + slice);
    SEND(VP, 0x724, comm, b->fw >> 8, target, list[0], list[1]);
    if (v->max_refs > 2) n = emit(out, n, VP, 0x400, list + 2, v->max_refs - 2);
    SEND(VP, 0x438, slices);
    SEND(VP, 0x300, 0);

    const uint32_t height = v->mbh * 16;
    const uint32_t y2 = (height + 31) / 32 * v->mbw, cbcr = y2 * 2, cbcr2 = cbcr + v->mbw * (up(height, 64) >> 6);
    SEND(PPP, 0x700, v->mbw << 24 | v->mbw << 16 | 0x1413, v->mbw << 24 | v->mbw << 16 | v->mbh << 8 | v->mbw,
         target, target + y2, target + cbcr, target + cbcr2,
         b->luma >> 8, (b->luma + v->luma_layer) >> 8, b->chroma >> 8, (b->chroma + v->chroma_layer) >> 8);
    SEND(PPP, 0x734, sequence, 0x10);
    SEND(PPP, 0x300, 0);
    return n;
}

/* What the MCP89's three engines are given for one H.264 picture. Ported from Mesa's
 * nouveau_vp3_video{,_bsp,_vp}.c and nv98_video{,_bsp,_vp,_ppp}.c (MIT, see vp4.c). */
#ifndef TVKV_VP4_H
#define TVKV_VP4_H
#include "h264.h"

#define VP4_BSP_HEADER 0x700u  /* picture data; the slices follow */
#define VP4_BSP_BYTES (1u << 20)
#define VP4_INTER_BYTES (4u << 20)
#define VP4_FW_BYTES 0x4000u

struct vp4_stream {
    uint32_t mbw, mbh, max_refs, tmp_stride, ref_stride, ref_bytes;
    /* Output picture: NV12, each plane as two fields (layer 0 top, layer 1 bottom),
     * memory kind 0x70, tile mode 0x20. */
    uint32_t luma_pitch, luma_layer, chroma_pitch, chroma_layer;
};

/* GPU virtual addresses, all multiples of 256. */
struct vp4_buffers {
    uint32_t bsp, inter, fw, ref, luma, chroma;
    uint32_t comm; /* the engines' status, struct comm: 0x200 bytes, 0x100 aligned */
};

void vp4_open(struct vp4_stream *, const struct h264_sps *);
/* Copy vuc-h264-0 into the 16 KiB firmware buffer. 0 on success. */
int vp4_firmware(const uint8_t *file, size_t n, uint8_t out[VP4_FW_BYTES], uint32_t *fw_sizes);
/* Fill a BSP buffer for one picture from its slices (NAL units without start codes).
 * Returns the bytes used, or 0 when they do not fit. */
size_t vp4_picture(uint8_t *bsp, size_t cap, const struct vp4_stream *, const struct h264_sps *,
                   const struct h264_pps *, const struct h264_slice *first, const struct h264_picture *,
                   const uint8_t *const *slice, const size_t *bytes, uint32_t slices);
/* Command words for the channel. Each returns the number of words written. */
uint32_t vp4_setup_commands(uint32_t *out); /* once, after the channel is made */
uint32_t vp4_picture_commands(uint32_t *out, const struct vp4_stream *, const struct vp4_buffers *,
                              const struct h264_picture *, uint32_t slices,
                              uint32_t sequence, uint32_t fw_sizes);
#define VP4_SETUP_WORDS 34u
#define VP4_PICTURE_WORDS 96u
#endif

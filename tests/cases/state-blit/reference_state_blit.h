/* SPDX-License-Identifier: MIT
 * Independent CPU references for the state-blit pixel cases
 * (tests/cases/state-blit). Derived ONLY from the public Metal
 * semantics, stated here from first principles:
 *  - The render target is 64x48, RGBA8Unorm byte order R,G,B,A, cleared
 *    to opaque blue (0,0,255,255), the convention of metal/tests/reference.h.
 *  - A pixel is written iff its center lies inside the viewport rectangle
 *    AND inside the scissor rectangle (pixel-index test) AND inside the
 *    drawn triangle. No depth attachment is used, so draws apply in
 *    submission order (painter's order).
 *  - MTLViewport maps NDC [-1,1] onto [origin, origin+size); NDC y up,
 *    viewport y down. Pixel centers sit at index+0.5. Metal also clips
 *    rasterization to the viewport rectangle itself (the viewport is
 *    the portion of the render target that is drawn to).
 *  - Indexed draws fetch index[i] + baseVertex. Instanced draws repeat
 *    the vertex stream per instance; inst_v shifts x by 0.5*instance_id.
 *  - setBytes supplies the constant buffer bytes verbatim; the documented
 *    limit is 4096 bytes (MTLRenderCommandEncoder setBytes documentation).
 *  - Blit copies are plain byte/region copies with the given offsets;
 *    buffer-to-texture honours sourceBytesPerRow, skipping row padding.
 * Nothing here calls the piece-1 conversion tables or any driver code.
 */
#include <stdint.h>
#include <string.h>

enum { SB_W = 64, SB_H = 48 };
static const uint8_t SB_CLEAR[4]  = {0, 0, 255, 255};
static const uint8_t SB_RED[4]    = {255, 0, 0, 255};
static const uint8_t SB_GREEN[4]  = {0, 255, 0, 255};
static const uint8_t SB_YELLOW[4] = {255, 255, 0, 255};
static const uint8_t SB_MAGENTA[4]= {255, 0, 255, 255};
static const uint8_t SB_CYAN[4]   = {0, 255, 255, 255};
static const uint8_t SB_WHITE[4]  = {255, 255, 255, 255};

static void sb_px(uint8_t rgba[4], const uint8_t c[4]) { memcpy(rgba, c, 4); }
static int sb_in(int v, int lo, int hi) { return v >= lo && v < hi; } /* [lo,hi) */

/* --- scissor (full viewport, one big red triangle unless noted) --- */
static void sb_exp_scissor_inside(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, SB_RED); }
static void sb_exp_scissor_partial(int x, int y, uint8_t rgba[4])
{ sb_px(rgba, (sb_in(x,20,44) && sb_in(y,10,26)) ? SB_RED : SB_CLEAR); }
/* Triangle covers only the bottom-right; scissor is the top-left 16x16,
 * so the intersection is empty and nothing is drawn. */
static void sb_exp_scissor_excluding(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, SB_CLEAR); }

/* --- viewport (full scissor, one big red triangle) --- */
static void sb_exp_viewport_full(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, SB_RED); }
static void sb_exp_viewport_subrect(int x, int y, uint8_t rgba[4])
{ sb_px(rgba, (sb_in(x,16,48) && sb_in(y,12,36)) ? SB_RED : SB_CLEAR); }
static void sb_exp_viewport_offset(int x, int y, uint8_t rgba[4])
{ sb_px(rgba, (sb_in(x,8,56) && sb_in(y,4,44)) ? SB_RED : SB_CLEAR); }

/* --- indexed draws: left quad green, right quad yellow --- */
static void sb_exp_index_quads(int x, int y, uint8_t rgba[4])
{ (void)y; sb_px(rgba, x < 32 ? SB_GREEN : SB_YELLOW); }
/* baseVertex=4 skips the full-screen magenta quad: only the left green
 * quad is fetched; the right half is never drawn. */
static void sb_exp_base_vertex(int x, int y, uint8_t rgba[4])
{ (void)y; sb_px(rgba, x < 32 ? SB_GREEN : SB_CLEAR); }

/* --- instancing: 16-pixel strips; instance colors R,G,Y,W --- */
static void sb_exp_instancing_count1(int x, int y, uint8_t rgba[4])
{ (void)y; sb_px(rgba, x < 16 ? SB_RED : SB_CLEAR); }
static void sb_exp_instancing_count4(int x, int y, uint8_t rgba[4])
{
    static const uint8_t (*cols[4])[4] = {&SB_RED, &SB_GREEN, &SB_YELLOW, &SB_WHITE};
    (void)y; sb_px(rgba, *cols[x / 16]);
}

/* --- setBytes: one big triangle in the supplied tint --- */
static void sb_exp_setbytes_4(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, SB_MAGENTA); }        /* packed uint 0xFFFF00FF */
static void sb_exp_setbytes_16(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, (const uint8_t[]){64,128,191,255}); } /* float4 .25,.5,.75,1 */
static void sb_exp_setbytes_4096(int x, int y, uint8_t rgba[4])
{ (void)x; (void)y; sb_px(rgba, SB_CYAN); }

/* --- blit references: dst starts prefilled, copy applies on top --- */
static void sb_blit_pattern(uint8_t *dst, int n) { for (int i=0;i<n;i++) dst[i]=(uint8_t)(i*7+3); }

static void sb_ref_blit_buffer_full(uint8_t dst[256])
{ uint8_t src[256]; sb_blit_pattern(src,256); memset(dst,0xAA,256); memcpy(dst,src,256); }
static void sb_ref_blit_buffer_src_offset(uint8_t dst[256])
{ uint8_t src[256]; sb_blit_pattern(src,256); memset(dst,0xAA,256); memcpy(dst,src+16,64); }
static void sb_ref_blit_buffer_dst_offset(uint8_t dst[256])
{ uint8_t src[256]; sb_blit_pattern(src,256); memset(dst,0xAA,256); memcpy(dst+32,src,64); }

/* Textures are 16x16 RGBA8, texel (x,y) at byte 4*(y*16+x). */
static void sb_tex_pattern(uint8_t *t)
{ for (int y=0;y<16;y++) for (int x=0;x<16;x++) {
    uint8_t *p=t+4*(y*16+x); p[0]=(uint8_t)(x*16); p[1]=(uint8_t)(y*16); p[2]=128; p[3]=255; } }
static void sb_ref_blit_texture_subrect(uint8_t dst[16*16*4])
{
    uint8_t src[16*16*4]; sb_tex_pattern(src);
    for (int i=0;i<16*16;i++) { dst[4*i]=9; dst[4*i+1]=9; dst[4*i+2]=9; dst[4*i+3]=255; }
    for (int y=0;y<8;y++) for (int x=0;x<8;x++)
        memcpy(dst+4*((y+3)*16+(x+2)), src+4*((y+4)*16+(x+4)), 4);
}
/* 8x4 image in a buffer with 40-byte rows (32 data + 8 pad). */
static void sb_ref_blit_buffer_to_texture(uint8_t dst[8*4*4])
{
    uint8_t buf[40*4];
    for (int i=0;i<(int)sizeof buf;i++) buf[i]=0xEE;
    for (int y=0;y<4;y++) for (int x=0;x<8;x++) {
        uint8_t *p=buf+y*40+x*4; p[0]=(uint8_t)(x*32); p[1]=(uint8_t)(y*64); p[2]=77; p[3]=255; }
    for (int y=0;y<4;y++) memcpy(dst+y*32, buf+y*40, 32);
}

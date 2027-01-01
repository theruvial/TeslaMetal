/* Decode an H.264 elementary stream (Annex B) on the MCP89's engines, through TVKGPU's requests.
 * The engines must already have their firmware (request 3). SPDX-License-Identifier: MIT */
#ifndef TVKV_DECODE_H
#define TVKV_DECODE_H
#include "../core/tvk_abi.h"
#include <stddef.h>
#include <stdint.h>

/* How requests reach the kext: IOKit on the Mac, the real core over plain memory in the tests. */
struct tvkv_gpu {
    void *ctx;
    /* A tvk_status, or negative when the request never got through. */
    int (*call)(void *ctx, const struct tvk_hdr *request, void *reply, size_t size);
    /* The program's view of a buffer the last BUFFER_MAP allowed, or null. */
    void *(*map)(void *ctx, uint32_t map_type);
    /* Nanoseconds from any fixed start, for the time breakdown. May be null. */
    uint64_t (*now)(void *ctx);
};

struct tvkv_frame {
    uint32_t index;          /* in decoding order */
    int32_t poc, sequence;   /* display order: by sequence, then poc */
    /* What nv12 holds, after cropping (made even). A stream can change its picture size, so these can differ from
     * one picture to the next: a callback that sized its own buffers for the first picture must check every one. */
    uint32_t width, height;
    const uint8_t *nv12;     /* the two fields woven and the tiling undone */
    const uint8_t *luma, *chroma; /* as the chip wrote them */
    size_t luma_bytes, chroma_bytes;
    uint32_t bsp_status, vp_status, vp_stage; /* what the engines reported */
    /* Where this picture's time went: building the engines' input, the kext taking the
     * submission, waiting (which includes the kext copying the result back), and undoing
     * the tiling. */
    uint64_t ns_prepare, ns_submit, ns_wait, ns_copy;
    uint64_t ns_part[5]; /* with TVKV_SPLIT: from submission to done, see TVKV_PARTS */
    int system;          /* the pictures are in system memory */
};

/* Put the pictures and the engines' status in system memory, which the program reads with no
 * copy by the kext. Falls back to video memory if the kext refuses. */
#define TVKV_SYSTEM_PICTURES 1u
/* One engine per submission, to time them: BSP, VP, PPP, then a submission that does nothing
 * (the round trip), then one that only brings the pictures back (round trip and copy). */
#define TVKV_SPLIT 2u
/* Start the next picture before undoing the tiling of this one. Ignored with TVKV_SPLIT. */
#define TVKV_OVERLAP 4u
#define TVKV_PARTS 5

enum { TVKV_PREPARE, TVKV_SUBMIT, TVKV_WAIT, TVKV_COPY, TVKV_WRITE, TVKV_PART, TVKV_STAGES = TVKV_PART + TVKV_PARTS };

/* Sums over the pictures after the first, which carries the setting up. With a period, a
 * picture is late when it is not ready one period after the last was due. */
struct tvkv_timing {
    uint64_t period_ns; /* 0: as fast as possible */
    uint64_t began_ns, total[TVKV_STAGES], worst[TVKV_STAGES];
    uint32_t frames, late;
};

/* Count a picture, `write_ns` being what the caller spent saving it. Returns how long to
 * sleep before the next one. */
uint64_t tvkv_timing_add(struct tvkv_timing *, const struct tvkv_frame *, uint64_t write_ns, uint64_t now_ns);

/* 0 when every picture, or `limit` of them, was decoded and handed to `frame` (which stops the
 * decode by returning nonzero). Otherwise `why` says what went wrong. */
int tvkv_decode_stream(const struct tvkv_gpu *, const uint8_t *stream, size_t bytes,
                       const uint8_t *firmware, size_t firmware_bytes, uint32_t limit, uint32_t flags,
                       int (*frame)(void *ctx, const struct tvkv_frame *), void *ctx, char why[160]);
#endif

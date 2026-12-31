/* See decode.h. One channel, one picture at a time: submit, wait, hand the picture out. The stream
 * is untrusted (web video); h264.c checks what it reads and the kext checks every request.
 * Buffers and the channel are left for the kext to reclaim when the program's connection closes.
 * SPDX-License-Identifier: MIT */
#include "decode.h"
#include "vp4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SLICES 256u
#define CMD_BYTES 0x1000u
#define WAIT_NS 1000000000ull
#define WAIT_TRIES 4

enum { BSP, INTER, FW, REF, LUMA, CHROMA, CMD, BUFFERS };

struct decoder {
    const struct tvkv_gpu *gpu;
    struct h264_stream headers;
    struct h264_dpb dpb;
    struct vp4_stream v;
    struct { uint32_t handle; uint64_t va, size; void *map; } b[BUFFERS];
    uint32_t channel, fw_sizes, sequence, pictures, display_sequence, limit;
    int open, need_setup, complained;
    char complaint[96];
    const uint8_t *fw;
    size_t fw_bytes;
    const uint8_t *slice[MAX_SLICES];
    size_t bytes[MAX_SLICES];
    uint32_t slices;
    struct h264_slice first;
    uint8_t *nv12;
    int (*frame)(void *, const struct tvkv_frame *);
    void *ctx;
    char *why;
};

uint64_t tvkv_timing_add(struct tvkv_timing *t, const struct tvkv_frame *f, uint64_t write_ns, uint64_t now_ns)
{
    if (!f->index) {
        t->began_ns = now_ns;
        return 0;
    }
    const uint64_t ns[TVKV_STAGES] = { f->ns_prepare, f->ns_submit, f->ns_wait, f->ns_copy, write_ns };
    for (int i = 0; i < TVKV_STAGES; i++) {
        t->total[i] += ns[i];
        if (ns[i] > t->worst[i]) t->worst[i] = ns[i];
    }
    t->frames++;
    if (!t->period_ns) return 0;
    const uint64_t due = t->began_ns + t->frames * t->period_ns;
    if (now_ns > due) {
        t->late++;
        return 0;
    }
    return due - now_ns;
}

static int fail(struct decoder *d, const char *what, int code)
{
    snprintf(d->why, 160, "%s (%d)", what, code);
    return -1;
}

static uint64_t clock_of(const struct decoder *d)
{
    return d->gpu->now ? d->gpu->now(d->gpu->ctx) : 0;
}

static int ask(struct decoder *d, struct tvk_hdr *q, uint16_t op, uint32_t size, void *reply, size_t reply_size)
{
    q->magic = TVK_MAGIC;
    q->version = TVK_ABI_VERSION;
    q->op = op;
    q->size = size;
    return d->gpu->call(d->gpu->ctx, q, reply, reply_size);
}

static int buffer(struct decoder *d, int which, uint64_t size, uint32_t domain, uint32_t access)
{
    struct tvk_buffer_create_req q = { .size = size, .align = TVK_PAGE_SIZE, .domain = domain };
    struct tvk_buffer_reply r;
    int rc = ask(d, &q.hdr, TVK_OP_BUFFER_CREATE, sizeof q, &r, sizeof r);
    if (rc) return fail(d, "no memory for a decoder buffer", rc);
    if (r.gpu_va + r.size > 1ull << 40 || (r.gpu_va & 0xff)) return fail(d, "buffer address out of the engines' reach", 0);
    d->b[which].handle = r.handle;
    d->b[which].va = r.gpu_va;
    d->b[which].size = r.size;
    if (!access) return 0;
    struct tvk_map_req m = { .handle = r.handle, .access = access };
    struct tvk_map_reply mr;
    rc = ask(d, &m.hdr, TVK_OP_BUFFER_MAP, sizeof m, &mr, sizeof mr);
    if (rc) return fail(d, "the kext would not map a buffer", rc);
    if (!(d->b[which].map = d->gpu->map(d->gpu->ctx, mr.map_type))) return fail(d, "could not map a buffer", 0);
    return 0;
}

static int open_decoder(struct decoder *d)
{
    const uint32_t rw = TVK_ACCESS_READ | TVK_ACCESS_WRITE, ro = TVK_ACCESS_READ;
    if (buffer(d, BSP, VP4_BSP_BYTES, TVK_DOMAIN_VRAM, rw) || buffer(d, INTER, VP4_INTER_BYTES, TVK_DOMAIN_VRAM, 0) ||
        buffer(d, FW, VP4_FW_BYTES, TVK_DOMAIN_VRAM, rw) || buffer(d, REF, d->v.ref_bytes, TVK_DOMAIN_VRAM, 0) ||
        buffer(d, LUMA, 2ull * d->v.luma_layer, TVK_DOMAIN_VRAM, ro) ||
        buffer(d, CHROMA, 2ull * d->v.chroma_layer, TVK_DOMAIN_VRAM, ro) ||
        buffer(d, CMD, CMD_BYTES, TVK_DOMAIN_GART, rw))
        return -1;
    if (vp4_firmware(d->fw, d->fw_bytes, d->b[FW].map, &d->fw_sizes))
        return fail(d, "the H.264 firmware file is not the expected one", 0);
    struct tvk_channel_create_req c = { .object_count = 3,
        .objects = { { 0xbeef85b1, TVK_CLASS_MSVLD }, { 0xbeef85b2, TVK_CLASS_MSPDEC },
                     { 0xbeef85b3, TVK_CLASS_MSPPP } } };
    struct tvk_channel_reply r;
    const int rc = ask(d, &c.hdr, TVK_OP_CHANNEL_CREATE, sizeof c, &r, sizeof r);
    if (rc) return fail(d, "the kext would not make a video channel", rc);
    d->channel = r.channel;
    d->need_setup = 1;
    d->sequence = 1;
    d->open = 1;
    return 0;
}

static int submit(struct decoder *d, const struct h264_picture *pic)
{
    static const uint32_t access[BUFFERS] = {
        [BSP] = TVK_ACCESS_READ | TVK_ACCESS_WRITE, [INTER] = TVK_ACCESS_READ | TVK_ACCESS_WRITE,
        [FW] = TVK_ACCESS_READ, [REF] = TVK_ACCESS_READ | TVK_ACCESS_WRITE, [LUMA] = TVK_ACCESS_WRITE,
        [CHROMA] = TVK_ACCESS_WRITE, [CMD] = TVK_ACCESS_READ };
    const struct vp4_buffers at = { (uint32_t)d->b[BSP].va, (uint32_t)d->b[INTER].va, (uint32_t)d->b[FW].va,
                                    (uint32_t)d->b[REF].va, (uint32_t)d->b[LUMA].va, (uint32_t)d->b[CHROMA].va };
    /* vp4 takes 32-bit addresses; TVKGPU's address space is below 4 GiB. */
    for (int i = 0; i < BUFFERS; i++)
        if (d->b[i].va + d->b[i].size > 1ull << 32) return fail(d, "a buffer is above 4 GiB", i);
    static struct tvk_submit_req q; /* 20 KiB */
    for (int attempt = 0; attempt < 2; attempt++) {
        uint32_t words[VP4_SETUP_WORDS + VP4_PICTURE_WORDS], n = 0;
        if (d->need_setup) n = vp4_setup_commands(words);
        n += vp4_picture_commands(words + n, &d->v, &at, pic, d->slices, d->sequence, d->fw_sizes);
        memcpy(d->b[CMD].map, words, 4ull * n);
        memset(&q, 0, sizeof q);
        q.channel = d->channel;
        q.buffer_count = BUFFERS;
        q.push_count = 1;
        for (int i = 0; i < BUFFERS; i++) q.buffers[i] = (struct tvk_submit_buffer){ d->b[i].handle, access[i] };
        q.pushes[0] = (struct tvk_push){ CMD, 0, 0, 4ull * n };
        struct tvk_submit_reply r;
        const int rc = ask(d, &q.hdr, TVK_OP_SUBMIT, sizeof q, &r, sizeof r);
        if (!rc) { d->need_setup = 0; return 0; }
        if (rc != TVK_E_REBIND) return fail(d, "the kext refused the picture", rc);
        d->need_setup = 1;
    }
    return fail(d, "the kext refused the picture twice", TVK_E_REBIND);
}

/* Tile mode 0x20 is blocks of 64 bytes by 16 rows; layer 0 holds the top field. */
static void weave(uint8_t *out, const uint8_t *in, uint32_t pitch, uint32_t layer, uint32_t width, uint32_t rows)
{
    for (uint32_t y = 0; y < rows; y++) {
        const uint8_t *field = in + (y & 1) * layer;
        const uint32_t row = y / 2;
        for (uint32_t x = 0; x < width; x += 64)
            memcpy(out + (size_t)y * width + x,
                   field + (size_t)(row / 16) * 16 * pitch + (x / 64) * 1024 + (row % 16) * 64,
                   width - x < 64 ? width - x : 64);
    }
}

/* Decode the slices gathered so far. 1: the caller has had enough. */
static int picture(struct decoder *d)
{
    if (!d->slices) return 0;
    const uint64_t began = clock_of(d);
    const struct h264_pps *pps = &d->headers.pps[d->first.pps_id];
    const struct h264_sps *sps = &d->headers.sps[pps->sps_id];
    struct vp4_stream v;
    vp4_open(&v, sps);
    if (!d->open) {
        d->v = v;
        if (open_decoder(d)) return -1;
    } else if (memcmp(&v, &d->v, sizeof v))
        return fail(d, "the picture size changes inside the stream", 0);
    struct h264_picture pic;
    int rc = h264_begin_picture(&d->dpb, sps, &d->first, &pic);
    if (rc) return fail(d, "the stream's reference pictures do not add up", rc);
    uint8_t *bsp = d->b[BSP].map;
    if (!vp4_picture(bsp, VP4_BSP_BYTES, &d->v, sps, pps, &d->first, &pic, d->slice, d->bytes, d->slices))
        return fail(d, "a picture is larger than the stream buffer", 0);
    d->sequence++;
    const uint64_t built = clock_of(d);
    if (submit(d, &pic)) return -1;
    const uint64_t sent = clock_of(d);

    struct tvk_wait_req w = { .handle = d->b[LUMA].handle, .flags = TVK_WAIT_WRITE, .timeout_ns = WAIT_NS };
    for (int t = 0; t < WAIT_TRIES; t++) {
        rc = ask(d, &w.hdr, TVK_OP_WAIT, sizeof w, 0, 0);
        if (rc != TVK_E_BUSY) break;
    }
    const uint64_t done = clock_of(d);
    /* struct comm in nouveau_vp3_video.h, at 0x500 of the stream buffer */
    const uint32_t *comm = (const uint32_t *)(bsp + 0x500), slot = d->sequence & 15;
    struct tvkv_frame f = { .bsp_status = comm[2 + slot], .vp_status = comm[0x108 / 4 + slot],
                            .vp_stage = comm[0x168 / 4] };
    if (rc) {
        snprintf(d->why, 160, "picture %u did not finish (%d): bsp %x vp %x stage %x", d->pictures, rc,
                 f.bsp_status, f.vp_status, f.vp_stage);
        return -1;
    }
    /* Not a reason to stop: the picture and the numbers are worth more than the first failure. */
    if (f.bsp_status != 2 && !d->complained++)
        snprintf(d->complaint, sizeof d->complaint, "the engines reported bsp %x vp %x stage %x at picture %u",
                 f.bsp_status, f.vp_status, f.vp_stage, d->pictures);
    rc = h264_end_picture(&d->dpb, sps, &d->first, &pic);
    if (rc) return fail(d, "the stream's reference marking does not add up", rc);
    d->display_sequence += pic.new_sequence;

    f.index = d->pictures++;
    f.ns_prepare = built - began;
    f.ns_submit = sent - built;
    f.ns_wait = done - sent;
    f.poc = pic.poc[0] < pic.poc[1] ? pic.poc[0] : pic.poc[1];
    f.sequence = (int32_t)d->display_sequence;
    f.width = sps->width & ~1u;
    f.height = sps->height & ~1u;
    if (!d->nv12 && !(d->nv12 = malloc((size_t)d->v.mbw * d->v.mbh * 384))) return fail(d, "out of memory", 0);
    f.luma = d->b[LUMA].map;
    f.chroma = d->b[CHROMA].map;
    f.luma_bytes = 2ull * d->v.luma_layer;
    f.chroma_bytes = 2ull * d->v.chroma_layer;
    weave(d->nv12, f.luma, d->v.luma_pitch, d->v.luma_layer, f.width, f.height);
    weave(d->nv12 + (size_t)f.width * f.height, f.chroma, d->v.chroma_pitch, d->v.chroma_layer, f.width, f.height / 2);
    f.nv12 = d->nv12;
    f.ns_copy = clock_of(d) - done;
    d->slices = 0;
    return d->frame(d->ctx, &f) || d->pictures >= d->limit;
}

/* The next start code at or after `at`, or the end. */
static size_t start_code(const uint8_t *s, size_t n, size_t at)
{
    for (; at + 3 <= n; at++)
        if (!s[at] && !s[at + 1] && s[at + 2] == 1) return at;
    return n;
}

static int run(struct decoder *d, const uint8_t *s, size_t n)
{
    for (size_t at = start_code(s, n, 0); at < n;) {
        const size_t nal = at + 3, next = start_code(s, n, nal);
        size_t end = next;
        while (end > nal && !s[end - 1]) end--; /* zeros belonging to the next start code */
        at = next;
        if (end == nal) continue;
        const unsigned type = s[nal] & 31;
        if (type == 7 || type == 8) {
            const int rc = picture(d);
            if (rc) return rc;
            const int bad = h264_parameter_set(&d->headers, s + nal, end - nal);
            if (bad) return fail(d, "a parameter set this decoder does not handle", bad);
        } else if (type >= 1 && type <= 5) {
            struct h264_slice h;
            const int bad = h264_slice_header(&d->headers, s + nal, end - nal, &h);
            if (bad) return fail(d, "a slice this decoder does not handle", bad);
            if (!h.first_mb) {
                const int rc = picture(d);
                if (rc) return rc;
                d->first = h;
            } else if (!d->slices)
                return fail(d, "the stream starts in the middle of a picture", 0);
            if (d->slices >= MAX_SLICES) return fail(d, "too many slices in one picture", 0);
            d->slice[d->slices] = s + nal;
            d->bytes[d->slices++] = end - nal;
        }
    }
    return picture(d);
}

int tvkv_decode_stream(const struct tvkv_gpu *gpu, const uint8_t *stream, size_t bytes, const uint8_t *fw,
                       size_t fw_bytes, uint32_t limit, int (*frame)(void *, const struct tvkv_frame *), void *ctx,
                       char why[160])
{
    struct decoder *d = calloc(1, sizeof *d);
    why[0] = 0;
    if (!d) { snprintf(why, 160, "out of memory"); return -1; }
    d->gpu = gpu;
    d->fw = fw;
    d->fw_bytes = fw_bytes;
    d->limit = limit;
    d->frame = frame;
    d->ctx = ctx;
    d->why = why;
    int rc = run(d, stream, bytes) < 0 ? -1 : 0;
    if (!rc && !d->pictures) rc = fail(d, "no picture in the stream", 0);
    if (d->complained) {
        snprintf(why, 160, "%s", d->complaint);
        rc = -1;
    }
    free(d->nv12);
    free(d);
    return rc;
}

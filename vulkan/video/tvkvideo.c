/*
 * tvkvideo load FOLDER | tvkvideo stop | tvkvideo decode FOLDER STREAM.h264 OUT [PICTURES [FPS [plain|system,split,overlap]]]
 * Hands the video engines' firmware to TVKGPU, and decodes an H.264 elementary stream with them. The files are NVIDIA's and stay in a local
 * folder; fetch-video-firmware.py makes it. Run as root on a Mac booted with tvkvideo=1.
 * The name matters: with tvkshare the kext admits only tvk-metal-* programs besides the desktop.
 * Build, in this folder:
 *   clang -O2 -Wall -I../core -I../backend tvkvideo.c decode.c h264.c vp4.c ../backend/tvk_iokit.c \
 *         -framework IOKit -framework CoreFoundation -o tvk-metal-video
 * decode writes OUT.nv12 (the pictures, in decoding order), OUT.txt (one line each) and the first
 * picture as the chip left it, OUT.luma and OUT.chroma. An OUT of - writes nothing. With FPS the
 * pictures are asked for at that rate and late ones counted. The end of the run says where the
 * time went, per picture after the first. The last word says how: system puts the pictures
 * in system memory, split times each engine apart, overlap builds and copies out while the
 * engines work. Without it, or with -, it is system,overlap; plain is none of the three.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "decode.h" /* the flags, also for the PC tests */
#ifndef TVKVIDEO_OFFLINE
#include "tvk_iokit.h"
#include <IOKit/IOKitLib.h>
#include <stdlib.h>
#include <unistd.h>
#endif

#define TOTAL (66048 + 50688 + 16128)
static const struct { const char *name; size_t size; } image[3] = {
    { "nvaf_fuc084", 66048 }, { "nvaf_fuc085", 50688 }, { "nvaf_fuc086", 16128 },
};
static const char *const result[] = {
    "ok", "firmware missing", "firmware has the wrong size",
    "not now: the graphics side is down", "an engine did not start", "already on",
    "off until restart",
};

/* What to say about the kext's answer to a load or stop. A second load is not a failure. */
static const char *answer(int loading, int64_t rc, int *failed)
{
    static char line[80];
    const int known = rc >= 0 && rc < (int64_t)(sizeof result / sizeof result[0]);
    *failed = rc && !(known && !strcmp(result[rc], "already on"));
    snprintf(line, sizeof line, "video %s: %s", loading ? "load" : "stop", known ? result[rc] : "failed");
    return line;
}

/* The last word of "decode". Without one, the pictures go the fast way. */
static uint32_t how_flags(const char *how)
{
    if (!how || !*how || !strcmp(how, "-")) return TVKV_SYSTEM_PICTURES | TVKV_OVERLAP;
    return (strstr(how, "system") ? TVKV_SYSTEM_PICTURES : 0) | (strstr(how, "split") ? TVKV_SPLIT : 0) |
           (strstr(how, "overlap") ? TVKV_OVERLAP : 0);
}

static int read_images(const char *folder, unsigned char *out)
{
    for (int i = 0; i < 3; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", folder, image[i].name);
        FILE *f = fopen(path, "rb");
        if (!f) {
            fprintf(stderr, "No firmware: cannot open %s.\nMake the folder with: python3 fetch-video-firmware.py --out FOLDER\n", path);
            return -1;
        }
        const size_t got = fread(out, 1, image[i].size, f);
        const int longer = fgetc(f) != EOF;
        fclose(f);
        if (got != image[i].size || longer) {
            fprintf(stderr, "%s must be exactly %zu bytes (driver 325.15).\n", path, image[i].size);
            return -1;
        }
        out += image[i].size;
    }
    return 0;
}

#ifndef TVKVIDEO_OFFLINE
static int send(const unsigned char *images, size_t n)
{
    io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("TVKGPU"));
    io_connect_t port = 0;
    if (!service || IOServiceOpen(service, mach_task_self(), 0, &port)) {
        fprintf(stderr, "Cannot open TVKGPU. Is the kext loaded, and are you root?\n");
        return 1;
    }
    uint64_t rc = 0;
    uint32_t count = 1;
    const kern_return_t k = IOConnectCallMethod(port, 3, NULL, 0, images, n, &rc, &count, NULL, NULL);
    IOServiceClose(port);
    if (k) {
        fprintf(stderr, "TVKGPU refused (0x%x). It needs root and the boot argument tvkvideo=1.\n", k);
        return 1;
    }
    int failed;
    puts(answer(n != 0, (int64_t)rc, &failed));
    return failed;
}

static int call(void *ctx, const struct tvk_hdr *q, void *reply, size_t size)
{
    uint64_t status = UINT64_MAX;
    const int rc = tvk_io_call(*(tvk_dev_t *)ctx, q, reply, size, &status);
    return rc ? rc : (int)status;
}

static void *map(void *ctx, uint32_t type)
{
    uint64_t address = 0, size = 0;
    return tvk_io_map(*(tvk_dev_t *)ctx, type, &address, &size) ? NULL : (void *)(uintptr_t)address;
}

static uint32_t flags_asked;

struct output {
    FILE *pictures, *lines;
    const char *name;
    uint32_t count;
    struct tvkv_timing timing;
};

static uint64_t now(void *ctx)
{
    (void)ctx;
    return tvk_io_now();
}

static int save(const char *name, const char *suffix, const void *data, size_t n)
{
    char path[1024];
    snprintf(path, sizeof path, "%s.%s", name, suffix);
    FILE *f = fopen(path, "wb");
    const int bad = !f || fwrite(data, 1, n, f) != n;
    if (f) fclose(f);
    return bad;
}

static int keep(void *ctx, const struct tvkv_frame *f)
{
    struct output *o = ctx;
    const size_t n = (size_t)f->width * f->height * 3 / 2;
    const uint64_t began = tvk_io_now();
    if (!f->index && (flags_asked & TVKV_SYSTEM_PICTURES))
        printf("pictures in %s memory\n", f->system ? "system" : "video (system memory was refused)");
    if (o->name && !f->index && (save(o->name, "luma", f->luma, f->luma_bytes) || save(o->name, "chroma", f->chroma, f->chroma_bytes)))
        return 1;
    if (o->name && fwrite(f->nv12, 1, n, o->pictures) != n) return 1;
    if (o->name) fprintf(o->lines, "%u %d %d %u %u %x %x %x\n", f->index, f->sequence, f->poc, f->width, f->height,
            f->bsp_status, f->vp_status, f->vp_stage);
    if (f->index < 3)
        printf("picture %u: %ux%u, engines reported bsp %x vp %x stage %x\n", f->index, f->width, f->height,
               f->bsp_status, f->vp_status, f->vp_stage);
    o->count++;
    const uint64_t at = tvk_io_now();
    const uint64_t wait = tvkv_timing_add(&o->timing, f, at - began, at);
    if (wait) usleep((useconds_t)(wait / 1000));
    return 0;
}

static unsigned char *slurp(const char *path, size_t limit, size_t *n)
{
    FILE *f = fopen(path, "rb");
    unsigned char *p = f ? malloc(limit) : NULL;
    if (p) *n = fread(p, 1, limit, f);
    if (!p || !*n || fgetc(f) != EOF) {
        fprintf(stderr, "Cannot read %s (at most %zu bytes).\n", path, limit);
        free(p);
        p = NULL;
    }
    if (f) fclose(f);
    return p;
}

static int decode(const char *folder, const char *stream_path, const char *out, uint32_t limit, uint32_t fps,
                  uint32_t flags)
{
    char path[1024];
    size_t stream_bytes = 0, fw_bytes = 0;
    snprintf(path, sizeof path, "%s/vuc-h264-0", folder);
    unsigned char *stream = slurp(stream_path, 64u << 20, &stream_bytes), *fw = slurp(path, 0x4000, &fw_bytes);
    if (!stream || !fw) return 2;
    io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("TVKGPU"));
    tvk_dev_t dev = -1;
    if (!service || tvk_io_open(service, &dev)) {
        fprintf(stderr, "Cannot open TVKGPU. Is the kext loaded, and are you root?\n");
        return 1;
    }
    struct output o = { .name = strcmp(out, "-") ? out : NULL, .timing = { .period_ns = fps ? 1000000000u / fps : 0 } };
    if (o.name) {
        snprintf(path, sizeof path, "%s.nv12", out);
        o.pictures = fopen(path, "wb");
        snprintf(path, sizeof path, "%s.txt", out);
        o.lines = fopen(path, "w");
        if (!o.pictures || !o.lines) {
            fprintf(stderr, "Cannot write %s.\n", path);
            return 1;
        }
    }
    const struct tvkv_gpu gpu = { &dev, call, map, now };
    char why[160];
    const uint64_t began = tvk_io_now();
    const int rc = tvkv_decode_stream(&gpu, stream, stream_bytes, fw, fw_bytes, limit, flags, keep, &o, why);
    const double seconds = (double)(tvk_io_now() - began) / 1e9;
    if (o.pictures) fclose(o.pictures);
    if (o.lines) fclose(o.lines);
    IOServiceClose((io_connect_t)dev);
    printf("decoded %u pictures in %.3f s%s%s\n", o.count, seconds, rc ? ": " : "", rc ? why : "");
    static const char *const stage[TVKV_STAGES] = { "prepare", "submit", "wait for the engines", "copy out", "write files",
        "BSP engine", "VP engine", "PPP engine", "empty round trip", "copy-back + trip" };
    for (int i = 0; o.timing.frames && i < TVKV_STAGES; i++)
        if (o.timing.worst[i])
            printf("  %-20s average %7.2f ms  worst %7.2f ms\n", stage[i], (double)o.timing.total[i] / o.timing.frames / 1e6,
               (double)o.timing.worst[i] / 1e6);
    if (fps) printf("at %u pictures a second: %u of %u late\n", fps, o.timing.late, o.timing.frames);
    free(stream);
    free(fw);
    return rc ? 1 : 0;
}
#endif

int main(int argc, char **argv)
{
    static unsigned char images[TOTAL];
#ifndef TVKVIDEO_OFFLINE
    if (argc >= 5 && argc <= 8 && !strcmp(argv[1], "decode")) {
        if (read_images(argv[2], images)) return 2;
        send(images, TOTAL); /* "already on" after the first run */
        flags_asked = how_flags(argc > 7 ? argv[7] : NULL);
        return decode(argv[2], argv[3], argv[4], argc > 5 ? (uint32_t)atoi(argv[5]) : 60,
                      argc > 6 ? (uint32_t)atoi(argv[6]) : 0, flags_asked);
    }
#endif
    const int stop = argc == 2 && !strcmp(argv[1], "stop");
    if (!stop && !(argc == 3 && !strcmp(argv[1], "load"))) {
        fprintf(stderr, "usage: tvkvideo load FOLDER | stop | decode FOLDER STREAM.h264 OUT|- [PICTURES [FPS [plain|system,split,overlap]]]\n");
        return 64;
    }
    if (!stop && read_images(argv[2], images)) return 2;
#ifdef TVKVIDEO_OFFLINE
    (void)answer, (void)how_flags;
    printf("offline: would send %d bytes\n", stop ? 0 : TOTAL);
    return 0;
#else
    return send(stop ? NULL : images, stop ? 0 : TOTAL);
#endif
}

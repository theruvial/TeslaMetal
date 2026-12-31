/* The video engines against a register model: no chip, no firmware files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video.h"

#define BOOT_MC 0xc0912111u /* the test Mac's power register before video */
#define VIDEO_BITS 0x05428002u /* nouveau mc/gt215.c: MSVLD, MSPDEC, MSPPP */
static const uint32_t power_bits[3] = { 0x04008000u, 0x01020000u, 0x00400002u };
static int dead = -1;  /* an engine that stays silent even when powered, -1 none */
#define GR_BITS 0x00201000u

static uint32_t reg[0x1000000 / 4], vram[0x200000 / 4], writes;
static uint32_t halts; /* engine base whose falcon halts when started, 0 none */
static int faults;     /* starting an engine raises a memory fault */
static uint64_t clock_ns;
static uint64_t evicted;
static uint32_t flushed[32], flushes; /* FIFO engine masks kicked out (bit n = mask n); translation flushes */

/* An engine without power reads as zero, as MSPPP did on the test Mac (2026-12-31). */
static uint32_t rd_(void *c, uint32_t a) {
    (void)c;
    if (a >= 0x084000 && a < 0x087000) {
        const unsigned e = (a - 0x084000) >> 12;
        if ((int)e == dead || (reg[0x200 / 4] & power_bits[e]) != power_bits[e]) return 0;
    }
    return reg[a / 4];
}
static void wr_(void *c, uint32_t a, uint32_t v) {
    (void)c; writes++; reg[a / 4] = v;
    if (a == 0x32fc) { evicted |= 1ull << (reg[0x2520 / 4] & 0x3f); reg[a / 4] = v & 0x7fffffff; }
    if (a == 0x100c80) { if (flushes < 32) flushed[flushes++] = v; reg[a / 4] = v & ~1u; }
    if (halts && a == halts + 0x100 && v == 2) reg[(halts + 0x008) / 4] |= 0x10;
    if (faults && (a & 0xffffcfffu) == 0x084100 && v == 2) reg[0x100c90 / 4] |= 0x80000000u;
}
static uint32_t ld_(void *c, uint32_t a) { (void)c; return vram[(a - GPU_BASE) / 4]; }
static void st_(void *c, uint32_t a, uint32_t v) { (void)c; writes++; vram[(a - GPU_BASE) / 4] = v; }
static void zero_(void *c, uint32_t a, uint32_t n) { (void)c; writes++; memset(vram + (a - GPU_BASE) / 4, 0, n); }
static uint64_t now_(void *c) { (void)c; return clock_ns += 1000000; }
static void delay_(void *c, uint32_t us) { (void)c; clock_ns += us * 1000ull; }

static uint32_t blob[3][66048 / 4];
static struct gpu_video_fw fw[3];
static struct gpu g;

static void reset(void) {
    memset(reg, 0, sizeof reg); memset(vram, 0, sizeof vram); memset(&g, 0, sizeof g);
    writes = halts = 0; faults = 0; dead = -1; evicted = flushes = 0;
    g.io = (struct gpu_io){ 0, rd_, wr_, ld_, st_, zero_, now_, delay_, 0 };
    g.s.up = 1;
    reg[0x200 / 4] = BOOT_MC;
    for (unsigned e = 0; e < 3; e++) {
        static const uint32_t size[3] = { 66048, 50688, 16128 };
        uint32_t base = 0x084000 + e * 0x1000;
        reg[(base + 0x12c) / 4] = 3;                        /* falcon v3, not secret */
        reg[(base + 0x108) / 4] = 0x40 | (0x20 << 9);       /* 16 KiB code, 8 KiB data */
        for (unsigned i = 0; i < size[e] / 4; i++) blob[e][i] = (e + 1) << 24 | i;
        fw[e].image = blob[e];
        fw[e].bytes = size[e];
    }
}

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s:%d %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void without_firmware_nothing_is_touched(void) {
    reset(); fw[1].image = 0;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_NO_FIRMWARE);
    CHECK(writes == 0);
}

static void a_wrong_sized_image_is_refused_before_any_write(void) {
    reset(); fw[2].bytes -= 4;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_BAD_FIRMWARE);
    CHECK(writes == 0);
}

static void a_stopped_chip_is_refused(void) {
    reset(); g.s.up = 0;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_NOT_READY);
    CHECK(writes == 0);
}

static void start_powers_loads_and_runs_all_three_engines(void) {
    reset();
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    CHECK(reg[0x200 / 4] == (BOOT_MC | VIDEO_BITS));
    for (unsigned e = 0; e < 3; e++) {
        uint32_t base = 0x084000 + e * 0x1000, addr = reg[(base + 0x110) / 4] << 8;
        CHECK(addr >= GPU_CTX + 0x56000 && addr + fw[e].bytes <= GPU_USER);
        CHECK(!memcmp(vram + (addr - GPU_BASE) / 4, blob[e], fw[e].bytes));
        CHECK(reg[(base + 0x618) / 4] == 0x04000000);
        CHECK(reg[(base + 0x118) / 4] == 0x6610);
        CHECK(reg[(base + 0x048) / 4] == 3);
        CHECK(reg[(base + 0x010) / 4] == 0xffd2);
        CHECK(reg[(base + 0x01c) / 4] == 0xfff2);
    }
    CHECK(!g.s.lost);
}

static void stop_puts_the_power_register_back_exactly(void) {
    reset();
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    CHECK(gpu_video_stop(&g) == 0);
    CHECK(reg[0x200 / 4] == BOOT_MC);
    CHECK(reg[0x084048 / 4] == 0 && reg[0x085048 / 4] == 0 && reg[0x086048 / 4] == 0);
}

static void stop_without_start_does_nothing(void) {
    reset();
    CHECK(gpu_video_stop(&g) == 0);
    CHECK(writes == 0);
}

static void a_second_start_is_refused(void) {
    reset();
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    const uint32_t before = writes;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_ALREADY_ON);
    CHECK(writes == before); /* the running engines are left alone */
    g.s.lost = 1;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_NOT_READY);
}

static void an_engine_that_halts_leaves_the_chip_as_it_was(void) {
    reset(); halts = 0x085000;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_ENGINE);
    CHECK(reg[0x200 / 4] == BOOT_MC);
    CHECK(reg[0x084048 / 4] == 0);
    CHECK(!g.s.lost); /* the graphics side keeps running */
    CHECK(g.video_seen[1][0] == 3 && (g.video_seen[1][2] & 0x10)); /* kept for the log */
    CHECK(g.video_seen[2][0] == 0); /* never reached */
}

/* Read only: the log carries what is needed to work out the video clock (nouveau clk/gt215.c, source 0x21). */
static void a_start_keeps_the_video_clock_registers(void) {
    static const uint32_t at[6] = { 0x41a4, 0x471c, 0xe820, 0xe824, 0xe8a0, 0xe8a4 };
    reset();
    for (int i = 0; i < 6; i++) reg[at[i] / 4] = 0x1230 + (uint32_t)i;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    for (int i = 0; i < 6; i++) CHECK(g.video_clock[i] == 0x1230 + (uint32_t)i && reg[at[i] / 4] == 0x1230 + (uint32_t)i);
}

static void an_engine_that_reads_zero_fails_the_start(void) {
    reset(); dead = 2;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_ENGINE);
    CHECK(reg[0x200 / 4] == BOOT_MC);
    CHECK(reg[0x086100 / 4] == 0); /* never told to run */
}

static void a_memory_fault_during_boot_fails_the_start(void) {
    reset(); faults = 1;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_ENGINE);
    CHECK(reg[0x200 / 4] == BOOT_MC);
}

static void graphics_shutdown_turns_video_off_first(void) {
    reset(); reg[0x200 / 4] = BOOT_MC | GR_BITS; reg[0x1540 / 4] = 0xf7030003u;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    CHECK(gpu_down(&g) == 0);
    CHECK(!g.video_mc);
    CHECK(reg[0x200 / 4] == BOOT_MC);
}

static void recovery_turns_video_off_before_it_checks_the_chip(void) {
    reset(); reg[0x200 / 4] = BOOT_MC | GR_BITS;
    CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
    g.recover = 1; g.s.level = 3; g.s.active = 1;
    gpu_restart(&g, 0); /* the model cannot finish a restart; only video matters here */
    CHECK(!g.video_mc);
    CHECK((reg[0x200 / 4] & VIDEO_BITS) == (BOOT_MC & VIDEO_BITS));
}

/* ---- channels: the engines on the driver's one hardware channel ---- */
static const struct tvk_engine_object video_objects[3] = {
    { 0xbeef85b1, TVK_CLASS_MSVLD }, { 0xbeef85b2, TVK_CLASS_MSPDEC }, { 0xbeef85b3, TVK_CLASS_MSPPP },
};
#define VCTX (GPU_INST + 0xf000u)
#define WORD(a) vram[((a) - GPU_BASE) / 4]

static void running(int video) {
    reset(); reg[0x200 / 4] = BOOT_MC | GR_BITS; reg[0x1540 / 4] = 0xf7030003u;
    reg[0x2520 / 4] = 0x3f; reg[0x400500 / 4] = 0x10001;
    g.s.level = 3; g.s.active = 1; g.limit = GPU_END;
    if (video) CHECK(gpu_video_start(&g, fw) == GPU_VIDEO_OK);
}

static int open_channel(const struct tvk_engine_object *o, uint32_t n) {
    uint64_t cookie;
    return gpu_channel_create(&g, 1, 77, o, n, &cookie);
}

static int submit(void) {
    static const struct tvk_resolved_buffer buffer;
    struct tvk_resolved_push push = { .gpu_va = GPU_USER, .length = 8 };
    return gpu_submit(&g, 77, 1, &buffer, 1, &push, 1);
}

static void finish_in_hardware(void) {
    reg[0xc02088 / 4] = g.s.put;
    WORD(GPU_SEM) = g.fence;
}

static uint32_t table_entry(uint32_t handle) {
    for (uint32_t slot = 0; slot < 4096; slot++)
        if (WORD(GPU_INST + 0x6000 + 8 * slot) == handle) return WORD(GPU_INST + 0x6000 + 8 * slot + 4);
    return 0;
}

static void a_video_channel_binds_three_engines(void) {
    static const uint32_t at[3] = { 0x80, 0x40, 0x60 }, id[3] = { 6, 4, 2 };
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    for (unsigned e = 0; e < 3; e++) {
        uint32_t eng = GPU_INST + at[e];
        CHECK(WORD(eng) == 0x00190000);
        CHECK(WORD(eng + 8) >= VCTX && WORD(eng + 4) == WORD(eng + 8) + 255);
        uint32_t ctx = table_entry(video_objects[e].handle);
        CHECK(ctx >> 20 == id[e]);
        CHECK(WORD(GPU_INST + ((ctx & 0xfffff) << 4)) == video_objects[e].oclass);
    }
}

static void video_and_graphics_do_not_mix_on_a_channel(void) {
    struct tvk_engine_object both[2] = { { 0x502d, TVK_CLASS_2D }, { 0x86b1, TVK_CLASS_MSVLD } };
    running(1);
    CHECK(open_channel(both, 2) != 0);
    CHECK(!g.s.bound);
}

static void a_graphics_channel_is_as_before(void) {
    struct tvk_engine_object flat = { 0x502d, TVK_CLASS_2D };
    running(1);
    CHECK(open_channel(&flat, 1) == 0);
    CHECK(WORD(GPU_INST + 0x40) == 0 && WORD(GPU_INST + 0x60) == 0 && WORD(GPU_INST + 0x80) == 0);
    CHECK(gpu_channel_stop(&g, 77) == 1);
    CHECK(evicted == 1ull << 0x01); /* graphics only */
}

static void stopping_a_video_channel_kicks_each_engine_out(void) {
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(gpu_channel_stop(&g, 77) == 1);
    CHECK(evicted == ((1ull << 0x01) | (1ull << 0x02) | (1ull << 0x08) | (1ull << 0x20)));
}

static void the_engines_memory_survives_a_switch_between_programs(void) {
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    WORD(VCTX + 0x40) = 0x1234;
    CHECK(gpu_channel_stop(&g, 77) == 1);
    g.restoring = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(WORD(VCTX + 0x40) == 0x1234);
}

static void a_resumed_video_channel_binds_on_mesas_subchannels(void) {
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    g.first = 2;
    CHECK(submit() == 0);
    const uint32_t *p = &WORD(GPU_PUSH);
    CHECK(p[0] == ((1u << 18) | (5u << 13)) && p[1] == 0xbeef85b1);
    CHECK(p[2] == ((5u << 18) | (5u << 13) | 0x180) && p[3] == 0xbeef0201);
    CHECK(p[8] == ((1u << 18) | (6u << 13)) && p[9] == 0xbeef85b2);
}

static void video_work_needs_the_engines_on(void) {
    running(0);
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() != 0);
    CHECK(!g.s.lost && !g.pending);
}

static void a_translation_flush_reaches_the_video_engines(void) {
    running(1);
    CHECK(gpu_tlb(&g) == 0);
    CHECK(flushes == 4 && flushed[1] == 0x00010001 && flushed[2] == 0x00080001 && flushed[3] == 0x00090001);
}

static void a_batch_is_not_done_while_an_engine_is_busy(void) {
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0);
    finish_in_hardware();
    CHECK(gpu_drain(&g) == 0);
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0);
    finish_in_hardware();
    reg[0x08504c / 4] = 1;
    CHECK(gpu_drain(&g) != 0);
    CHECK(g.s.reason == 0x08504c);
}

static void a_hung_engine_costs_an_app_only_its_video(void) {
    running(1);
    g.share.mode = 2; g.share.owner[GPU_APP].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0);
    finish_in_hardware();
    reg[0x08404c / 4] = 1;
    CHECK(gpu_drain(&g) == 0);
    CHECK(!g.s.lost && g.share.owner[GPU_APP].failed && !g.video_mc);
}

static void a_hung_engine_that_stalls_the_queue_goes_to_the_reset_path(void) {
    running(1);
    g.share.mode = 2; g.share.owner[GPU_APP].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0); /* the queue never takes the entry */
    reg[0x08404c / 4] = 1;
    CHECK(gpu_drain(&g) != 0);
    CHECK(g.s.reason == 0xc02088 && !g.video_mc); /* a reason gpu_poll resets the channel for */
}

/* The media owner is a guest like the app: a hung engine costs it alone,
 * and the failure is recorded against its slot, not the app's. */
static void a_hung_engine_costs_the_media_owner_only_its_video(void) {
    running(1);
    g.share.mode = 2; g.share.owner[GPU_MEDIA].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0);
    finish_in_hardware();
    reg[0x08404c / 4] = 1;
    CHECK(gpu_drain(&g) == 0);
    CHECK(!g.s.lost && g.share.owner[GPU_MEDIA].failed && !g.share.owner[GPU_APP].failed && !g.video_mc);
}

static void a_hung_media_engine_that_stalls_the_queue_goes_to_the_reset_path(void) {
    running(1);
    g.share.mode = 2; g.share.owner[GPU_MEDIA].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0); /* the queue never takes the entry */
    reg[0x08404c / 4] = 1;
    CHECK(gpu_drain(&g) != 0);
    CHECK(g.s.reason == 0xc02088 && !g.video_mc);
}

/* A semaphore word the guest scribbled on fails the guest, whichever
 * guest it is. The desktop's is still a device fault. */
static void a_bad_fence_fails_the_guest_not_the_desktop(void) {
    running(1);
    g.share.mode = 2; g.share.owner[GPU_MEDIA].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    WORD(GPU_SEM) = 7;
    CHECK(submit() != 0);
    CHECK(!g.s.lost && g.share.owner[GPU_MEDIA].failed);
    running(1);
    g.share.mode = 2; g.share.owner[GPU_DESKTOP].id = 1;
    CHECK(open_channel(video_objects, 3) == 0);
    WORD(GPU_SEM) = 7;
    CHECK(submit() != 0);
    CHECK(g.s.lost);
}

static void video_cannot_be_switched_off_under_a_running_batch(void) {
    running(1);
    CHECK(open_channel(video_objects, 3) == 0);
    CHECK(submit() == 0);
    CHECK(gpu_video_stop(&g) != 0 && g.video_mc);
}

int main(void) {
    a_video_channel_binds_three_engines();
    video_and_graphics_do_not_mix_on_a_channel();
    a_graphics_channel_is_as_before();
    stopping_a_video_channel_kicks_each_engine_out();
    the_engines_memory_survives_a_switch_between_programs();
    a_resumed_video_channel_binds_on_mesas_subchannels();
    video_work_needs_the_engines_on();
    a_translation_flush_reaches_the_video_engines();
    a_batch_is_not_done_while_an_engine_is_busy();
    a_hung_engine_costs_an_app_only_its_video();
    a_hung_engine_costs_the_media_owner_only_its_video();
    a_hung_media_engine_that_stalls_the_queue_goes_to_the_reset_path();
    a_bad_fence_fails_the_guest_not_the_desktop();
    video_cannot_be_switched_off_under_a_running_batch();
    a_hung_engine_that_stalls_the_queue_goes_to_the_reset_path();
    graphics_shutdown_turns_video_off_first();
    recovery_turns_video_off_before_it_checks_the_chip();
    a_memory_fault_during_boot_fails_the_start();
    an_engine_that_reads_zero_fails_the_start();
    a_start_keeps_the_video_clock_registers();
    without_firmware_nothing_is_touched();
    a_wrong_sized_image_is_refused_before_any_write();
    a_stopped_chip_is_refused();
    start_powers_loads_and_runs_all_three_engines();
    stop_puts_the_power_register_back_exactly();
    stop_without_start_does_nothing();
    a_second_start_is_refused();
    an_engine_that_halts_leaves_the_chip_as_it_was();
    puts("Video engine checks passed");
    return 0;
}

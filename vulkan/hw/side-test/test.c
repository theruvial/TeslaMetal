/* A player's video channel beside the desktop's (tvkside=1), against a model with two channels, one queue and engines
 * that work at the same time. The model refuses what the chip could not take: a flush or an eviction of an engine at
 * work, a page table changed under a running job, a run list with a dead channel. 2027-01-02. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "check %d failed: %s (lost %x)\n", __LINE__, #x, g.s.reason); exit(1); } } while (0)
#define MODEL(x) do { if (!(x)) { fprintf(stderr, "model %d failed: %s\n", __LINE__, #x); exit(1); } } while (0)
#define HEADER(q, op) { TVK_MAGIC, TVK_ABI_VERSION, TVK_OP_##op, sizeof(q), 0 }
enum { BANK = 0x200000, MS = 1000000, LIMIT = 0x5000000 };

static struct gpu g;
static struct gpu_system page;
static uint64_t page_at = 0x201000000ull;
static struct gpu_system *wire_(void *c, uint32_t n) { (void)c; (void)n; page.dma = &page_at; return &page; }
static int unwire_(struct gpu_system *s) { (void)s; return 0; }
static uint32_t reg[0x1000000 / 4], ram[(LIMIT - GPU_BASE) / 4];
static uint64_t clock_ns;
static unsigned resets, gr_flushes, video_flushes, binds, both_ran;
/* A job: the queue takes it, then its engine works. hold: the queue stays with it until then (one engine after another). */
struct job { int on, video, hold, hang; uint64_t taken, done; };
static struct job job[3]; /* by channel number */
static uint32_t at[3];    /* queue position after the last job taken */
static uint64_t gr_ns = 5 * MS, video_ns = 10 * MS;
static int hold, hang_video, hang_gr, showing, no_marker, stuck; /* no_marker: the desktop's fence never comes */

static uint32_t *word(uint32_t a) { MODEL(a >= GPU_BASE && a < LIMIT && !(a & 3)); return ram + (a - GPU_BASE) / 4; }
static uint32_t bank_of(unsigned id) { /* from the slot: where the channel's control memory is */
    return ((reg[(0x2600 + 4 * id) / 4] & 0x7fffffff) << 8) - 0x4200 - GPU_INST;
}
static int taken(unsigned id) { return !job[id].on || (!(id == 1 && stuck) && !(job[id].hang && job[id].hold) && clock_ns >= job[id].taken); }
static int working(int video) {
    for (unsigned id = 1; id < 3; id++)
        if (job[id].on && job[id].video == video && (job[id].hang || clock_ns < job[id].done)) return 1;
    return 0;
}
static void settle(void) {
    for (unsigned id = 1; id < 3; id++) {
        struct job *j = &job[id];
        if (!j->on || !taken(id)) continue;
        if (id == 2 || !no_marker) *word(GPU_SEM + bank_of(id)) = *word(GPU_PUSH + 128 + 20 + bank_of(id));
        at[id] = reg[(0xc0008c + 0x2000 * id) / 4];
        if (!j->hang && clock_ns >= j->done) j->on = 0;
    }
}
static uint32_t rd_(void *c, uint32_t a) {
    (void)c;
    settle();
    if (a == 0x400380 || a == 0x400700) return working(0);
    if (a == 0x08404c || a == 0x08504c || a == 0x08604c) return working(1);
    if (a == 0xc02088) return at[1];
    if (a == 0xc04088) return at[2];
    const unsigned in = !taken(2) ? 2 : 1; /* whom the queue holds */
    if (a == 0x3204) return (reg[0x2604 / 4] | reg[0x2608 / 4]) >> 31 ? in : 0;
    if (a == 0x3210) return !taken(in);
    if (a == 0x3270) return 0;
    /* On the test Mac the first video beside the desktop failed the exact comparison of this word, with no fault on
     * record (2027-01-02). Bits 24 to 30 are neither the address nor ours, so they may say anything here. */
    if ((a == 0x2604 || a == 0x2608) && (reg[0x2604 / 4] & reg[0x2608 / 4]) >> 31) return reg[a / 4] | 0x51000000;
    if (a == 0x100c94) return reg[(0x900000 + 4 * (reg[0x100c90 / 4] >> 24 & 7)) / 4];
    return reg[a / 4];
}
static void wr_(void *c, uint32_t a, uint32_t v) {
    (void)c;
    settle();
    switch (a) {
    case 0x200:
        if (!(v & 0x201000)) { reg[0x400100 / 4] = reg[0x400108 / 4] = 0; job[1].on = job[1].video ? job[1].on : 0; }
        if (!(v & 0x100) && reg[a / 4] & 0x100) {
            ++resets;
            memset(job, 0, sizeof job);
            at[1] = at[2] = 0;
            reg[0x32ec / 4] = 0;
            reg[0x2520 / 4] = 0x7f007f;
        }
        break;
    case 0x2604: case 0x2608: {
        const unsigned id = (a - 0x2600) / 4;
        if (!(reg[0x2500 / 4] & 1)) job[id].on = 0;
        MODEL(!job[id].on);
        if (v >> 31) {
            MODEL(reg[a / 4] == (v & 0x7fffffff));
            ++binds;
            at[id] = reg[(0xc0008c + 0x2000 * id) / 4] = 0;
        }
        break;
    }
    case 0x32ec: {
        unsigned on = 0;
        for (uint32_t i = 0; i < v; i++) {
            const uint32_t id = *word((reg[0x32f4 / 4] << 12) + 4 * i);
            MODEL((id == 1 || id == 2) && reg[(0x2600 + 4 * id) / 4] >> 31 && !(on & 1u << id));
            on |= 1u << id;
        }
        for (unsigned id = 1; id < 3; id++) MODEL(on & 1u << id || !job[id].on);
        break;
    }
    case 0x32fc: {
        const uint32_t mask = reg[0x2520 / 4] & 0x3f, bank = (v << 12) - GPU_INST;
        MODEL(mask == 1 || mask == 0x02 || mask == 0x08 || mask == 0x20);
        MODEL(!working(mask != 1)); /* an engine at work cannot give its context back */
        MODEL(mask != 1 || !reg[0x2608 / 4] || bank_of(2) != bank); /* the video channel has no GR to take */
        v &= 0x7fffffff;
        break;
    }
    case 0x100c80:
        if (v == 1) { MODEL(!working(0) && !(reg[0x400500 / 4] & 1)); ++gr_flushes; }
        else ++video_flushes;
        v &= ~1u;
        break;
    case 0x100c90: v = (v & 0x7fffffff) | (v >> 31 ? 0 : reg[a / 4] & 0x80000000); break;
    case 0x1100: case 0x2100: case 0x400100: case 0x400108: reg[a / 4] &= ~v; return;
    case 0x400328: break;
    case 0x70000: v = 0; break;
    case 0xc0208c: case 0xc0408c: {
        const unsigned id = (a - 0xc0008c) / 0x2000;
        MODEL(reg[(0x2600 + 4 * id) / 4] >> 31 && !job[id].on);
        struct job *j = &job[id];
        const struct job *o = &job[3 - id];
        uint64_t from = clock_ns + 50000;
        if (o->on && o->hold && o->taken > from) from = o->taken; /* the queue is held */
        *j = (struct job){ 1, id == 2, id == 2 && hold, id == 2 ? hang_video : hang_gr, from, 0 };
        j->done = from + (id == 2 ? video_ns : gr_ns);
        if (j->hold) j->taken = j->done - 2 * MS; /* the last engine's share */
        if (o->on) ++both_ran;
        break;
    }
    default: if (a >= 0x400000 && a < 0x410000 && v == 0xc0000000) v = 0;
    }
    reg[a / 4] = v;
}
static uint32_t ld_(void *c, uint32_t a) { (void)c; settle(); return *word(a); }
static void st_(void *c, uint32_t a, uint32_t v) {
    (void)c;
    settle();
    for (unsigned id = 1; id < 3; id++) { /* its tables and its queue stay as they are while a job runs */
        if (!job[id].on) continue;
        const uint32_t bank = bank_of(id);
        MODEL(a < 0x4100000 + bank || a >= 0x4200000 + bank);
        MODEL(a < GPU_INST + bank || a >= GPU_SEM + bank + 0x1000 || a == GPU_LIST || *word(a) == v);
    }
    *word(a) = v;
}
static void zero_(void *c, uint32_t a, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) if (*word(a + i)) st_(c, a + i, 0); }
static uint64_t now_(void *c) { (void)c; return clock_ns += 1000; }
static uint64_t spun; /* waits under 100 us keep the processor busy, the kext sleeps through longer ones */
static void delay_(void *c, uint32_t us) { (void)c; clock_ns += us * 1000ull; if (us < 100) spun += us * 1000ull; }
static int safe_(void *c) { (void)c; return 0; }

static struct tvk_submit_req batch[GPU_OWNERS];
static uint32_t id_of(unsigned role) { return g.share.owner[role].id; }
static int ask(unsigned role, const void *q, size_t n, void *r, size_t m) { return gpu_shared_request(&g, id_of(role), q, n, r, m); }
static int buffer(unsigned role, struct tvk_buffer_reply *r) {
    struct tvk_buffer_create_req q = { .hdr = HEADER(q, BUFFER_CREATE), .size = 4096, .align = 4096, .domain = TVK_DOMAIN_VRAM };
    return ask(role, &q, sizeof q, r, sizeof *r);
}
static int drop(unsigned role, uint32_t handle) {
    struct tvk_handle_req q = { .hdr = HEADER(q, BUFFER_CLOSE), .handle = handle };
    return ask(role, &q, sizeof q, 0, 0);
}
static void join(unsigned role, int video) {
    CHECK(!gpu_enroll(&g, role));
    struct tvk_buffer_reply r;
    CHECK(!buffer(role, &r));
    struct tvk_channel_create_req q = { .hdr = HEADER(q, CHANNEL_CREATE), .object_count = video ? 3 : 1,
        .objects = { { 0xbeef5097, TVK_CLASS_3D } } };
    if (showing && !video) q.objects[q.object_count++] = (struct tvk_engine_object){ 0xbeef502d, TVK_CLASS_2D };
    if (video) for (unsigned i = 0; i < 3; i++) q.objects[i] = (struct tvk_engine_object){ 0xbeef85b1 + i, gpu_video_units[i].oclass };
    struct tvk_channel_reply c;
    CHECK(!ask(role, &q, sizeof q, &c, sizeof c));
    batch[role] = (struct tvk_submit_req){ .hdr = HEADER(batch[role], SUBMIT), .channel = c.channel, .buffer_count = 1, .push_count = 1 };
    batch[role].buffers[0] = (struct tvk_submit_buffer){ r.handle, 3 };
    batch[role].pushes[0].length = 64;
}
static int go(unsigned role) {
    struct tvk_submit_reply r;
    return ask(role, &batch[role], sizeof batch[role], &r, sizeof r);
}
static int wait_for(unsigned role) { /* as the kext does: the turn in the books only, look, and back */
    const unsigned had = gpu_turn(&g, role);
    const int rc = gpu_sync(&g);
    gpu_turn(&g, had);
    return rc;
}
static int batch_of(unsigned role) { /* what the program hears about its last job */
    struct tvk_wait_req q = { .hdr = HEADER(q, WAIT), .handle = batch[role].buffers[0].handle, .flags = TVK_WAIT_WRITE | TVK_WAIT_NOWAIT };
    return gpu_request(&g, id_of(role), &q, sizeof q, 0, 0);
}
static void start(unsigned side) {
    memset(reg, 0, sizeof reg); memset(ram, 0, sizeof ram); memset(&g, 0, sizeof g);
    memset(job, 0, sizeof job); memset(at, 0, sizeof at);
    clock_ns = MS; resets = gr_flushes = video_flushes = binds = both_ran = 0;
    hold = hang_video = hang_gr = no_marker = stuck = 0;
    gr_ns = 5 * MS; video_ns = 10 * MS;
    reg[0] = 0x0af000a2; reg[0x200 / 4] = 0xc0912111; reg[0x100e10 / 4] = 0xaf000; reg[0x100e14 / 4] = 0x10000;
    reg[0x1540 / 4] = 0xf7030003; reg[0x2500 / 4] = 2; reg[0x2520 / 4] = 0x7f007f; reg[0x400500 / 4] = 0x10000000;
    reg[0x2600 / 4] = 0x800fda42;
    const struct gpu_io io = { 0, rd_, wr_, ld_, st_, zero_, now_, delay_, safe_ };
    CHECK(!gpu_init(&g, &io, 3));
    gpu_enable_system(&g, 1, wire_, unwire_);
    g.share.owners = 3;
    g.share.side = side;
    g.recover = 1;
    if (showing) CHECK(!gpu_show_enable(&g));
    CHECK(!gpu_share_enable(&g, 1));
}
static void three(void) { /* desktop and player with their channels on the chip */
    start(1);
    join(GPU_DESKTOP, 0);
    g.video_mc = reg[0x200 / 4]; /* the engines are on; their start has its own test */
    join(GPU_PLAYER, 1);
}

static void decoding_and_drawing_run_together_without_a_switch(void) {
    three();
    const unsigned before = binds;
    const uint64_t began = clock_ns;
    for (unsigned i = 0; i < 20; i++) {
        CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
        CHECK(gpu_busy(&g) && g.pending && g.share.owner[GPU_PLAYER].pending);
        CHECK(!wait_for(GPU_DESKTOP));
        CHECK(g.share.owner[GPU_PLAYER].pending && batch_of(GPU_PLAYER) == TVK_E_BUSY); /* 5 ms against 10 */
        CHECK(!wait_for(GPU_PLAYER) && !gpu_busy(&g));
        CHECK(!batch_of(GPU_PLAYER) && !batch_of(GPU_DESKTOP));
    }
    CHECK(binds == before && both_ran == 20);
    CHECK(clock_ns - began < 20ull * 12 * MS); /* the longer of the two counts, not both */
}
static void with_the_switch_off_they_take_turns(void) {
    start(0);
    join(GPU_DESKTOP, 0);
    g.video_mc = reg[0x200 / 4];
    join(GPU_PLAYER, 1);
    for (unsigned i = 0; i < 6; i++) {
        CHECK(!go(i & 1 ? GPU_PLAYER : GPU_DESKTOP));
        CHECK(!gpu_select(&g, id_of(i & 1 ? GPU_DESKTOP : GPU_PLAYER)));
        CHECK(!gpu_busy(&g) && gpu_beside(&g) == GPU_OWNERS && !reg[0x2608 / 4]);
    }
    CHECK(!both_ran);
}
static void a_queue_held_by_the_decoder_only_delays_the_desktop(void) {
    three();
    hold = 1;
    for (unsigned i = 0; i < 5; i++) {
        CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
        CHECK(!wait_for(GPU_DESKTOP) && !wait_for(GPU_PLAYER) && !g.s.lost && !g.resets);
        /* The other way round the desktop's job is in already, and its end is seen while the decoder has the queue. */
        CHECK(!go(GPU_DESKTOP));
        clock_ns += 100000;
        CHECK(!go(GPU_PLAYER) && !wait_for(GPU_DESKTOP) && !taken(2) && !wait_for(GPU_PLAYER));
    }
}
static void memory_comes_and_goes_while_the_other_one_works(void) {
    three();
    struct tvk_buffer_reply a, b;
    CHECK(!go(GPU_PLAYER));
    const unsigned video = video_flushes;
    CHECK(!buffer(GPU_DESKTOP, &a) && !drop(GPU_DESKTOP, a.handle));
    CHECK(video_flushes == video); /* the desktop's tables are none of the video engines' business */
    CHECK(g.share.owner[GPU_PLAYER].pending);
    CHECK(!wait_for(GPU_PLAYER) && !go(GPU_DESKTOP));
    const unsigned gr = gr_flushes;
    CHECK(!buffer(GPU_PLAYER, &b) && !drop(GPU_PLAYER, b.handle));
    CHECK(gr_flushes == gr && video_flushes > video && g.share.owner[GPU_DESKTOP].pending);
    CHECK(!gpu_select(&g, id_of(GPU_DESKTOP)) && !gpu_sync(&g));
}
static void a_player_gives_system_memory_back_while_the_desktop_draws(void) {
    three();
    struct tvk_buffer_reply r;
    struct tvk_buffer_create_req q = { .hdr = HEADER(q, BUFFER_CREATE), .size = 4096, .align = 4096,
        .domain = TVK_DOMAIN_GART, .flags = TVK_BUF_SYSTEM };
    gr_ns = 150 * MS; /* longer than gpu_wait has patience */
    CHECK(!ask(GPU_PLAYER, &q, sizeof q, &r, sizeof r) && !go(GPU_DESKTOP));
    const uint64_t began = clock_ns;
    CHECK(!drop(GPU_PLAYER, r.handle) && !g.s.lost && clock_ns - began < 10 * MS);
    CHECK(g.share.owner[GPU_DESKTOP].pending && !gpu_sync(&g) && !wait_for(GPU_DESKTOP));
}
static void an_app_that_draws_takes_the_desktops_turn_and_leaves_the_player(void) {
    three();
    join(GPU_APP, 0);
    for (unsigned i = 0; i < 12; i++) {
        CHECK(!go(GPU_PLAYER));
        CHECK(!go(i & 1 ? GPU_APP : GPU_DESKTOP));
        CHECK(!gpu_sync(&g) && !wait_for(GPU_PLAYER) && !g.s.lost);
        CHECK(reg[0x2608 / 4] >> 31);
    }
    CHECK(both_ran == 12);
}
static void an_app_that_decodes_takes_turns_with_the_player(void) {
    three();
    join(GPU_APP, 1);
    CHECK(!go(GPU_APP));
    CHECK(!gpu_select(&g, id_of(GPU_PLAYER)) && !gpu_busy(&g)); /* one owner of the video engines at a time */
    CHECK(!go(GPU_PLAYER));
    CHECK(!gpu_select(&g, id_of(GPU_APP)) && !gpu_busy(&g));
    CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !g.s.lost);
}
static void a_player_that_draws_stays_in_the_turns(void) {
    start(1);
    join(GPU_DESKTOP, 0);
    join(GPU_PLAYER, 0);
    for (unsigned i = 0; i < 6; i++) CHECK(!go(i & 1 ? GPU_PLAYER : GPU_DESKTOP) && !gpu_sync(&g) && !reg[0x2608 / 4]);
}
static uint32_t image[GPU_OWNERS * BANK / 4];
static void sleep_waits_for_both_and_brings_both_back(void) {
    three();
    CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
    CHECK(!gpu_power(&g, image, 0) && !gpu_busy(&g) && !reg[0x2604 / 4] && !reg[0x2608 / 4]);
    CHECK(!batch_of(GPU_PLAYER) && !batch_of(GPU_DESKTOP));
    CHECK(!gpu_power(&g, image, 1));
    g.video_mc = reg[0x200 / 4];
    for (unsigned i = 0; i < 2; i++) { /* the first round makes the player's channel again and waits for that */
        CHECK(!go(GPU_DESKTOP) && !go(GPU_PLAYER) && both_ran == 1 + i);
        CHECK(!gpu_sync(&g) && !wait_for(GPU_DESKTOP) && !g.s.lost);
    }
}
static void either_may_quit_in_the_middle(void) {
    for (unsigned who = 0; who < 2; who++) {
        const unsigned gone = who ? GPU_PLAYER : GPU_DESKTOP, stays = who ? GPU_DESKTOP : GPU_PLAYER;
        three();
        CHECK(!go(stays) && !go(gone));
        CHECK(!gpu_depart(&g, gone) && !g.s.lost);
        CHECK(!batch_of(stays) && !go(stays) && !gpu_sync(&g));
        join(gone, who);
        CHECK(!go(stays) && !go(gone) && !gpu_sync(&g) && !wait_for(stays));
        CHECK(!gpu_depart(&g, stays) && !gpu_depart(&g, gone) && !g.s.up && !g.s.lost);
        for (unsigned i = 0; i < sizeof g.occupied / sizeof *g.occupied; i++) CHECK(!g.occupied[i]);
    }
}
static void a_hung_engine_costs_only_the_player(void) {
    three();
    hang_video = 1;
    CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP) && !wait_for(GPU_DESKTOP));
    CHECK(!wait_for(GPU_PLAYER) && !g.s.lost && !g.resets && !g.video_mc);
    CHECK(g.share.owner[GPU_PLAYER].failed && batch_of(GPU_PLAYER) == TVK_E_BATCH && !batch_of(GPU_DESKTOP));
    job[2].on = 0; /* switched off */
    CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g));
    CHECK(go(GPU_PLAYER) == TVK_E_DEVICE && !gpu_depart(&g, GPU_PLAYER) && !g.s.lost);
}
static void a_hung_queue_is_the_players_even_when_the_desktop_notices(void) {
    for (unsigned first = 0; first < 2; first++) {
        three();
        hang_video = hold = 1;
        CHECK(!go(GPU_PLAYER));
        job[2].done = job[2].taken = ~0ull;
        CHECK(!go(GPU_DESKTOP));
        CHECK(!wait_for(first ? GPU_PLAYER : GPU_DESKTOP));
        CHECK(!g.s.lost && g.resets == 1 && resets >= 1 && !gpu_busy(&g));
        CHECK(g.share.owner[GPU_PLAYER].failed && !g.share.owner[GPU_DESKTOP].failed && g.share.owner[GPU_DESKTOP].resets == 1);
        CHECK(batch_of(GPU_PLAYER) == TVK_E_BATCH && batch_of(GPU_DESKTOP) == TVK_E_BATCH);
        hang_video = 0;
        CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP));
        CHECK(!gpu_depart(&g, GPU_PLAYER) && !g.s.lost);
        g.video_mc = reg[0x200 / 4];
        join(GPU_PLAYER, 1);
        CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP) && !gpu_sync(&g) && !wait_for(GPU_PLAYER) && both_ran == 2);
    }
}
static void page_fault(unsigned role) {
    const uint32_t inst = (GPU_INST + role * BANK) >> 12;
    reg[0x900004 / 4] = inst & 0xffff; reg[0x900008 / 4] = inst >> 16;
    reg[0x100c90 / 4] |= 0x80000000u;
}
static void the_fault_record_says_who_it_was(void) {
    for (unsigned k = 0; k < 4; k++) {
        const unsigned who = k & 1 ? GPU_PLAYER : GPU_DESKTOP, looks = k & 2 ? GPU_PLAYER : GPU_DESKTOP;
        three();
        CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
        page_fault(who);
        clock_ns += 2 * MS;
        CHECK(!wait_for(looks) && !g.s.lost && g.resets == 1 && !gpu_busy(&g));
        CHECK(g.share.owner[GPU_PLAYER].failed && !g.share.owner[GPU_DESKTOP].failed);
        CHECK(batch_of(GPU_DESKTOP) == TVK_E_BATCH && batch_of(GPU_PLAYER) == TVK_E_BATCH);
        CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP));
    }
    three();
    CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
    page_fault(GPU_APP); /* nobody on the chip: as before, that is not one to go on from */
    clock_ns += 2 * MS;
    CHECK(wait_for(GPU_DESKTOP) < 0 && g.s.lost && !g.resets);
}
static void a_fault_met_by_a_request_is_recovered_too(void) {
    for (unsigned k = 0; k < 6; k++) {
        const unsigned who = k & 1 ? GPU_PLAYER : GPU_DESKTOP, asks = k & 1 ? GPU_DESKTOP : GPU_PLAYER;
        struct tvk_buffer_reply r;
        three();
        if (k >= 4) join(GPU_APP, 0);
        CHECK(!go(who));
        page_fault(who); /* and nobody has looked since */
        if (k >= 4) CHECK(!buffer(GPU_APP, &r));
        else if (k >= 2) CHECK(who == GPU_DESKTOP ? buffer(asks, &r) == TVK_E_DEVICE : !buffer(asks, &r));
        else if (who == GPU_DESKTOP) CHECK(go(asks) == TVK_E_DEVICE);
        else CHECK(go(asks) == TVK_E_REBIND && !go(asks));
        CHECK(!g.s.lost && g.resets == 1 && batch_of(who) == TVK_E_BATCH);
        if (who == GPU_PLAYER) CHECK(g.share.owner[who].failed && !g.share.owner[GPU_DESKTOP].failed);
        for (unsigned i = 0; i < 2; i++) go(GPU_DESKTOP);
        CHECK(!gpu_select(&g, id_of(GPU_DESKTOP)) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP) && !g.s.lost);
    }
}
static void a_player_without_a_channel_meets_a_fault(void) {
    start(1);
    join(GPU_DESKTOP, 0);
    CHECK(!gpu_enroll(&g, GPU_PLAYER) && !go(GPU_DESKTOP));
    page_fault(GPU_DESKTOP);
    struct tvk_buffer_reply r;
    CHECK(!buffer(GPU_PLAYER, &r) && !g.s.lost && g.resets == 1 && batch_of(GPU_DESKTOP) == TVK_E_BATCH);
    CHECK(!gpu_select(&g, id_of(GPU_PLAYER)) && !go(GPU_DESKTOP) && !gpu_sync(&g));
}
static void an_idle_desktop_hears_that_its_setup_is_gone(void) {
    three();
    CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !go(GPU_PLAYER));
    page_fault(GPU_PLAYER);
    clock_ns += 2 * MS;
    CHECK(!gpu_sync(&g) && g.resets == 1 && !g.s.lost);
    CHECK(go(GPU_DESKTOP) == TVK_E_REBIND); /* refused once, and it sends its setup again */
    CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP));
}
/* The copy to the screen is no request of the desktop's, and it waits for the chip itself (review 2027-01-02). */
static uint64_t picture(void) {
    struct tvk_buffer_create_req q = { .hdr = HEADER(q, BUFFER_CREATE), .size = 5120 * 800, .align = 4096, .domain = TVK_DOMAIN_VRAM, .kind = 0x70 };
    struct tvk_buffer_reply r;
    CHECK(!ask(GPU_DESKTOP, &q, sizeof q, &r, sizeof r));
    return r.gpu_va;
}
static uint64_t fault_at; /* the player's job faults then, while the copy waits */
static void delay_fault(void *c, uint32_t us) { delay_(c, us); if (fault_at && clock_ns >= fault_at) { fault_at = 0; page_fault(GPU_PLAYER); } }
static void a_screen_copy_survives_the_players_fault(void) {
    showing = 1;
    for (unsigned k = 0; k < 4; k++) { /* no fault, there before the copy, raised during it, a queue that hangs */
        three();
        const uint64_t at_va = picture();
        if (k == 3) hold = hang_video = 1;
        CHECK(!go(GPU_PLAYER) && !gpu_select(&g, id_of(GPU_DESKTOP)) && g.share.owner[GPU_PLAYER].pending);
        if (k == 3) job[2].done = job[2].taken = ~0ull;
        if (k == 1) page_fault(GPU_PLAYER);
        if (k == 2) fault_at = clock_ns + MS, g.io.delay = delay_fault;
        CHECK(!gpu_show(&g, at_va, 0x30, 0) == !k && !g.s.lost && gpu_role(&g) == GPU_DESKTOP && !fault_at);
        CHECK(g.resets == !!k && !g.share.owner[GPU_DESKTOP].failed && g.share.owner[GPU_PLAYER].failed == !!k);
        if (!k) { CHECK(!wait_for(GPU_PLAYER) && !batch_of(GPU_PLAYER)); continue; }
        CHECK(!gpu_busy(&g) && batch_of(GPU_PLAYER) == TVK_E_BATCH);
        hang_video = hold = 0;
        CHECK(go(GPU_DESKTOP) == TVK_E_REBIND && !go(GPU_DESKTOP) && !gpu_sync(&g) && !gpu_show(&g, at_va, 0x30, 1));
    }
    showing = 0;
}
/* The desktop's own failures, in a batch or a screen copy, with the player idle or decoding beside it. */
static void a_desktop_that_hangs_gets_the_chip_back(void) {
    showing = 1;
    for (unsigned k = 0; k < 12; k++) {
        const int copy = k & 1, busy = k & 2, how = k >> 2; /* GR never ends, the queue is stuck, the marker is missing */
        three();
        const uint64_t at_va = picture();
        video_ns = 5000ull * MS;
        if (busy) CHECK(!go(GPU_PLAYER));
        CHECK(!gpu_select(&g, id_of(GPU_DESKTOP)));
        if (how == 2) no_marker = 1; else hang_gr = 1;
        if (how == 1) stuck = 1;
        if (copy) CHECK(gpu_show(&g, at_va, 0x30, 0) < 0);
        else CHECK(!go(GPU_DESKTOP) && !wait_for(GPU_DESKTOP) && batch_of(GPU_DESKTOP) == TVK_E_BATCH);
        CHECK(!g.s.lost && g.resets == 1 && !gpu_busy(&g) && gpu_role(&g) == GPU_DESKTOP);
        CHECK(!g.share.owner[GPU_DESKTOP].failed && g.share.owner[GPU_PLAYER].failed);
        if (busy) CHECK(batch_of(GPU_PLAYER) == TVK_E_BATCH);
        hang_gr = no_marker = stuck = 0;
        if (copy) CHECK(go(GPU_DESKTOP) == TVK_E_REBIND); /* no batch said so */
        CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP) && !gpu_show(&g, at_va, 0x30, 1));
    }
    showing = 0;
}
/* An app that draws keeps its place when the queue stops at the video, and loses it when its own drawing hangs. */
static void an_app_answers_for_its_own_hang_only(void) {
    for (unsigned own = 0; own < 3; own++) { /* 2: its job stops in the queue */
        three();
        join(GPU_APP, 0);
        if (!own) hang_video = hold = 1;
        video_ns = 5000ull * MS;
        CHECK(!go(GPU_PLAYER));
        if (!own) job[2].done = job[2].taken = ~0ull;
        hang_gr = own == 1;
        stuck = own == 2;
        CHECK(!go(GPU_APP) && !wait_for(GPU_APP) && !g.s.lost && g.resets == 1 && !gpu_busy(&g));
        CHECK(g.share.owner[GPU_APP].failed == !!own && g.share.owner[GPU_PLAYER].failed);
    }
}
/* The wait gives up on the app, and the look right after it must not answer "looked a moment ago" (review 2027-01-02).
 * Tried from several moments, because the answer hung on when the last look was. */
static void an_app_whose_marker_never_comes_fails_alone(void) {
    for (unsigned k = 0; k < 20; k++) {
        start(k & 1);
        join(GPU_DESKTOP, 0);
        join(GPU_APP, 0);
        no_marker = 1;
        CHECK(!go(GPU_APP));
        clock_ns += k * 70000;
        CHECK(!gpu_sync(&g) && !g.s.lost && !g.resets && !g.pending);
        CHECK(g.share.owner[GPU_APP].failed && batch_of(GPU_APP) == TVK_E_BATCH);
        no_marker = 0;
        CHECK(!go(GPU_DESKTOP) && !gpu_sync(&g) && !batch_of(GPU_DESKTOP));
    }
}
static void a_screen_copy_behind_the_decoder_lets_the_processor_rest(void) {
    showing = 1;
    three();
    const uint64_t src = picture();
    hold = 1;
    gr_ns = 2 * MS;
    CHECK(!go(GPU_PLAYER) && !gpu_select(&g, id_of(GPU_DESKTOP)) && !g.pending);
    const uint64_t began = clock_ns;
    spun = 0;
    CHECK(!gpu_show(&g, src, 0x30, 0));
    CHECK(clock_ns - began > 8 * MS);
    CHECK(spun <= MS / 2);
    showing = 0;
}
static void the_fourth_fault_in_a_minute_is_final(void) {
    three();
    for (unsigned i = 0; i < 4; i++) {
        if (i) {
            CHECK(!gpu_depart(&g, GPU_PLAYER));
            g.video_mc = reg[0x200 / 4];
            join(GPU_PLAYER, 1);
        }
        CHECK(!go(GPU_PLAYER));
        go(GPU_DESKTOP); /* refused once after each reset */
        if (!g.share.owner[GPU_DESKTOP].pending && !(gpu_role(&g) == GPU_DESKTOP && g.pending)) CHECK(!go(GPU_DESKTOP));
        page_fault(GPU_PLAYER);
        clock_ns += 2 * MS;
        CHECK(!!wait_for(GPU_DESKTOP) == (i == 3) && g.s.lost == (i == 3));
    }
}
static void switching_video_off_is_refused_while_it_works_beside(void) {
    three();
    CHECK(!go(GPU_PLAYER) && !gpu_select(&g, id_of(GPU_DESKTOP)));
    CHECK(gpu_video_stop(&g) && g.video_mc);
    CHECK(!wait_for(GPU_PLAYER) && !g.s.lost);
}
int main(void) {
    with_the_switch_off_they_take_turns();
    decoding_and_drawing_run_together_without_a_switch();
    a_queue_held_by_the_decoder_only_delays_the_desktop();
    memory_comes_and_goes_while_the_other_one_works();
    a_player_gives_system_memory_back_while_the_desktop_draws();
    an_app_that_draws_takes_the_desktops_turn_and_leaves_the_player();
    an_app_that_decodes_takes_turns_with_the_player();
    a_player_that_draws_stays_in_the_turns();
    sleep_waits_for_both_and_brings_both_back();
    either_may_quit_in_the_middle();
    a_hung_engine_costs_only_the_player();
    a_hung_queue_is_the_players_even_when_the_desktop_notices();
    the_fault_record_says_who_it_was();
    a_fault_met_by_a_request_is_recovered_too();
    a_player_without_a_channel_meets_a_fault();
    an_idle_desktop_hears_that_its_setup_is_gone();
    a_screen_copy_survives_the_players_fault();
    a_desktop_that_hangs_gets_the_chip_back();
    an_app_answers_for_its_own_hang_only();
    an_app_whose_marker_never_comes_fails_alone();
    a_screen_copy_behind_the_decoder_lets_the_processor_rest();
    the_fourth_fault_in_a_minute_is_final();
    switching_video_off_is_refused_while_it_works_beside();
    puts("a video channel beside the desktop's: passed");
}

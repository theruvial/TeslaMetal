// The production core from tvk_core.c, run on Windows against a fake back end.
// No C library: the DLL links with /nodefaultlib, like id-probe's.
#include "tvk_core.h"

#define TEST __declspec(dllexport) int
#define API __declspec(dllexport)
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

// The compiler may ask for these; volatile stops it turning them into calls to themselves.
void *memset(void *p, int v, size_t n) {
    volatile unsigned char *b = p;
    while (n--) *b++ = (unsigned char)v;
    return p;
}
void *memcpy(void *d, const void *s, size_t n) {
    volatile unsigned char *to = d;
    const unsigned char *from = s;
    while (n--) *to++ = *from++;
    return d;
}

// ---- fake back end ----
enum { kMemories = 4096, kChannels = 64 };
static struct {
    int live[kMemories], allocations, releases, bad_release;
    uint64_t sizes[kMemories], next_va, bad_va;
    int channels, fail_alloc, fail_channel, fail_submit, stop_result, submits;
    uint64_t refs[kChannels], last_sequence;
    struct tvk_resolved_buffer buffers[TVK_MAX_SUBMIT_BUFFERS];
    struct tvk_resolved_push pushes[TVK_MAX_PUSHES];
    uint32_t buffer_count, push_count;
} fake;

static int fake_alloc(void *ctx, uint32_t client, uint64_t size, uint32_t align, uint32_t domain,
                      uint32_t kind, uint32_t flags, uint64_t *cookie, uint64_t *va) {
    (void)ctx; (void)client; (void)domain; (void)kind; (void)flags;
    if (fake.fail_alloc) return -1;
    for (int i = 0; i < kMemories; i++) {
        if (fake.live[i]) continue;
        fake.live[i] = 1;
        fake.sizes[i] = size;
        fake.allocations++;
        *cookie = (uint64_t)i + 1000;
        fake.next_va = (fake.next_va + align - 1) & ~(uint64_t)(align - 1);
        *va = fake.bad_va ? fake.bad_va : fake.next_va;
        fake.next_va += size;
        return 0;
    }
    return -1;
}
static void fake_release(void *ctx, uint64_t cookie) {
    (void)ctx;
    uint64_t i = cookie - 1000;
    if (i >= kMemories || !fake.live[i]) { fake.bad_release++; return; }
    fake.live[i] = 0;
    fake.releases++;
}
static int fake_channel_create(void *ctx, uint32_t client, uint64_t ref,
                               const struct tvk_engine_object *objects, uint32_t count, uint64_t *cookie) {
    (void)ctx; (void)client; (void)objects; (void)count;
    if (fake.fail_channel || fake.channels == kChannels) return -1;
    fake.refs[fake.channels] = ref;
    *cookie = (uint64_t)++fake.channels;
    return 0;
}
static int fake_channel_stop(void *ctx, uint64_t cookie) {
    (void)ctx; (void)cookie;
    return fake.stop_result;
}
static int fake_submit(void *ctx, uint64_t cookie, uint64_t sequence, const struct tvk_resolved_buffer *buffers,
                       uint32_t buffer_count, const struct tvk_resolved_push *pushes, uint32_t push_count) {
    (void)ctx; (void)cookie;
    if (fake.fail_submit) return -1;
    fake.submits++;
    fake.last_sequence = sequence;
    memcpy(fake.buffers, buffers, buffer_count * sizeof(*buffers));
    memcpy(fake.pushes, pushes, push_count * sizeof(*pushes));
    fake.buffer_count = buffer_count;
    fake.push_count = push_count;
    return 0;
}
static const struct tvk_ops kOps = { fake_alloc, fake_release, fake_channel_create, fake_channel_stop, fake_submit, 0, 0 };

// ---- world ----
enum { kClients = 3, kObjects = 64 };
static struct tvk_core core;
static struct tvk_client clients[kClients];
static struct tvk_object objects[kObjects];
static const struct tvk_config kConfig = {
    .chipset = 0xaf, .graph_units = 0x03000001, .pushbuf_domains = TVK_DOMAIN_GART,
    .vram_size = 256ull << 20, .gart_size = 1ull << 30, .bar_size = 256ull << 20,
    .max_buffer_size = 64ull << 20, .vram_quota = 128ull << 20, .gart_quota = 128ull << 20,
    .max_buffers = 16, .max_channels = 2, .max_pending = 4, .max_generation = 1000,
};
static struct tvk_config config;

static int start(void) {
    memset(&fake, 0, sizeof(fake));
    fake.next_va = 0x100000;
    fake.stop_result = 1;
    return tvk_core_init(&core, &config, &kOps, 0, clients, kClients, objects, kObjects);
}
static void fresh(void) { config = kConfig; start(); }
static uint32_t open_client(void) {
    uint32_t id = 0;
    tvk_client_open(&core, &id);
    return id;
}

// ---- request builders ----
static struct tvk_hdr header(uint16_t op, size_t size) {
    struct tvk_hdr h = { TVK_MAGIC, TVK_ABI_VERSION, op, (uint32_t)size, 0 };
    return h;
}
static struct tvk_buffer_reply made;
static struct tvk_buffer_create_req creation(uint64_t size, uint32_t domain) {
    struct tvk_buffer_create_req q = { header(TVK_OP_BUFFER_CREATE, sizeof(q)), size, 0x1000, domain, 0, 0, 0, 0 };
    return q;
}
static int create(uint32_t c, const struct tvk_buffer_create_req *q) {
    return tvk_request(&core, c, q, sizeof(*q), &made, sizeof(made));
}
static uint32_t buffer(uint32_t c, uint64_t size) {
    struct tvk_buffer_create_req q = creation(size, TVK_DOMAIN_GART);
    return create(c, &q) == TVK_OK ? made.handle : 0;
}
static int on_handle(uint32_t c, uint16_t op, uint32_t handle) {
    struct tvk_handle_req q = { header(op, sizeof(q)), handle, 0 };
    if (op == TVK_OP_BUFFER_INFO) return tvk_request(&core, c, &q, sizeof(q), &made, sizeof(made));
    return tvk_request(&core, c, &q, sizeof(q), 0, 0);
}
#define CLOSE(c, h) on_handle(c, TVK_OP_BUFFER_CLOSE, h)
#define DESTROY(c, h) on_handle(c, TVK_OP_CHANNEL_DESTROY, h)
#define INFO(c, h) on_handle(c, TVK_OP_BUFFER_INFO, h)
static struct tvk_map_reply mapped;
static int map(uint32_t c, uint32_t h, uint32_t access) {
    struct tvk_map_req q = { header(TVK_OP_BUFFER_MAP, sizeof(q)), h, access };
    return tvk_request(&core, c, &q, sizeof(q), &mapped, sizeof(mapped));
}
static int wait_on(uint32_t c, uint32_t h, uint32_t flags) {
    struct tvk_wait_req q = { header(TVK_OP_WAIT, sizeof(q)), h, flags, 1000 };
    return tvk_request(&core, c, &q, sizeof(q), 0, 0);
}
static struct tvk_channel_reply chan;
static int channel_request(uint32_t c, const struct tvk_channel_create_req *q) {
    return tvk_request(&core, c, q, sizeof(*q), &chan, sizeof(chan));
}
static uint32_t channel(uint32_t c) {
    struct tvk_channel_create_req q = { header(TVK_OP_CHANNEL_CREATE, sizeof(q)), 1, 0, { { 0xbeef5039, TVK_CLASS_M2MF } } };
    return channel_request(c, &q) == TVK_OK ? chan.channel : 0;
}
static struct tvk_submit_req sub;
static struct tvk_submit_reply sent;
// One push of the first 16 bytes of one read buffer.
static void compose(uint32_t ch, uint32_t h) {
    memset(&sub, 0, sizeof(sub));
    sub.hdr = header(TVK_OP_SUBMIT, sizeof(sub));
    sub.channel = ch;
    sub.buffer_count = sub.push_count = 1;
    sub.buffers[0].handle = h;
    sub.buffers[0].access = TVK_ACCESS_READ;
    sub.pushes[0].length = 16;
}
static void add(uint32_t h, uint32_t access) {
    sub.buffers[sub.buffer_count].handle = h;
    sub.buffers[sub.buffer_count++].access = access;
}
static int send(uint32_t c) { return tvk_request(&core, c, &sub, sizeof(sub), &sent, sizeof(sent)); }

// ---- tests ----
TEST test_get_info_reports_the_card_and_limits(void) {
    fresh();
    uint32_t c = open_client();
    struct tvk_get_info_req q = { header(TVK_OP_GET_INFO, sizeof(q)) };
    static struct tvk_info_reply r;
    CHECK(tvk_request(&core, c, &q, sizeof(q), &r, sizeof(r)) == TVK_OK);
    CHECK(r.abi_version == TVK_ABI_VERSION && r.chipset == 0xaf && r.vram_size == 256ull << 20);
    CHECK(r.max_submit_buffers == 1024 && r.max_pushes == 512 && r.max_buffers == 16);
    return 0;
}

TEST test_wrong_magic_version_op_or_size_is_refused(void) {
    fresh();
    uint32_t c = open_client();
    struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_GART);
    q.hdr.magic ^= 1;          CHECK(create(c, &q) == TVK_E_VERSION);
    q = creation(4096, 4); q.hdr.version = 0;  CHECK(create(c, &q) == TVK_E_VERSION);
    q.hdr.version = 2;         CHECK(create(c, &q) == TVK_E_VERSION);
    q = creation(4096, 4); q.hdr.op = 0;       CHECK(create(c, &q) == TVK_E_INVALID);
    q.hdr.op = 10;             CHECK(create(c, &q) == TVK_E_INVALID);
    q.hdr.op = 0xffff;         CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, 4); q.hdr.size++;       CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, 4); q.hdr.reserved = 1; CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, 4);
    made.handle = 77;
    CHECK(tvk_request(&core, c, &q, sizeof(q) - 1, &made, sizeof(made)) == TVK_E_INVALID && made.handle == 0);
    CHECK(tvk_request(&core, c, &q, 8, &made, sizeof(made)) == TVK_E_INVALID);
    CHECK(tvk_request(&core, c, &q, sizeof(q), &made, sizeof(made) - 8) == TVK_E_INVALID);
    CHECK(tvk_request(&core, c, &q, sizeof(q), 0, sizeof(made)) == TVK_E_INVALID);
    CHECK(tvk_request(&core, c, 0, sizeof(q), &made, sizeof(made)) == TVK_E_INVALID);
    CHECK(tvk_request(&core, c, (const char *)&q + 4, sizeof(q), &made, sizeof(made)) == TVK_E_INVALID);
    CHECK(fake.allocations == 0);
    return 0;
}

TEST test_hostile_buffer_sizes_alignments_and_flags_are_refused(void) {
    fresh();
    uint32_t c = open_client();
    static const uint64_t sizes[] = { 0, ~0ull, ~0ull - 4094, 1ull << 63, (64ull << 20) + 1, 1ull << 32 };
    for (int i = 0; i < 6; i++) {
        struct tvk_buffer_create_req q = creation(sizes[i], TVK_DOMAIN_GART);
        CHECK(create(c, &q) == TVK_E_INVALID);
    }
    static const uint32_t aligns[] = { 0, 1, 2048, 0x3000, 0x20000, 0x80000000u };
    for (int i = 0; i < 6; i++) {
        struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_GART);
        q.align = aligns[i];
        CHECK(create(c, &q) == TVK_E_INVALID);
    }
    struct tvk_buffer_create_req q = creation(4096, 0);
    CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_VRAM | TVK_DOMAIN_GART); CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_VRAM); q.kind = 0x71;    CHECK(create(c, &q) == TVK_E_INVALID);
    q.kind = 0x170;                                        CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_GART); q.kind = 0x70;    CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_GART); q.flags = 2;      CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_GART); q.tile_mode = 1;  CHECK(create(c, &q) == TVK_E_INVALID);
    q = creation(4096, TVK_DOMAIN_GART); q.reserved = 1;   CHECK(create(c, &q) == TVK_E_INVALID);
    CHECK(fake.allocations == 0);
    CHECK(buffer(c, 1) && made.size == 4096);
    q = creation(64ull << 20, TVK_DOMAIN_VRAM); q.kind = 0x7c; q.align = 0x10000;
    CHECK(create(c, &q) == TVK_OK && made.size == 64ull << 20 && !(made.gpu_va & 0xffff));
    return 0;
}

TEST test_byte_and_count_quotas_hold_and_are_returned_on_release(void) {
    fresh();
    uint32_t c = open_client(), d = open_client();
    uint32_t a = buffer(c, 64ull << 20);
    CHECK(a && buffer(c, 64ull << 20));
    CHECK(!buffer(c, 1) && fake.allocations == 2);
    CHECK(buffer(d, 4096)); // quotas are per client
    CHECK(CLOSE(c, a) == TVK_OK && buffer(c, 4096));
    for (int i = 0; i < 14; i++) CHECK(buffer(c, 4096));
    struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_GART);
    CHECK(create(c, &q) == TVK_E_QUOTA); // 16 open buffers
    return 0;
}

TEST test_a_back_end_that_fails_or_lies_leaves_nothing_behind(void) {
    fresh();
    uint32_t c = open_client();
    struct tvk_buffer_create_req q = creation(8192, TVK_DOMAIN_GART);
    fake.fail_alloc = 1;              CHECK(create(c, &q) == TVK_E_NOMEM);
    fake.fail_alloc = 0;
    fake.bad_va = 0x1001;             CHECK(create(c, &q) == TVK_E_DEVICE);
    fake.bad_va = 1ull << 40;         CHECK(create(c, &q) == TVK_E_DEVICE);
    fake.bad_va = (1ull << 40) - 4096; CHECK(create(c, &q) == TVK_E_DEVICE);
    fake.bad_va = ~0xfffull;          CHECK(create(c, &q) == TVK_E_DEVICE);
    CHECK(fake.allocations == 4 && fake.releases == 4 && clients[0].gart_used == 0);
    fake.bad_va = 0;
    fake.fail_channel = 1;            CHECK(!channel(c));
    fake.fail_channel = 0;            CHECK(channel(c));
    return 0;
}

TEST test_double_close_and_stale_handles_are_refused(void) {
    fresh();
    uint32_t c = open_client();
    uint32_t a = buffer(c, 4096);
    CHECK(CLOSE(c, a) == TVK_OK);
    CHECK(CLOSE(c, a) == TVK_E_NOENT && fake.releases == 1 && !fake.bad_release);
    uint32_t b = buffer(c, 4096); // same slot, next generation
    CHECK((b & 0xfff) == (a & 0xfff) && b != a);
    CHECK(INFO(c, a) == TVK_E_NOENT && map(c, a, 1) == TVK_E_NOENT && wait_on(c, a, 0) == TVK_E_NOENT);
    CHECK(CLOSE(c, a) == TVK_E_NOENT && INFO(c, b) == TVK_OK && made.handle == b);
    static const uint32_t junk[] = { 0, 1, 0xfff, 0x1000, 0xffffffffu, 0x7ffff401u };
    for (int i = 0; i < 6; i++) CHECK(CLOSE(c, junk[i]) == TVK_E_NOENT);
    return 0;
}

TEST test_a_worn_out_handle_slot_is_retired_not_wrapped(void) {
    fresh();
    config.max_generation = 2;
    CHECK(start() == TVK_OK);
    uint32_t c = open_client();
    uint32_t first = buffer(c, 4096);
    CLOSE(c, first);
    uint32_t second = buffer(c, 4096);
    CLOSE(c, second);
    uint32_t third = buffer(c, 4096);
    CHECK((second & 0xfff) == (first & 0xfff));
    CHECK((third & 0xfff) != (first & 0xfff) && third != first && third != second);
    return 0;
}

TEST test_another_clients_handles_are_useless(void) {
    fresh();
    uint32_t a = open_client(), b = open_client();
    uint32_t mine = buffer(a, 4096), ch = channel(a), theirs = channel(b);
    CHECK(INFO(b, mine) == TVK_E_NOENT && CLOSE(b, mine) == TVK_E_NOENT);
    CHECK(map(b, mine, 1) == TVK_E_NOENT && wait_on(b, mine, 0) == TVK_E_NOENT);
    compose(theirs, mine);
    CHECK(send(b) == TVK_E_NOENT);
    uint32_t own = buffer(a, 4096), other = buffer(b, 4096);
    CHECK(own && other);
    compose(ch, own); // b names a's channel; a has one channel so b's slot numbers may match
    CHECK(send(b) == TVK_E_NOENT);
    CHECK(fake.submits == 0 && INFO(a, mine) == TVK_OK);
    return 0;
}

TEST test_requests_from_unknown_or_dead_clients_are_refused(void) {
    fresh();
    uint32_t a = open_client();
    CHECK(buffer(a, 4096));
    CHECK(!buffer(0, 4096) && !buffer(a + 1, 4096) && !buffer(0xffffffffu, 4096) && !buffer(a + 0x10000, 4096));
    CHECK(tvk_client_death(&core, a) == TVK_OK);
    CHECK(!buffer(a, 4096) && tvk_client_death(&core, a) == TVK_E_NOENT);
    uint32_t b = open_client(); // same slot, new id
    CHECK(b != a && (b & 0xffff) == (a & 0xffff) && !buffer(a, 4096) && buffer(b, 4096));
    CHECK(open_client() && open_client() && !open_client());
    return 0;
}

TEST test_tiled_storage_cannot_supply_fifo_commands(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c);
    struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_VRAM);
    q.kind = 0x70;
    CHECK(create(c, &q) == TVK_OK);
    compose(ch, made.handle);
    CHECK(send(c) == TVK_E_INVALID && !fake.submits);
    return 0;
}

TEST test_submit_hands_the_back_end_checked_addresses(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c);
    uint32_t a = buffer(c, 8192);
    uint64_t va = made.gpu_va;
    uint32_t b = buffer(c, 4096);
    compose(ch, a);
    add(b, TVK_ACCESS_WRITE);
    sub.pushes[0].offset = 8176;
    CHECK(send(c) == TVK_OK && sent.sequence == 1 && fake.submits == 1);
    CHECK(fake.buffer_count == 2 && fake.push_count == 1);
    CHECK(fake.pushes[0].gpu_va == va + 8176 && fake.pushes[0].length == 16);
    CHECK(fake.buffers[0].cookie == 1000 && fake.buffers[1].access == TVK_ACCESS_WRITE);
    return 0;
}

TEST test_huge_counts_and_dirty_unused_entries_are_refused(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    static const uint32_t counts[] = { 0, 1025, 0x80000000u, 0xffffffffu };
    for (int i = 0; i < 4; i++) {
        compose(ch, a); sub.buffer_count = counts[i]; CHECK(send(c) == TVK_E_INVALID);
        compose(ch, a); sub.push_count = counts[i];   CHECK(send(c) == TVK_E_INVALID);
    }
    compose(ch, a); sub.push_count = 513;             CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.flags = 1;                    CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.buffers[1023].handle = a;     CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.pushes[511].length = 4;       CHECK(send(c) == TVK_E_INVALID);
    struct tvk_channel_create_req q = { header(TVK_OP_CHANNEL_CREATE, sizeof(q)), 9, 0, { { 1, TVK_CLASS_2D } } };
    CHECK(channel_request(c, &q) == TVK_E_INVALID);
    q.object_count = 0xffffffffu;                     CHECK(channel_request(c, &q) == TVK_E_INVALID);
    q.object_count = 0;                               CHECK(channel_request(c, &q) == TVK_E_INVALID);
    q.object_count = 2; q.objects[1] = q.objects[0];  CHECK(channel_request(c, &q) == TVK_E_INVALID);
    q.object_count = 1; q.objects[1].handle = 0; q.objects[1].oclass = 0; q.objects[0].oclass = 0x506f;
    CHECK(channel_request(c, &q) == TVK_E_INVALID);
    q.objects[0].oclass = TVK_CLASS_MSVLD; /* a video channel is a channel like any other here */
    CHECK(channel_request(c, &q) == TVK_OK);
    CHECK(fake.submits == 0);
    return 0;
}

TEST test_push_ranges_that_overflow_or_leave_the_buffer_are_refused(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    static const uint64_t bad[][2] = {
        { 4096, 4 }, { 4092, 8 }, { 0, 4100 }, { 0, 0 }, { 0, 2 }, { 2, 4 }, { ~0ull - 3, 8 },
        { 4, ~0ull - 3 }, { 1ull << 32, 16 }, { 0, (1ull << 32) + 16 }, { 0, 0x800000 },
    };
    for (int i = 0; i < 11; i++) {
        compose(ch, a);
        sub.pushes[0].offset = bad[i][0];
        sub.pushes[0].length = bad[i][1];
        CHECK(send(c) == TVK_E_INVALID);
    }
    compose(ch, a); sub.pushes[0].buffer_index = 1;           CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.pushes[0].buffer_index = 0xffffffffu; CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.pushes[0].reserved = 1;               CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.pushes[0].length = 4096;              CHECK(send(c) == TVK_OK);
    return 0;
}

TEST test_access_flags_and_duplicate_buffers_are_checked(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_GART);
    q.flags = TVK_BUF_GPU_READONLY;
    CHECK(create(c, &q) == TVK_OK);
    uint32_t ro = made.handle;
    compose(ch, a); sub.buffers[0].access = 0;                 CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.buffers[0].access = 4 | 1;             CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); sub.buffers[0].access = TVK_ACCESS_WRITE;  CHECK(send(c) == TVK_E_PERM);
    compose(ch, a); add(a, TVK_ACCESS_WRITE);                  CHECK(send(c) == TVK_E_INVALID);
    compose(ch, a); add(ro, TVK_ACCESS_WRITE);                 CHECK(send(c) == TVK_E_PERM);
    compose(ch, a); add(0x12345678, TVK_ACCESS_READ);          CHECK(send(c) == TVK_E_NOENT);
    compose(ch, ro);                                           CHECK(send(c) == TVK_OK);
    CHECK(fake.submits == 1);
    return 0;
}

TEST test_a_refused_submission_changes_nothing(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    compose(ch, a);
    fake.fail_submit = 1;
    CHECK(send(c) == TVK_E_DEVICE && sent.sequence == 0);
    CHECK(wait_on(c, a, TVK_WAIT_WRITE) == TVK_OK);
    CHECK(CLOSE(c, a) == TVK_OK && fake.releases == 1);
    return 0;
}

TEST test_wait_sees_reads_only_when_the_cpu_wants_to_write(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096), b = buffer(c, 4096);
    compose(ch, a);
    add(b, TVK_ACCESS_WRITE);
    CHECK(send(c) == TVK_OK);
    CHECK(wait_on(c, a, 0) == TVK_OK && wait_on(c, a, TVK_WAIT_WRITE) == TVK_E_BUSY);
    CHECK(wait_on(c, b, 0) == TVK_E_BUSY && wait_on(c, b, TVK_WAIT_NOWAIT) == TVK_E_BUSY);
    CHECK(wait_on(c, b, 4) == TVK_E_INVALID);
    struct tvk_wait_req q = { header(TVK_OP_WAIT, sizeof(q)), b, 0, ~0ull };
    CHECK(tvk_request(&core, c, &q, sizeof(q), 0, 0) == TVK_E_INVALID);
    CHECK(tvk_completed(&core, fake.refs[0], 1) == TVK_OK);
    CHECK(wait_on(c, a, TVK_WAIT_WRITE) == TVK_OK && wait_on(c, b, TVK_WAIT_WRITE) == TVK_OK);
    return 0;
}

TEST test_a_closed_buffer_stays_allocated_while_work_is_in_flight(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    uint32_t unlisted = buffer(c, 4096);
    compose(ch, a);
    CHECK(send(c) == TVK_OK && send(c) == TVK_OK);
    CHECK(CLOSE(c, a) == TVK_OK && CLOSE(c, unlisted) == TVK_OK);
    CHECK(INFO(c, a) == TVK_E_NOENT && CLOSE(c, a) == TVK_E_NOENT);
    CHECK(send(c) == TVK_E_NOENT && fake.releases == 0 && clients[0].gart_used == 8192);
    CHECK(tvk_completed(&core, fake.refs[0], 1) == TVK_OK && fake.releases == 0);
    CHECK(tvk_completed(&core, fake.refs[0], 2) == TVK_OK && fake.releases == 2 && clients[0].gart_used == 0);
    return 0;
}

TEST test_completion_reports_that_make_no_sense_are_refused(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    compose(ch, a);
    CHECK(send(c) == TVK_OK);
    uint64_t ref = fake.refs[0];
    CHECK(tvk_completed(&core, ref, 2) == TVK_E_INVALID && tvk_completed(&core, ref, ~0ull) == TVK_E_INVALID);
    CHECK(tvk_completed(&core, ref + 1, 1) == TVK_E_NOENT && tvk_completed(&core, ref + (1ull << 32), 1) == TVK_E_NOENT);
    CHECK(tvk_completed(&core, 0, 0) == TVK_E_NOENT && tvk_completed(&core, ~0ull, 0) == TVK_E_NOENT);
    CHECK(tvk_channel_stopped(&core, ref) == TVK_E_INVALID); // nobody asked it to stop
    CHECK(tvk_completed(&core, ref, 1) == TVK_OK && tvk_completed(&core, ref, 0) == TVK_E_INVALID);
    return 0;
}

TEST test_pending_submissions_and_channels_are_limited(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    CHECK(ch && channel(c) && !channel(c));
    compose(ch, a);
    for (int i = 0; i < 4; i++) CHECK(send(c) == TVK_OK);
    CHECK(send(c) == TVK_E_QUOTA);
    CHECK(tvk_completed(&core, fake.refs[0], 1) == TVK_OK && send(c) == TVK_OK);
    fake.stop_result = 0;
    CHECK(DESTROY(c, ch) == TVK_OK && DESTROY(c, ch) == TVK_E_NOENT && send(c) == TVK_E_NOENT);
    CHECK(!channel(c)); // still stopping, so it still counts
    CHECK(tvk_channel_stopped(&core, fake.refs[0]) == TVK_OK);
    uint32_t again = channel(c);
    CHECK(again && again != ch && send(c) == TVK_E_NOENT);
    CHECK(tvk_completed(&core, fake.refs[0], 5) == TVK_E_NOENT); // the old channel's ref is dead
    return 0;
}

TEST test_client_death_with_work_in_flight_frees_nothing_until_the_channel_stops(void) {
    fresh();
    uint32_t c = open_client(), ch = channel(c), a = buffer(c, 4096);
    CHECK(buffer(c, 4096));
    compose(ch, a);
    CHECK(send(c) == TVK_OK);
    fake.stop_result = 0;
    CHECK(tvk_client_death(&core, c) == TVK_OK && fake.releases == 0);
    uint32_t d = open_client();
    CHECK((d & 0xffff) != (c & 0xffff)); // the dead slot is not reused yet
    CHECK(tvk_channel_stopped(&core, fake.refs[0]) == TVK_OK && fake.releases == 2 && !fake.bad_release);
    CHECK((open_client() & 0xffff) == (c & 0xffff));
    return 0;
}

TEST test_an_unclear_stop_answer_is_treated_as_not_stopped(void) {
    fresh();
    uint32_t c = open_client();
    CHECK(channel(c) && buffer(c, 4096));
    fake.stop_result = -5;
    CHECK(tvk_client_death(&core, c) == TVK_OK && fake.releases == 0);
    return 0;
}

TEST test_a_mapping_holds_memory_after_close_until_it_is_gone(void) {
    fresh();
    uint32_t c = open_client(), d = open_client(), a = buffer(c, 8192);
    static struct tvk_mapping m, n;
    CHECK(tvk_mapping_take(&core, c, a, &m) == TVK_E_PERM); // no BUFFER_MAP yet
    CHECK(map(c, a, 0) == TVK_E_INVALID && map(c, a, 4) == TVK_E_INVALID);
    CHECK(map(c, a, TVK_ACCESS_READ) == TVK_OK && mapped.map_type == a && mapped.size == 8192);
    CHECK(map(c, a, 3) == TVK_OK && map(c, a, TVK_ACCESS_READ) == TVK_OK); // not taken yet
    CHECK(tvk_mapping_take(&core, d, a, &n) == TVK_E_NOENT && n.cookie == 0);
    CHECK(tvk_mapping_take(&core, c, a, &m) == TVK_OK && m.cookie == 1000 && m.access == TVK_ACCESS_READ);
    CHECK(tvk_mapping_take(&core, c, a, &n) == TVK_E_BUSY && map(c, a, 3) == TVK_E_BUSY);
    CHECK(CLOSE(c, a) == TVK_OK && fake.releases == 0);
    CHECK(tvk_unmapped(&core, m.ref + (1ull << 32)) == TVK_E_NOENT && tvk_unmapped(&core, 0) == TVK_E_NOENT);
    CHECK(tvk_unmapped(&core, m.ref) == TVK_OK && fake.releases == 1);
    CHECK(tvk_unmapped(&core, m.ref) == TVK_E_NOENT);
    uint32_t b = buffer(c, 4096);
    CHECK(map(c, b, 3) == TVK_OK && CLOSE(c, b) == TVK_OK && fake.releases == 2); // never taken
    uint32_t e = buffer(c, 4096);
    CHECK(map(c, e, 3) == TVK_OK && tvk_mapping_take(&core, c, e, &m) == TVK_OK && CLOSE(c, e) == TVK_OK);
    CHECK(tvk_client_death(&core, c) == TVK_OK && fake.releases == 3 && tvk_unmapped(&core, m.ref) == TVK_E_NOENT);
    return 0;
}

TEST test_tiled_or_unreachable_memory_cannot_be_mapped(void) {
    fresh();
    uint32_t c = open_client();
    struct tvk_buffer_create_req q = creation(4096, TVK_DOMAIN_VRAM);
    q.kind = 0x70;
    CHECK(create(c, &q) == TVK_OK && map(c, made.handle, 1) == TVK_E_PERM);
    config.bar_size = 128ull << 20; // BAR smaller than VRAM
    CHECK(start() == TVK_OK);
    c = open_client();
    q = creation(4096, TVK_DOMAIN_VRAM);
    CHECK(create(c, &q) == TVK_OK && map(c, made.handle, 1) == TVK_E_PERM);
    CHECK(map(c, buffer(c, 4096), 3) == TVK_OK);
    return 0;
}

TEST test_a_bad_configuration_does_not_start(void) {
    fresh();
    config.max_buffers = 1025;            CHECK(start() == TVK_E_INVALID);
    config = kConfig; config.max_channels = 5;            CHECK(start() == TVK_E_INVALID);
    config = kConfig; config.max_generation = 0x100000;   CHECK(start() == TVK_E_INVALID);
    config = kConfig; config.max_buffer_size = ~0ull;     CHECK(start() == TVK_E_INVALID);
    config = kConfig; config.max_pending = 0;             CHECK(start() == TVK_E_INVALID);
    static const struct tvk_ops holes = { fake_alloc, fake_release, fake_channel_create, 0, fake_submit, 0, 0 };
    CHECK(tvk_core_init(&core, &kConfig, &holes, 0, clients, kClients, objects, kObjects) == TVK_E_INVALID);
    return 0;
}

// ---- thin doors for the Python reference model in tests.py ----
API void w_reset(void) { fresh(); }
API uint32_t w_open(void) { return open_client(); }
API int w_death(uint32_t c) { return tvk_client_death(&core, c); }
API int w_request(uint32_t c, const void *in, uint32_t in_size, void *out, uint32_t out_size) {
    return tvk_request(&core, c, in, in_size, out, out_size);
}
API void w_stop_result(int r) { fake.stop_result = r; }
API int w_channels(void) { return fake.channels; }
API uint64_t w_ref(int i) { return fake.refs[i]; }
API int w_completed(uint64_t ref, uint64_t seq) { return tvk_completed(&core, ref, seq); }
API int w_stopped(uint64_t ref) { return tvk_channel_stopped(&core, ref); }
API int w_take(uint32_t c, uint32_t type, uint64_t *ref) {
    static struct tvk_mapping m;
    int r = tvk_mapping_take(&core, c, type, &m);
    *ref = m.ref;
    return r;
}
API int w_unmapped(uint64_t ref) { return tvk_unmapped(&core, ref); }
API int w_live(void) { return fake.allocations - fake.releases; }
API int w_bad_releases(void) { return fake.bad_release; }

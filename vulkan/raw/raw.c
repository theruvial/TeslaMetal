/*
 * Use exactly the IOKit backend used by Tesla so fake and Mac exercise the
 * same lifetime, mappings and WAIT path. First failure stops scheduling.
 * SPDX-License-Identifier: MIT
 */
#include "raw.h"
#include "tvk_control.h"
#include "tvk_iokit.h"
#include "fixture.inc"

#ifndef TVK_FAKE_IOKIT
int raw_mac_kill(void);
void raw_pause(void);
#endif

struct test {
    const char *dir;
    tvk_dev_t dev;
    unsigned line, stage, checked, got, expected;
    struct gpu_status status;
};

static int failure(struct test *t, int rc, unsigned line)
{
    if (!t->line) t->line = line;
    return rc;
}
#define TRY(expr) do { int e_ = (expr); if (e_) return failure(t, e_, __LINE__); } while (0)
#define CHECK(expr) do { if (!(expr)) return failure(t, -EIO, __LINE__); } while (0)

static int find_gpu(const void *candidate, void *ctx)
{
    const struct tvk_candidate *gpu = candidate;
    struct test *t = ctx;
    if (gpu->vendor != 0x10de || gpu->info.pci_device != 0x08a0) return 0;
    TRY(tvk_io_open(gpu->service, &t->dev));
    return 1;
}

static int connect_gpu(struct test *t)
{
    int result = tvk_platform_enumerate(find_gpu, t);
    if (result < 0) return result;
    return result == 1 ? 0 : -ENODEV;
}

#ifndef TVK_FAKE_IOKIT
static void print_transfer(const struct gpu_transfers *v)
{
    printf("{\"scanned_bytes\":%llu,\"upload_bytes\":%llu,\"upload_ns\":%llu,"
           "\"merge_bytes\":%llu,\"merge_ns\":%llu}",
           (unsigned long long)v->scanned_bytes,(unsigned long long)v->upload_bytes,
           (unsigned long long)v->upload_ns,(unsigned long long)v->merge_bytes,
           (unsigned long long)v->merge_ns);
}

/* Read once, even while a workload owns the channel. Never cycle the chip. */
int raw_metrics(void)
{
    struct test t = {0};
    struct gpu_status_ext s = {0};
    struct tvk_hdr h = { TVK_MAGIC, TVK_ABI_VERSION, TVK_OP_STATUS, sizeof(h), 0 };
    uint64_t rc = UINT64_MAX;
    int err = connect_gpu(&t);
    if (!err) {
        err = tvk_io_call(t.dev,&h,&s,sizeof(s),&rc);
        tvk_platform_close(t.dev);
    }
    if (err || rc) {
        fprintf(stderr,"Extended STATUS requires TVKGPU 1.1.0 and authorized access (io %d, status %llu)\n",
                err,(unsigned long long)rc);
        return 1;
    }
    printf("{\"lost\":%u,\"reason\":%u,\"batches\":%llu,\"last\":",
           s.base.lost,s.base.reason,(unsigned long long)s.batches);
    print_transfer(&s.last);
    printf(",\"total\":");
    print_transfer(&s.total);
    printf("}\n");
    return s.base.lost != 0;
}
#endif

static int control(struct test *t, uint16_t op)
{
    struct tvk_hdr h = { TVK_MAGIC, TVK_ABI_VERSION, op, sizeof(h), 0 };
    uint64_t status = UINT64_MAX;
    struct gpu_status snapshot = {0};
    int read = op == TVK_OP_STATUS;
    TRY(tvk_io_call(t->dev, &h, read ? &snapshot : NULL, read ? sizeof(snapshot) : 0, &status));
    if (status != TVK_OK) return failure(t, status < 256 ? (int)status : -EPROTO, __LINE__);
    if (read) t->status = snapshot;
    return 0;
}

static int idle(struct test *t)
{
    /* Death notifications can follow process exit. Never retry work itself. */
    for (unsigned i = 0; i < 501; ++i) {
        TRY(control(t, TVK_OP_STATUS));
        CHECK(t->status.boot0 == 0x0af000a2 && !t->status.lost);
        if (!t->status.active) {
            CHECK(!t->status.up && !t->status.bound);
            return 0;
        }
#ifndef TVK_FAKE_IOKIT
        raw_pause();
#endif
    }
    return failure(t, -ETIMEDOUT, __LINE__);
}

static int alloc_bo(struct test *t, struct tvk_bo *bo, uint32_t n, unsigned align)
{
    unsigned size = n * 4096u;
    TRY(tvk_bo_new(t->dev, size, align, TVK_DOMAIN_GART, 0, 0, bo));
    CHECK(bo->size == size && bo->offset && bo->offset <= UINT32_MAX - size + 1u &&
          !(bo->offset & (align - 1)));
    TRY(tvk_bo_map(t->dev, bo));
    volatile uint32_t *p = bo->map;
    for (unsigned i = 0; i < size / 4; i++) CHECK(!p[i]);
    return 0;
}

static int close_bo(struct test *t, struct tvk_bo *bo)
{
    tvk_bo_free(t->dev, bo);
    CHECK(!bo->handle && !bo->map);
    return 0;
}

static uint32_t pattern(unsigned i)
{
    return 0x31415926u + i * 0x9e3779b9u;
}

static int match(struct test *t, uint32_t got, uint32_t expected)
{
    if (got != expected) {
        t->got = got;
        t->expected = expected;
        return failure(t, -EIO, __LINE__);
    }
    ++t->checked;
    return 0;
}

static int buffer_test(struct test *t)
{
    struct tvk_bo bo;
    TRY(alloc_bo(t, &bo, 1, 4096));
    volatile uint32_t *p = bo.map;
    for (unsigned i = 0; i < 1024; i++) p[i] = pattern(i);
    for (unsigned i = 0; i < 1024; i++) TRY(match(t, p[i], pattern(i)));
    uint32_t old = bo.handle;
    TRY(close_bo(t, &bo));
    CHECK(tvk_bo_info(t->dev, old, &bo) == -ENOENT);
    return 0;
}

/* Keep the release private to the driver. A CPU write WAIT on the push BO
 * also waits for GPU reads. A read WAIT alone could miss that submission. */
static int send_batch(struct test *t, struct tvk_channel *chan, struct tvk_bo *push,
                      size_t bytes, struct tvk_submit_bo *refs, unsigned count,
                      raw_kill_fn kill_client)
{
    struct tvk_push_entry entry = { push, 0, (uint32_t)bytes };
    TRY(tvk_channel_submit(chan, &entry, 1, refs, count));
    if (kill_client) {
        int rc = kill_client(t->dev);
        t->dev = 0;
        return rc;
    }
    TRY(tvk_bo_wait(t->dev, push, true, false));
    TRY(control(t, TVK_OP_STATUS));
    CHECK(t->status.bound && !t->status.lost && t->status.submitted &&
          t->status.submitted == t->status.completed);
    return 0;
}

static int copy_or_fence(struct test *t, int copy, raw_kill_fn kill_client)
{
    struct tvk_bo push, src, dst;
    struct tvk_channel chan;
    TRY(alloc_bo(t, &push, 1, 4096));
    if (copy) {
        TRY(alloc_bo(t, &src, 1, 4096));
        TRY(alloc_bo(t, &dst, 1, 4096));
        for (unsigned i = 0; i < 1024; ++i) {
            ((volatile uint32_t*)src.map)[i] = pattern(i);
            ((volatile uint32_t*)dst.map)[i] = ~pattern(i);
        }
    }
    TRY(tvk_channel_new(t->dev, &chan));
    if (!copy) {
        /* Zero-filled NOPs plus the kernel release. */
        TRY(send_batch(t, &chan, &push, 128, NULL, 0, NULL));
    } else {
        TRY(tvk_channel_object_new(&chan, 0xbeef5039, TVK_CLASS_M2MF));
        const uint32_t commands[] = {
            tvk_pkhdr(4, 0, 1), 0xbeef5039,
            tvk_pkhdr(4, 0x180, 3), 2, 1, 1,
            tvk_pkhdr(4, 0x200, 1), 1,
            tvk_pkhdr(4, 0x21c, 1), 1,
            tvk_pkhdr(4, 0x238, 2), 0, 0,
            tvk_pkhdr(4, 0x30c, 8), (uint32_t)src.offset, (uint32_t)dst.offset,
            64, 64, 64, 64, 0x101, 0,
            tvk_pkhdr(4, 0x100, 1), 0,
        };
        memcpy(push.map, commands, sizeof(commands));
        struct tvk_submit_bo refs[] = { {&src, false}, {&dst, true} };
        TRY(send_batch(t, &chan, &push, sizeof(commands), refs, 2, kill_client));
        if (kill_client) return 0;
        TRY(tvk_bo_wait(t->dev, &dst, false, false));
        for (unsigned i = 0; i < 1024; ++i) {
            TRY(match(t, ((volatile uint32_t*)src.map)[i], pattern(i)));
            TRY(match(t, ((volatile uint32_t*)dst.map)[i], pattern(i)));
        }
    }
    tvk_channel_free(&chan);
    CHECK(!chan.id);
    if (copy) {
        TRY(close_bo(t, &dst));
        TRY(close_bo(t, &src));
    }
    return close_bo(t, &push);
}

/* Every allocation includes canaries on both sides, including the push.
 * Mark even read operands writable so a shadow merge exposes stray stores. */
static int guarded(struct test *t, struct tvk_bo *bo, unsigned count, int system)
{
    unsigned domain = system ? TVK_DOMAIN_SYSTEM : TVK_DOMAIN_GART;
    unsigned bytes = (count + 2) * 4096;
    TRY(tvk_bo_new(t->dev, bytes, 4096, domain, 0, 0, bo));
    CHECK(bo->domain == domain && bo->size == bytes && !(bo->offset & 4095) &&
          bo->offset && bo->offset <= UINT32_MAX - bytes);
    TRY(tvk_bo_map(t->dev, bo));
    volatile uint32_t *p = bo->map;
    for (unsigned i = 0; i < bytes/4; ++i) CHECK(!p[i]);
    return 0;
}

static uint32_t canary(unsigned which, unsigned i)
{
    return pattern(i) ^ ((which+1) * 0x13579bdu);
}

static int system_copy(struct test *t, unsigned step, unsigned pass, uint64_t *previous,
                       struct tvk_channel *ch)
{
    struct tvk_bo push, arena, sys;
    unsigned rows = step == 10 ? 16 : 1;
    for (;;) {
        TRY(guarded(t,&sys,rows,1));
        if (step != 10 || sys.scattered) break;
        TRY(close_bo(t,&sys));
        /* Never report scatter coverage for a contiguous run. Even the
         * final attempt fits the smallest nonzero 1 MiB boot limit. */
        CHECK(rows < 254);
        rows = rows < 128 ? rows * 2 : 254;
    }
    if (*previous) CHECK(sys.offset == *previous);
    *previous = sys.offset;
    TRY(guarded(t,&arena,rows,0));
    TRY(guarded(t,&push,1,0));
    struct tvk_bo *src = step == 9 ? &sys : &arena;
    struct tvk_bo *dst = step == 9 ? &arena : &sys;
    struct tvk_bo *all[] = { src,dst,&push };
    for (unsigned b = 0; b < 3; ++b) {
        volatile uint32_t *p = all[b]->map;
        for (unsigned i = 0; i < all[b]->size/4; ++i) p[i] = canary(b,i);
    }
    unsigned salt = step * 0x100000u + pass * 0x80000u;
    for (unsigned i = 0; i < rows*1024; ++i) {
        ((volatile uint32_t *)src->map)[1024+i] = pattern(salt+i);
        ((volatile uint32_t *)dst->map)[1024+i] = ~pattern(salt+i);
    }
    if (!ch->id) {
        TRY(tvk_channel_new(t->dev,ch));
        TRY(tvk_channel_object_new(ch,0xbeef5039,TVK_CLASS_M2MF));
    }
    const uint32_t commands[] = {
        tvk_pkhdr(4,0,1), 0xbeef5039,
        tvk_pkhdr(4,0x180,3), 2,1,1,
        tvk_pkhdr(4,0x200,1), 1,
        tvk_pkhdr(4,0x21c,1), 1,
        tvk_pkhdr(4,0x238,2), 0,0,
        tvk_pkhdr(4,0x30c,8), (uint32_t)src->offset+4096, (uint32_t)dst->offset+4096,
        4096,4096,4096,rows,0x101,0,
        tvk_pkhdr(4,0x100,1), 0,
    };
    memcpy((uint32_t *)push.map+1024,commands,sizeof(commands));
    struct tvk_submit_bo refs[] = { {src,false},{src,true},{dst,true},{&push,true} };
    struct tvk_push_entry entry = { &push,4096,sizeof(commands) };
    /* Warm the destination immediately before submission. On the coherency
     * pass, read it back immediately after WAIT, without STATUS or remapping. */
    volatile uint32_t *out = (volatile uint32_t *)dst->map + 1024;
    if (step == 11)
        for (unsigned i = 0; i < 1024; ++i) CHECK(out[i] == ~pattern(salt+i));
    TRY(tvk_channel_submit(ch,&entry,1,refs,4));
    TRY(tvk_bo_wait(t->dev,dst,false,false));
    for (unsigned i = 0; i < rows*1024; ++i)
        TRY(match(t,out[i],pattern(salt+i)));
    for (unsigned i = 0; i < rows*1024; ++i)
        TRY(match(t,((volatile uint32_t *)src->map)[1024+i],pattern(salt+i)));
    for (unsigned b = 0; b < 3; ++b) {
        volatile uint32_t *p = all[b]->map;
        for (unsigned i = 0; i < 1024; ++i) {
            unsigned end = (unsigned)(all[b]->size/4)-1024+i;
            TRY(match(t,p[i],canary(b,i)));
            TRY(match(t,p[end],canary(b,end)));
        }
    }
    /* For reuse keep the same channel live, as Vulkan does on resize. */
    if (step != 12 || pass == 2) {
        tvk_channel_free(ch);
        CHECK(!ch->id);
    }
    TRY(close_bo(t,&push));
    TRY(close_bo(t,&arena));
    return close_bo(t,&sys);
}

static FILE *output(struct test *t, const char *name)
{
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", t->dir, name);
    if (n < 0 || (size_t)n >= sizeof(path)) return NULL;
#ifdef _MSC_VER
    FILE *f = NULL;
    return fopen_s(&f, path, "wbx") ? NULL : f;
#else
    return fopen(path, "wbx");
#endif
}

static int pixels(struct test *t, const uint32_t *data, int draw)
{
    FILE *f = output(t, draw ? "raw-triangle.bin" : "raw-clear.bin");
    CHECK(f);
    size_t n = fwrite(data, 4, 65536, f);
    int rc = fclose(f);
    CHECK(n == 65536 && !rc);
    /* Doubled pixel centers against the exact three half planes. The Mac
     * wrapper independently invokes raw/analyse.py on both captures. */
    for (unsigned i = 0; i < 65536; ++i) {
        unsigned x = 2 * (i % 256) + 1, y = 2 * (i / 256) + 1;
        int red = draw && y >= 64 && 2*x >= y+64 && 2*x+y <= 960;
        TRY(match(t, data[i], red ? 0xffff0000u : 0xff0000ffu));
    }
    return 0;
}

static int triangle(struct test *t)
{
    struct tvk_bo bo[NRES], push;
    struct tvk_submit_bo refs[NRES];
    struct tvk_channel chan;
    for (unsigned i = 0; i < NRES; i++) {
        TRY(alloc_bo(t, &bo[i], pages[i], 65536));
        refs[i] = (struct tvk_submit_bo){ &bo[i], i==TARGET || i==TLS || i==STACK };
    }
    TRY(alloc_bo(t, &push, 1, 4096));
    for (unsigned i = 0; i < 65536; ++i) ((volatile uint32_t*)bo[TARGET].map)[i] = 0xdeadbeefu;
    init_data(bo);
    TRY(tvk_channel_new(t->dev, &chan));
    TRY(tvk_channel_object_new(&chan, 0xbeef5097, TVK_CLASS_3D));
    t->stage = 1;
    TRY(send_batch(t, &chan, &push, emit_setup(bo, push.map), refs, NRES, NULL));
    t->stage = 2;
    TRY(send_batch(t, &chan, &push, emit_clear(bo, push.map), refs, NRES, NULL));
    TRY(tvk_bo_wait(t->dev, &bo[TARGET], false, false));
    TRY(pixels(t, bo[TARGET].map, 0));
    t->stage = 3;
    TRY(send_batch(t, &chan, &push, emit_draw(bo, push.map), refs, NRES, NULL));
    TRY(tvk_bo_wait(t->dev, &bo[TARGET], false, false));
    TRY(pixels(t, bo[TARGET].map, 1));
    tvk_channel_free(&chan);
    CHECK(!chan.id);
    for (unsigned i = 0; i < NRES; ++i) TRY(close_bo(t, &bo[i]));
    return close_bo(t, &push);
}

int raw_victim(raw_kill_fn kill_client)
{
    struct test test = {0};
    struct test *t = &test;
    if (!kill_client) return -EINVAL;
    TRY(connect_gpu(t));
    int rc = copy_or_fence(t, 1, kill_client);
    if (t->dev) tvk_platform_close(t->dev);
    return rc;
}

static int execute(struct test *t, unsigned step, raw_kill_fn kill_client)
{
    TRY(connect_gpu(t));
    TRY(idle(t));
    CHECK(t->status.level >= (step > 2 ? 3 : step) && t->status.level <= 3);
    switch (step) {
    case 1: return 0;
    case 2:
        for (t->stage = 1; t->stage <= 2; ++t->stage) {
            TRY(control(t, TVK_OP_CYCLE));
            TRY(idle(t));
        }
        t->stage = 2;
        return 0;
    case 3: return buffer_test(t);
    case 4: return copy_or_fence(t, 0, NULL);
    case 5: return copy_or_fence(t, 1, NULL);
    case 6: return triangle(t);
    case 7:
        tvk_platform_close(t->dev);
        t->dev = 0;
        t->stage = 1;
#ifndef TVK_FAKE_IOKIT
        if (!kill_client) TRY(raw_mac_kill());
        else
#endif
        TRY(raw_victim(kill_client));
        t->stage = 2;
        TRY(connect_gpu(t));
        TRY(idle(t));
        return copy_or_fence(t, 1, NULL);
    case 8: case 9: case 10: case 11: case 12: {
        uint64_t va = 0;
        struct tvk_channel ch = {0};
        t->stage = 1;
        TRY(system_copy(t,step,1,&va,&ch));
        if (step == 12) {
            t->stage = 2;
            TRY(system_copy(t,step,2,&va,&ch));
        }
        return 0;
    }
    default: return -EINVAL;
    }
}

static int report(struct test *t, unsigned step, int rc, FILE *f)
{
    struct gpu_status *s = &t->status;
    fprintf(f, "{\"test\":%u,\"pass\":%s,\"rc\":%d,\"line\":%u,\"stage\":%u,"
            "\"checked\":%u,\"expected\":%u,\"got\":%u,\"level\":%u,\"boot0\":%u,"
            "\"up\":%u,\"lost\":%u,\"reason\":%u,\"active\":%u,\"bound\":%u,\"put\":%u,"
            "\"submitted\":%llu,\"completed\":%llu,\"registers\":[",
            step, rc ? "false" : "true", rc, t->line, t->stage, t->checked, t->expected,
            t->got, s->level, s->boot0, s->up, s->lost, s->reason, s->active, s->bound, s->put,
            (unsigned long long)s->submitted, (unsigned long long)s->completed);
    for (unsigned i = 0; i < 32; ++i)
        fprintf(f, "%s[%u,%u]", i ? "," : "", s->reg[i], s->value[i]);
    fprintf(f, "]}\n");
    int err = ferror(f);
    return fclose(f) || err ? -EIO : rc;
}

int raw_system(const char *dir, int required)
{
    struct test t = {0};
    uint64_t bytes = 0;
    int rc = connect_gpu(&t);
    if (rc) return rc;
    rc = tvk_platform_getparam(t.dev,TVK_PARAM_SYSTEM_SIZE,&bytes);
    tvk_platform_close(t.dev);
    if (!rc && bytes) return raw_run(8,12,dir,NULL);
    /* Old TVK1 dispatch rejects unknown operations. */
    if (required) return rc ? rc : -ENODEV;
    return rc == -EINVAL || rc == -ENOTSUP ? 0 : rc;
}

int raw_run(unsigned first, unsigned last, const char *output_dir, raw_kill_fn kill_client)
{
    if (!first || first > last || last > 12 || !output_dir) return -EINVAL;
    for (unsigned i = first; i <= last; ++i) {
        struct test test = { .dir = output_dir };
        char name[16];
        snprintf(name, sizeof(name), "raw-%u.json", i);
        FILE *f = output(&test, name);
        if (!f) return -EIO;
        int rc = execute(&test, i, kill_client);
        if (test.dev) {
            int final = control(&test, TVK_OP_STATUS);
            if (!rc) rc = final ? final : test.status.lost ? -EIO : 0;
            tvk_platform_close(test.dev);
        }
        /* IOServiceClose has no core status output. A fresh connection must
         * observe the final eviction and power-down, even on the last step. */
        if (!rc && i >= 3) {
            test.dev = 0;
            rc = connect_gpu(&test);
            if (!rc) {
                rc = idle(&test);
                tvk_platform_close(test.dev);
            }
        }
        rc = report(&test, i, rc, f);
        if (rc) return rc;
    }
    return 0;
}

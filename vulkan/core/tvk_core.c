// See tvk_core.h. Every path fails closed: a request is fully checked before anything changes, and
// memory is released only when no handle, CPU mapping, unfinished work or unstopped channel remains.
//
// No libc: loops instead of memset, so the file links in a kext and in the offline tests alike.
#include "tvk_core.h"

enum { kClientFree, kClientLive, kClientDead };
enum { kChannelFree, kChannelLive, kChannelDying };
enum { kUnmapped, kMapAllowed, kMapTaken };

static void clear(void *p, size_t n) {
    unsigned char *b = p;
    while (n--) *b++ = 0;
}

// Ids and handles are generation above (index + 1), so zero is never valid.
static uint32_t pack(uint32_t generation, uint32_t index, uint32_t shift) {
    return (generation << shift) | (index + 1);
}
enum { kClientShift = 16, kHandleShift = 12 };
#define HANDLE_GENERATION_MAX (0xffffffffu >> kHandleShift)

static struct tvk_client *live_client(struct tvk_core *core, uint32_t id) {
    uint32_t index = (id & 0xffff) - 1; // zero wraps to a huge index
    if (index >= core->client_count) return 0;
    struct tvk_client *c = &core->clients[index];
    return c->state == kClientLive && c->generation == id >> kClientShift ? c : 0;
}

static uint32_t client_index(const struct tvk_core *core, const struct tvk_client *c) {
    return (uint32_t)(c - core->clients);
}

static struct tvk_object *find_buffer(struct tvk_core *core, struct tvk_client *c, uint32_t handle) {
    uint32_t slot = (handle & ((1u << kHandleShift) - 1)) - 1;
    if (slot >= TVK_CLIENT_BUFFERS) return 0;
    struct tvk_handle_slot *h = &c->handles[slot];
    if (!h->object || h->generation != handle >> kHandleShift) return 0;
    return &core->objects[h->object - 1];
}

static struct tvk_channel *find_channel(struct tvk_client *c, uint32_t handle) {
    uint32_t slot = (handle & ((1u << kHandleShift) - 1)) - 1;
    if (slot >= TVK_CLIENT_CHANNELS) return 0;
    struct tvk_channel *ch = &c->channels[slot];
    return ch->state == kChannelLive && ch->generation == handle >> kHandleShift ? ch : 0;
}

// Frees whatever is now safe to free, then the client slot if a dead client owns nothing.
static void reap(struct tvk_core *core, struct tvk_client *c) {
    uint32_t owner = client_index(core, c);
    int dying = 0, channels = 0, remaining = 0;
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++) {
        if (c->channels[i].state == kChannelDying) dying = 1;
        if (c->channels[i].state != kChannelFree) channels = 1;
    }
    for (uint32_t i = 0; i < core->object_count; i++) {
        struct tvk_object *o = &core->objects[i];
        if (!o->used || o->client != owner) continue;
        int busy = o->open || o->map_state != kUnmapped || dying;
        for (uint32_t j = 0; !busy && j < TVK_CLIENT_CHANNELS; j++)
            busy = o->release_after[j] > c->channels[j].completed;
        if (busy) {
            remaining = 1;
            continue;
        }
        core->ops->release(core->ctx, o->cookie);
        if (o->flags & TVK_BUF_SYSTEM) c->system_used -= o->size;
        else if (o->domain == TVK_DOMAIN_VRAM) c->vram_used -= o->size;
        else c->gart_used -= o->size;
        uint32_t generation = o->generation;
        clear(o, sizeof(*o));
        o->generation = generation;
    }
    if (c->state == kClientDead && !channels && !remaining) c->state = kClientFree;
}

static void close_buffer(struct tvk_core *core, struct tvk_client *c, struct tvk_object *o, uint32_t slot) {
    (void)core;
    c->handles[slot].object = 0;
    c->open_buffers--;
    o->open = 0;
    // Command streams can address any buffer of this client, listed or not, so wait for all of it.
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++) o->release_after[i] = c->channels[i].submitted;
    if (o->map_state == kMapAllowed) o->map_state = kUnmapped; // never taken, so nothing to tear down
}

static void stop_channel(struct tvk_core *core, struct tvk_channel *ch) {
    ch->state = kChannelDying;
    if (core->ops->channel_stop(core->ctx, ch->cookie) == 1) {
        ch->completed = ch->submitted;
        ch->state = kChannelFree;
    }
}

int tvk_core_init(struct tvk_core *core, const struct tvk_config *config, const struct tvk_ops *ops,
                  void *ctx, struct tvk_client *clients, uint32_t client_count,
                  struct tvk_object *objects, uint32_t object_count) {
    if (!core || !config || !ops || !clients || !objects) return TVK_E_INVALID;
    if (!ops->alloc || !ops->release || !ops->channel_create || !ops->channel_stop || !ops->submit)
        return TVK_E_INVALID;
    if (!client_count || client_count > 0xffff || !object_count || object_count > 0xffff) return TVK_E_INVALID;
    if (!config->max_buffers || config->max_buffers > TVK_CLIENT_BUFFERS ||
        !config->max_channels || config->max_channels > TVK_CLIENT_CHANNELS ||
        !config->max_pending || !config->max_generation || config->max_generation > HANDLE_GENERATION_MAX ||
        !config->max_buffer_size || config->max_buffer_size > (1ull << 32))
        return TVK_E_INVALID;
    clear(core, sizeof(*core));
    clear(clients, sizeof(*clients) * client_count);
    clear(objects, sizeof(*objects) * object_count);
    core->config = *config;
    core->ops = ops;
    core->ctx = ctx;
    core->clients = clients;
    core->client_count = client_count;
    core->objects = objects;
    core->object_count = object_count;
    return TVK_OK;
}

int tvk_client_open(struct tvk_core *core, uint32_t *client) {
    *client = 0;
    for (uint32_t i = 0; i < core->client_count; i++) {
        struct tvk_client *c = &core->clients[i];
        if (c->state != kClientFree || c->generation >= 0xffff) continue;
        c->generation++;
        c->state = kClientLive;
        *client = pack(c->generation, i, kClientShift);
        return TVK_OK;
    }
    return TVK_E_QUOTA;
}

int tvk_client_death(struct tvk_core *core, uint32_t client) {
    struct tvk_client *c = live_client(core, client);
    if (!c) return TVK_E_NOENT;
    c->state = kClientDead;
    for (uint32_t slot = 0; slot < TVK_CLIENT_BUFFERS; slot++) {
        if (!c->handles[slot].object) continue;
        struct tvk_object *o = &core->objects[c->handles[slot].object - 1];
        o->map_state = kUnmapped; // guarantee 5
        close_buffer(core, c, o, slot);
    }
    uint32_t owner = client_index(core, c);
    for (uint32_t i = 0; i < core->object_count; i++) // already closed but still mapped
        if (core->objects[i].used && core->objects[i].client == owner) core->objects[i].map_state = kUnmapped;
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++)
        if (c->channels[i].state == kChannelLive) stop_channel(core, &c->channels[i]);
    reap(core, c);
    return TVK_OK;
}

static int get_info(struct tvk_core *core, struct tvk_info_reply *r) {
    const struct tvk_config *k = &core->config;
    r->abi_version = TVK_ABI_VERSION;
    r->chipset = k->chipset;
    r->graph_units = k->graph_units;
    r->pushbuf_domains = k->pushbuf_domains;
    r->vram_size = k->vram_size;
    r->gart_size = k->gart_size;
    r->bar_size = k->bar_size;
    r->max_buffer_size = k->max_buffer_size;
    r->max_buffers = k->max_buffers;
    r->max_channels = k->max_channels;
    r->max_submit_buffers = TVK_MAX_SUBMIT_BUFFERS;
    r->max_pushes = TVK_MAX_PUSHES;
    return TVK_OK;
}

// The linear kind, and tesla-vulkan's tvk_tiled_kinds (tvk_format.c).
static int known_kind(uint32_t kind) {
    static const uint8_t kinds[] = { 0, 0x70, 0x74, 0x6c, 0x18, 0x40, 0x78, 0x7c, 0x6e, 0x1a, 0x42 };
    for (size_t i = 0; i < sizeof(kinds); i++)
        if (kind == kinds[i]) return 1;
    return 0;
}

static void describe(const struct tvk_object *o, uint32_t handle, struct tvk_buffer_reply *r) {
    r->handle = handle;
    r->domain = o->domain;
    r->size = o->size;
    r->gpu_va = o->gpu_va;
    r->kind = o->kind;
    r->flags = o->flags;
}

// A free handle slot and object for one more buffer.
static int room(const struct tvk_core *core, const struct tvk_client *c, uint32_t *slot, uint32_t *index) {
    const struct tvk_config *k = &core->config;
    uint32_t s = 0, i = 0;
    while (s < TVK_CLIENT_BUFFERS && (c->handles[s].object || c->handles[s].generation >= k->max_generation)) s++;
    while (i < core->object_count && core->objects[i].used) i++;
    *slot = s;
    *index = i;
    return s != TVK_CLIENT_BUFFERS && i != core->object_count;
}

// Check what the back end answered and only then hand out a handle.
static int publish(struct tvk_core *core, struct tvk_client *c, uint32_t slot, uint32_t index, uint64_t size,
                   uint32_t align, uint32_t domain, uint32_t kind, uint32_t flags, uint64_t cookie,
                   uint64_t va, struct tvk_buffer_reply *r) {
    if (!va || (va & (align - 1)) || va >= (1ull << 40) || size > (1ull << 40) - va) { // 40-bit GPU addresses
        core->ops->release(core->ctx, cookie);
        return TVK_E_DEVICE;
    }
    struct tvk_object *o = &core->objects[index];
    o->used = o->open = 1;
    o->generation++;
    o->client = client_index(core, c);
    o->size = size;
    o->gpu_va = va;
    o->cookie = cookie;
    o->domain = domain;
    o->kind = kind;
    o->flags = flags;
    c->handles[slot].generation++;
    c->handles[slot].object = index + 1;
    c->open_buffers++;
    if (flags & TVK_BUF_SYSTEM) c->system_used += size;
    else if (domain == TVK_DOMAIN_VRAM) c->vram_used += size;
    else c->gart_used += size;
    describe(o, pack(c->handles[slot].generation, slot, kHandleShift), r);
    return TVK_OK;
}

// The address is only ever read as a place in the calling program; the back end wires what is there.
static int buffer_import(struct tvk_core *core, struct tvk_client *c, uint32_t client,
                         const struct tvk_import_req *q, struct tvk_buffer_reply *r) {
    if (!core->ops->import || !core->system_limit) return TVK_E_PERM;
    const uint64_t page = TVK_PAGE_SIZE - 1, top = 1ull << 47; // user space ends below this
    if (!q->address || !q->size || (q->address & page) || (q->size & page) ||
        q->address >= top || q->size > top - q->address) return TVK_E_INVALID;
    if (q->size > TVK_IMPORT_MAX_BYTES || q->size > core->system_limit ||
        c->system_used > core->system_limit - q->size || c->open_buffers >= core->config.max_buffers)
        return TVK_E_QUOTA;
    uint32_t slot, index;
    if (!room(core, c, &slot, &index)) return TVK_E_QUOTA;
    uint64_t cookie = 0, va = 0;
    if (core->ops->import(core->ctx, client, q->address, q->size, &cookie, &va)) return TVK_E_NOMEM;
    return publish(core, c, slot, index, q->size, TVK_PAGE_SIZE, TVK_DOMAIN_GART, 0,
                   TVK_BUF_SYSTEM | TVK_BUF_IMPORT, cookie, va, r);
}

static int buffer_create(struct tvk_core *core, struct tvk_client *c, uint32_t client,
                         const struct tvk_buffer_create_req *q, struct tvk_buffer_reply *r) {
    const struct tvk_config *k = &core->config;
    if (q->reserved || q->tile_mode || (q->flags & ~(uint32_t)(TVK_BUF_GPU_READONLY | TVK_BUF_SYSTEM))) return TVK_E_INVALID;
    if (q->align < TVK_PAGE_SIZE || q->align > TVK_MAX_ALIGN || (q->align & (q->align - 1))) return TVK_E_INVALID;
    if (q->domain != TVK_DOMAIN_VRAM && q->domain != TVK_DOMAIN_GART) return TVK_E_INVALID;
    if (!known_kind(q->kind) || (q->kind && q->domain != TVK_DOMAIN_VRAM)) return TVK_E_INVALID;
    int sys = q->flags & TVK_BUF_SYSTEM;
    if (sys && (q->domain != TVK_DOMAIN_GART || !core->system_limit)) return TVK_E_INVALID;
    uint64_t limit = sys ? core->system_limit : k->max_buffer_size;
    // Compare before rounding so the addition cannot wrap (max_buffer_size is at most 4 GiB).
    if (!q->size || q->size > limit) return TVK_E_INVALID;
    uint64_t size = (q->size + TVK_PAGE_SIZE - 1) & ~(uint64_t)(TVK_PAGE_SIZE - 1);
    if (size > limit) return TVK_E_INVALID;

    int vram = q->domain == TVK_DOMAIN_VRAM;
    uint64_t used = vram ? c->vram_used : c->gart_used, quota = vram ? k->vram_quota : k->gart_quota;
    if (sys) { used = c->system_used; quota = limit; }
    int full = size > quota || used > quota - size;
    int spill = core->spill_images && q->kind && size <= core->system_limit &&
                c->system_used <= core->system_limit - size;
    if (full && !spill) return TVK_E_QUOTA;
    if (c->open_buffers >= k->max_buffers) return TVK_E_QUOTA;

    uint32_t slot, index;
    if (!room(core, c, &slot, &index)) return TVK_E_QUOTA;

    uint64_t cookie = 0, va = 0;
    uint32_t flags = q->flags;
    int rc = full ? TVK_ALLOC_FULL :
        core->ops->alloc(core->ctx, client, size, q->align, q->domain, q->kind, flags, &cookie, &va);
    if (rc == TVK_ALLOC_FULL && spill) {
        flags |= TVK_BUF_SYSTEM;
        rc = core->ops->alloc(core->ctx, client, size, q->align, q->domain, q->kind, flags, &cookie, &va);
    }
    if (rc) return TVK_E_NOMEM;
    return publish(core, c, slot, index, size, q->align, q->domain, q->kind, flags, cookie, va, r);
}

static int buffer_map(struct tvk_core *core, struct tvk_client *c,
                      const struct tvk_map_req *q, struct tvk_map_reply *r) {
    if (!q->access || (q->access & ~(uint32_t)(TVK_ACCESS_READ | TVK_ACCESS_WRITE))) return TVK_E_INVALID;
    struct tvk_object *o = find_buffer(core, c, q->handle);
    if (!o) return TVK_E_NOENT;
    // Tiled storage is not CPU-readable as-is; VRAM is visible only if the BAR covers it.
    // An import is the caller's own memory already.
    if (o->kind || (o->flags & TVK_BUF_IMPORT) ||
        (o->domain == TVK_DOMAIN_VRAM && core->config.bar_size < core->config.vram_size))
        return TVK_E_PERM;
    if (o->map_state == kMapTaken) return TVK_E_BUSY; // an untaken one may be asked for again
    o->map_state = kMapAllowed;
    o->map_access = (uint8_t)q->access;
    r->map_type = q->handle;
    r->access = q->access;
    r->size = o->size;
    return TVK_OK;
}

static int wait_buffer(struct tvk_core *core, struct tvk_client *c, const struct tvk_wait_req *q) {
    if (q->flags & ~(uint32_t)(TVK_WAIT_WRITE | TVK_WAIT_NOWAIT)) return TVK_E_INVALID;
    if (q->timeout_ns > TVK_MAX_WAIT_NS) return TVK_E_INVALID;
    struct tvk_object *o = find_buffer(core, c, q->handle);
    if (!o) return TVK_E_NOENT;
    // To write, the CPU waits for every GPU use; to read, only for GPU writes.
    const uint64_t *fence = (q->flags & TVK_WAIT_WRITE) ? o->last_use : o->last_write;
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++)
        if (fence[i] > c->channels[i].completed) return TVK_E_BUSY;
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++)
        if ((q->flags & TVK_WAIT_WRITE) ? o->failed_use[i] : o->failed_write[i])
            return TVK_E_BATCH;
    return TVK_OK;
}

static int channel_create(struct tvk_core *core, struct tvk_client *c, uint32_t client,
                          const struct tvk_channel_create_req *q, struct tvk_channel_reply *r) {
    if (q->reserved || q->object_count > TVK_MAX_CHANNEL_OBJECTS) return TVK_E_INVALID;
    for (uint32_t i = 0; i < TVK_MAX_CHANNEL_OBJECTS; i++) {
        const struct tvk_engine_object *e = &q->objects[i];
        if (i >= q->object_count) {
            if (e->handle || e->oclass) return TVK_E_INVALID;
            continue;
        }
        if (!e->handle || (e->oclass != TVK_CLASS_M2MF && e->oclass != TVK_CLASS_2D &&
                           e->oclass != TVK_CLASS_COMPUTE && e->oclass != TVK_CLASS_3D))
            return TVK_E_INVALID;
        for (uint32_t j = 0; j < i; j++)
            if (q->objects[j].handle == e->handle) return TVK_E_INVALID;
    }
    uint32_t used = 0, slot = TVK_CLIENT_CHANNELS;
    for (uint32_t i = 0; i < TVK_CLIENT_CHANNELS; i++) {
        if (c->channels[i].state != kChannelFree) used++; // a dying channel still counts
        else if (slot == TVK_CLIENT_CHANNELS && c->channels[i].generation < core->config.max_generation) slot = i;
    }
    if (used >= core->config.max_channels || slot == TVK_CLIENT_CHANNELS) return TVK_E_QUOTA;

    struct tvk_channel *ch = &c->channels[slot];
    uint32_t generation = ch->generation + 1;
    uint64_t ref = ((uint64_t)generation << 32) | (client_index(core, c) << 8) | (slot + 1), cookie = 0;
    if (core->ops->channel_create(core->ctx, client, ref, q->objects, q->object_count, &cookie))
        return TVK_E_DEVICE;
    ch->cookie = cookie;
    ch->generation = generation;
    ch->state = kChannelLive;
    r->channel = pack(generation, slot, kHandleShift);
    r->pushbuf_domains = core->config.pushbuf_domains;
    return TVK_OK;
}

static int submit(struct tvk_core *core, struct tvk_client *c,
                  const struct tvk_submit_req *q, struct tvk_submit_reply *r) {
    if (q->flags || !q->buffer_count || q->buffer_count > TVK_MAX_SUBMIT_BUFFERS ||
        !q->push_count || q->push_count > TVK_MAX_PUSHES)
        return TVK_E_INVALID;
    for (uint32_t i = q->buffer_count; i < TVK_MAX_SUBMIT_BUFFERS; i++)
        if (q->buffers[i].handle || q->buffers[i].access) return TVK_E_INVALID;
    for (uint32_t i = q->push_count; i < TVK_MAX_PUSHES; i++) {
        const struct tvk_push *p = &q->pushes[i];
        if (p->buffer_index || p->reserved || p->offset || p->length) return TVK_E_INVALID;
    }
    struct tvk_channel *ch = find_channel(c, q->channel);
    if (!ch) return TVK_E_NOENT;
    if (ch->submitted - ch->completed >= core->config.max_pending) return TVK_E_QUOTA;

    if (++core->submit_mark == 0) { // wrapped: old marks could now look current
        for (uint32_t i = 0; i < core->object_count; i++) core->objects[i].submit_mark = 0;
        core->submit_mark = 1;
    }
    for (uint32_t i = 0; i < q->buffer_count; i++) {
        const struct tvk_submit_buffer *b = &q->buffers[i];
        if (!b->access || (b->access & ~(uint32_t)(TVK_ACCESS_READ | TVK_ACCESS_WRITE))) return TVK_E_INVALID;
        struct tvk_object *o = find_buffer(core, c, b->handle);
        if (!o) return TVK_E_NOENT;
        if (o->submit_mark == core->submit_mark) return TVK_E_INVALID; // listed twice
        o->submit_mark = core->submit_mark;
        if ((b->access & TVK_ACCESS_WRITE) && (o->flags & TVK_BUF_GPU_READONLY)) return TVK_E_PERM;
        core->resolved_buffers[i].cookie = o->cookie;
        core->resolved_buffers[i].access = b->access;
    }
    for (uint32_t i = 0; i < q->push_count; i++) {
        const struct tvk_push *p = &q->pushes[i];
        if (p->reserved || p->buffer_index >= q->buffer_count) return TVK_E_INVALID;
        if (!p->length || p->length > TVK_MAX_PUSH_BYTES || (p->length & 3) || (p->offset & 3))
            return TVK_E_INVALID;
        const struct tvk_object *o = find_buffer(core, c, q->buffers[p->buffer_index].handle);
        if ((o->flags & TVK_BUF_SYSTEM) || o->kind || p->offset > o->size || p->length > o->size - p->offset) return TVK_E_INVALID;
        if (!(q->buffers[p->buffer_index].access & TVK_ACCESS_READ)) return TVK_E_PERM;
        core->resolved_pushes[i].gpu_va = o->gpu_va + p->offset;
        core->resolved_pushes[i].length = (uint32_t)p->length;
    }

    uint64_t sequence = ch->submitted + 1;
    if (core->ops->submit(core->ctx, ch->cookie, sequence, core->resolved_buffers, q->buffer_count,
                          core->resolved_pushes, q->push_count))
        return TVK_E_DEVICE;
    ch->submitted = sequence;
    uint32_t slot = (uint32_t)(ch - c->channels);
    for (uint32_t i = 0; i < q->buffer_count; i++) {
        struct tvk_object *o = find_buffer(core, c, q->buffers[i].handle);
        o->last_use[slot] = sequence;
        o->failed_use[slot] = 0;
        if (q->buffers[i].access & TVK_ACCESS_WRITE) {
            o->last_write[slot] = sequence;
            o->failed_write[slot] = 0;
        }
    }
    r->sequence = sequence;
    return TVK_OK;
}

static const struct { uint32_t in, out; } kSizes[] = {
    [TVK_OP_GET_INFO] = { sizeof(struct tvk_get_info_req), sizeof(struct tvk_info_reply) },
    [TVK_OP_BUFFER_CREATE] = { sizeof(struct tvk_buffer_create_req), sizeof(struct tvk_buffer_reply) },
    [TVK_OP_BUFFER_INFO] = { sizeof(struct tvk_handle_req), sizeof(struct tvk_buffer_reply) },
    [TVK_OP_BUFFER_CLOSE] = { sizeof(struct tvk_handle_req), 0 },
    [TVK_OP_BUFFER_MAP] = { sizeof(struct tvk_map_req), sizeof(struct tvk_map_reply) },
    [TVK_OP_WAIT] = { sizeof(struct tvk_wait_req), 0 },
    [TVK_OP_CHANNEL_CREATE] = { sizeof(struct tvk_channel_create_req), sizeof(struct tvk_channel_reply) },
    [TVK_OP_CHANNEL_DESTROY] = { sizeof(struct tvk_handle_req), 0 },
    [TVK_OP_SUBMIT] = { sizeof(struct tvk_submit_req), sizeof(struct tvk_submit_reply) },
    [TVK_OP_IMPORT] = { sizeof(struct tvk_import_req), sizeof(struct tvk_buffer_reply) },
};

int tvk_request(struct tvk_core *core, uint32_t client, const void *in, size_t in_size,
                void *out, size_t out_size) {
    if (out) clear(out, out_size); // out_size is the glue's own buffer size, not the program's word
    if (!in || ((uintptr_t)in & 7) || in_size < sizeof(struct tvk_hdr)) return TVK_E_INVALID;
    const struct tvk_hdr *h = in;
    if (h->magic != TVK_MAGIC || h->version != TVK_ABI_VERSION) return TVK_E_VERSION;
    if (h->op < TVK_OP_GET_INFO || (h->op > TVK_OP_SUBMIT && h->op != TVK_OP_IMPORT)) return TVK_E_INVALID;
    if (h->reserved || h->size != in_size || in_size != kSizes[h->op].in || out_size != kSizes[h->op].out)
        return TVK_E_INVALID;
    if (out_size && (!out || ((uintptr_t)out & 7))) return TVK_E_INVALID;
    struct tvk_client *c = live_client(core, client);
    if (!c) return TVK_E_NOENT;

    switch (h->op) {
    case TVK_OP_GET_INFO:
        return get_info(core, out);
    case TVK_OP_BUFFER_CREATE:
        return buffer_create(core, c, client, in, out);
    case TVK_OP_IMPORT:
        return buffer_import(core, c, client, in, out);
    case TVK_OP_BUFFER_INFO: {
        const struct tvk_handle_req *q = in;
        if (q->reserved) return TVK_E_INVALID;
        struct tvk_object *o = find_buffer(core, c, q->handle);
        if (!o) return TVK_E_NOENT;
        describe(o, q->handle, out);
        return TVK_OK;
    }
    case TVK_OP_BUFFER_CLOSE: {
        const struct tvk_handle_req *q = in;
        if (q->reserved) return TVK_E_INVALID;
        struct tvk_object *o = find_buffer(core, c, q->handle);
        if (!o) return TVK_E_NOENT;
        close_buffer(core, c, o, (q->handle & ((1u << kHandleShift) - 1)) - 1);
        reap(core, c);
        return TVK_OK;
    }
    case TVK_OP_BUFFER_MAP:
        return buffer_map(core, c, in, out);
    case TVK_OP_WAIT:
        return wait_buffer(core, c, in);
    case TVK_OP_CHANNEL_CREATE:
        return channel_create(core, c, client, in, out);
    case TVK_OP_CHANNEL_DESTROY: {
        const struct tvk_handle_req *q = in;
        if (q->reserved) return TVK_E_INVALID;
        struct tvk_channel *ch = find_channel(c, q->handle);
        if (!ch) return TVK_E_NOENT;
        stop_channel(core, ch);
        reap(core, c);
        return TVK_OK;
    }
    default:
        return submit(core, c, in, out);
    }
}

// A dead client's channels still report, so look the slot up whatever the client's state.
static struct tvk_channel *channel_by_ref(struct tvk_core *core, uint64_t ref, struct tvk_client **owner) {
    uint32_t slot = (uint32_t)(ref & 0xff) - 1, client = (uint32_t)ref >> 8;
    if (slot >= TVK_CLIENT_CHANNELS || client >= core->client_count) return 0;
    *owner = &core->clients[client];
    struct tvk_channel *ch = &(*owner)->channels[slot];
    return ch->state != kChannelFree && ch->generation == ref >> 32 ? ch : 0;
}

// One outstanding batch. Record errors before reap, separately for readers
// and writers. A second waiter must see the same result until superseded.
int tvk_failed(struct tvk_core *core, uint64_t ref, uint64_t seq) {
    struct tvk_client *c;
    struct tvk_channel *ch = channel_by_ref(core, ref, &c);
    if (!ch || seq != ch->submitted || seq <= ch->completed) return TVK_E_INVALID;
    uint32_t slot = (uint32_t)(ch - c->channels);
    for (uint32_t i = 0; i < core->object_count; ++i) {
        struct tvk_object *o = &core->objects[i];
        if (!o->used || o->client != client_index(core, c)) continue;
        if (o->last_use[slot] == seq) o->failed_use[slot] = 1;
        if (o->last_write[slot] == seq) o->failed_write[slot] = 1;
    }
    return tvk_completed(core, ref, seq);
}

int tvk_completed(struct tvk_core *core, uint64_t ref, uint64_t sequence) {
    struct tvk_client *c;
    struct tvk_channel *ch = channel_by_ref(core, ref, &c);
    if (!ch) return TVK_E_NOENT;
    if (sequence < ch->completed || sequence > ch->submitted) return TVK_E_INVALID;
    ch->completed = sequence;
    reap(core, c);
    return TVK_OK;
}

int tvk_channel_stopped(struct tvk_core *core, uint64_t ref) {
    struct tvk_client *c;
    struct tvk_channel *ch = channel_by_ref(core, ref, &c);
    if (!ch) return TVK_E_NOENT;
    if (ch->state != kChannelDying) return TVK_E_INVALID;
    ch->completed = ch->submitted;
    ch->state = kChannelFree;
    reap(core, c);
    return TVK_OK;
}

int tvk_mapping_take(struct tvk_core *core, uint32_t client, uint32_t map_type, struct tvk_mapping *mapping) {
    clear(mapping, sizeof(*mapping));
    struct tvk_client *c = live_client(core, client);
    if (!c) return TVK_E_NOENT;
    struct tvk_object *o = find_buffer(core, c, map_type);
    if (!o) return TVK_E_NOENT;
    if (o->map_state != kMapAllowed) return o->map_state == kMapTaken ? TVK_E_BUSY : TVK_E_PERM;
    o->map_state = kMapTaken;
    mapping->ref = ((uint64_t)o->generation << 32) | (uint32_t)(o - core->objects + 1);
    mapping->cookie = o->cookie;
    mapping->size = o->size;
    mapping->access = o->map_access;
    return TVK_OK;
}

int tvk_unmapped(struct tvk_core *core, uint64_t mapping_ref) {
    uint32_t index = (uint32_t)mapping_ref - 1;
    if (index >= core->object_count) return TVK_E_NOENT;
    struct tvk_object *o = &core->objects[index];
    if (!o->used || o->generation != mapping_ref >> 32 || o->map_state != kMapTaken) return TVK_E_NOENT;
    o->map_state = kUnmapped;
    reap(core, &core->clients[o->client]);
    return TVK_OK;
}

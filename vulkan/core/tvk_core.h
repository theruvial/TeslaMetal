// Validation and buffer ownership for the kext, free of kernel and OS calls.
//
// Why a separate core: these rules are what stops one program reading another's memory or the GPU
// writing into freed pages, so they must be testable on Windows without the Mac (2026-12-24).
//
// THE CALLER MUST GUARANTEE:
//  1. One sleeping lock held around every function here. Back-end callbacks run under it and must
//     not call back into the core. No call from interrupt context.
//  2. `in` is a kernel-owned copy of the request that user space cannot change, 8-byte aligned,
//     and does not overlap `out`.
//  3. `client` comes from the connection object, never from the request.
//  4. tvk_completed and tvk_channel_stopped are called only when the hardware has proved it.
//  5. tvk_client_death is called only after that client's CPU mappings are torn down.
//  6. Released memory is unmapped from the GPU address space, with TLB flush, before reuse.
//  7. Each client has its own GPU address space. The core cannot see inside command streams.
#ifndef TVK_CORE_H
#define TVK_CORE_H

#include "tvk_abi.h"

#define TVK_CLIENT_BUFFERS 1024u // handle slots per client
#define TVK_CLIENT_CHANNELS 4u

struct tvk_resolved_buffer { uint64_t cookie; uint32_t access; };
struct tvk_resolved_push { uint64_t gpu_va; uint32_t length; };

// Back end. The int results are 0 for success unless said otherwise. All callbacks are required.
struct tvk_ops {
    // Allocate and map into the client's GPU address space. Memory must arrive zeroed.
    int (*alloc)(void *ctx, uint32_t client, uint64_t size, uint32_t align, uint32_t domain,
                 uint32_t kind, uint32_t flags, uint64_t *cookie, uint64_t *gpu_va);
    void (*release)(void *ctx, uint64_t cookie);
    // `ref` is what to hand to tvk_completed and tvk_channel_stopped. It must not report either
    // from inside this call.
    int (*channel_create)(void *ctx, uint32_t client, uint64_t ref, const struct tvk_engine_object *objects,
                          uint32_t count, uint64_t *cookie);
    // Return 1 only if the channel can no longer touch memory. Anything else means "not yet":
    // call tvk_channel_stopped later. Until then nothing of this client's closed memory is freed.
    int (*channel_stop)(void *ctx, uint64_t cookie);
    // Queue the work. On failure the GPU must have been given none of it. The arrays are only
    // valid during the call.
    int (*submit)(void *ctx, uint64_t cookie, uint64_t sequence, const struct tvk_resolved_buffer *buffers,
                  uint32_t buffer_count, const struct tvk_resolved_push *pushes, uint32_t push_count);
    // Optional, may be null: wire the caller's own pages and map them. Released by `release`.
    int (*import)(void *ctx, uint32_t client, uint64_t address, uint64_t size, uint64_t *cookie,
                  uint64_t *gpu_va);
};

struct tvk_config {
    uint32_t chipset, graph_units, pushbuf_domains;
    uint64_t vram_size, gart_size, bar_size;
    uint64_t max_buffer_size;           // per buffer
    uint64_t vram_quota, gart_quota;    // per client, bytes
    uint32_t max_buffers, max_channels; // per client; at most TVK_CLIENT_BUFFERS / _CHANNELS
    uint32_t max_pending;               // unfinished submissions per channel
    uint32_t max_generation;            // a handle slot is retired after this many uses
};

// Everything below is private; it is here so the caller can size the memory.
struct tvk_object {
    uint64_t size, gpu_va, cookie;
    uint64_t last_use[TVK_CLIENT_CHANNELS], last_write[TVK_CLIENT_CHANNELS];
    uint8_t failed_use[TVK_CLIENT_CHANNELS], failed_write[TVK_CLIENT_CHANNELS];
    uint64_t release_after[TVK_CLIENT_CHANNELS]; // fences taken when closed
    uint32_t client;    // index
    uint32_t generation;
    uint32_t domain, kind, flags;
    uint32_t submit_mark; // finds duplicates in one submission
    uint8_t used, open, map_state, map_access;
};
struct tvk_channel {
    uint64_t cookie, submitted, completed; // sequences never restart, so old fences stay true
    uint32_t generation;
    uint8_t state;
};
struct tvk_handle_slot { uint32_t generation, object; }; // object is index + 1, 0 if empty
struct tvk_client {
    uint64_t vram_used, gart_used, system_used;
    uint32_t generation, open_buffers;
    uint8_t state;
    struct tvk_channel channels[TVK_CLIENT_CHANNELS];
    struct tvk_handle_slot handles[TVK_CLIENT_BUFFERS];
};
// Distinguish a full arena from device, activation and invalidation errors.
#define TVK_ALLOC_FULL (-2)
struct tvk_core {
    struct tvk_config config;
    uint64_t system_limit;
    const struct tvk_ops *ops;
    void *ctx;
    struct tvk_client *clients;
    struct tvk_object *objects;
    uint32_t client_count, object_count, submit_mark;
    uint32_t spill_images; // private policy, never set by a request
    // Scratch for one submission, so nothing large lands on the stack.
    struct tvk_resolved_buffer resolved_buffers[TVK_MAX_SUBMIT_BUFFERS];
    struct tvk_resolved_push resolved_pushes[TVK_MAX_PUSHES];
};

// The caller owns core, clients and objects for the life of the core. All three are zeroed here.
// client_count and object_count are at most 0xffff.
int tvk_core_init(struct tvk_core *core, const struct tvk_config *config, const struct tvk_ops *ops,
                  void *ctx, struct tvk_client *clients, uint32_t client_count,
                  struct tvk_object *objects, uint32_t object_count);
int tvk_client_open(struct tvk_core *core, uint32_t *client);
// Closes everything. Memory and the client slot come back once every channel has stopped.
int tvk_client_death(struct tvk_core *core, uint32_t client);

// The only entry for user requests. out_size must be exactly the reply's size (0 for none);
// out may be null only then. On failure the reply is all zero.
int tvk_request(struct tvk_core *core, uint32_t client, const void *in, size_t in_size,
                void *out, size_t out_size);

// From the back end. Every submission up to `sequence` has finished touching memory.
int tvk_failed(struct tvk_core *, uint64_t, uint64_t);
int tvk_completed(struct tvk_core *core, uint64_t ref, uint64_t sequence);
int tvk_channel_stopped(struct tvk_core *core, uint64_t ref);

// For IOUserClient::clientMemoryForType. Succeeds once after a BUFFER_MAP of that handle.
// Until then BUFFER_MAP may be repeated, and the last access wins.
struct tvk_mapping { uint64_t ref, cookie, size; uint32_t access; };
int tvk_mapping_take(struct tvk_core *core, uint32_t client, uint32_t map_type, struct tvk_mapping *mapping);
// The CPU mapping is gone (or could not be made).
int tvk_unmapped(struct tvk_core *core, uint64_t mapping_ref);

#endif

// The requests a user program may send to our kernel extension, and the replies.
//
// Why: the kext must treat every byte from user space as hostile (2026-12-24).
// So each request has one fixed size, explicit padding that must be zero, no pointers, and the same
// layout on every 64-bit compiler. Little-endian x86-64 only. Include from C or C++.
#ifndef TVK_ABI_H
#define TVK_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define TVK_ASSERT(c, m) static_assert(c, m)
#else
#define TVK_ASSERT(c, m) _Static_assert(c, m)
#endif
#define TVK_SIZE(t, n) TVK_ASSERT(sizeof(struct t) == (n), #t " size")
#define TVK_AT(t, f, n) TVK_ASSERT(offsetof(struct t, f) == (n), #t "." #f " offset")

#define TVK_MAGIC 0x314b5654u       // "TVK1" in memory
#define TVK_ABI_VERSION 1u          // exact match only; any layout or meaning change bumps it
#define TVK_PAGE_SIZE 4096u
#define TVK_MAX_ALIGN 0x10000u      // Tesla large page; tesla-vulkan asks for no more
#define TVK_MAX_CHANNEL_OBJECTS 8u  // tvk_channel.objects[8]
#define TVK_MAX_SUBMIT_BUFFERS 1024u // NOUVEAU_GEM_MAX_BUFFERS
#define TVK_MAX_PUSHES 512u         // NOUVEAU_GEM_MAX_PUSH
#define TVK_MAX_PUSH_BYTES 0x7ffffcu // below bit 23, nouveau's NO_PREFETCH flag
#define TVK_MAX_WAIT_NS 10000000000ull

enum tvk_op {
    TVK_OP_GET_INFO = 1, TVK_OP_BUFFER_CREATE, TVK_OP_BUFFER_INFO, TVK_OP_BUFFER_CLOSE,
    TVK_OP_BUFFER_MAP, TVK_OP_WAIT, TVK_OP_CHANNEL_CREATE, TVK_OP_CHANNEL_DESTROY, TVK_OP_SUBMIT,
};

// Results. Returned beside the reply, never inside it.
enum tvk_status {
    TVK_OK = 0,
    TVK_E_INVALID,  // malformed or out-of-range request
    TVK_E_VERSION,  // wrong magic or version
    TVK_E_NOENT,    // no such client, buffer or channel (includes stale and foreign handles)
    TVK_E_PERM,     // the object exists but does not allow this access
    TVK_E_QUOTA,    // a per-client or global limit
    TVK_E_NOMEM,    // the back end could not allocate
    TVK_E_BUSY,     // still in use by the GPU (WAIT), or already mapped
    TVK_E_DEVICE,   // the back end failed or answered nonsense
    TVK_E_REBIND,   // SUBMIT refused before PUT, resend engine setup first
    TVK_E_BATCH,    // WAIT retired this use with an error, channel recovered
};

// Same values as NOUVEAU_GEM_DOMAIN_*, so the port can pass them through.
enum { TVK_DOMAIN_VRAM = 2, TVK_DOMAIN_GART = 4 };
// Optional 1.2 extension, never required for legacy GART buffers.
#define TVK_OP_SYSTEM 12u
struct tvk_system_reply { uint64_t bytes; };
TVK_SIZE(tvk_system_reply, 8);
enum { TVK_BUF_GPU_READONLY = 1, TVK_BUF_SYSTEM = 2,
       TVK_BUF_SCATTER = 4,  // reply only, interior pages cross a DMA gap
       TVK_BUF_IMPORT = 8 }; // reply only, the caller's own pages wired by TVK_OP_IMPORT
// 1.3 extension (2026-12-27): let the chip write memory the caller already has, such as an
// IOSurface. `address` is a virtual address in the calling program, never a physical one.
// Refused unless the machine was started with tvkimport=1. BUFFER_CLOSE releases it.
#define TVK_OP_IMPORT 13u

#define TVK_IMPORT_MAX_BYTES (8u << 20)   // one import: 2048 pages
#define TVK_IMPORT_MAX_BUFFERS 40u        // imports wired at once, over all programs. It was 8: a video has up to 29 pictures (2027-01-01)
#define TVK_IMPORT_MAX_TOTAL (64u << 20)  // pages wired at once: 16384
enum { TVK_ACCESS_READ = 1, TVK_ACCESS_WRITE = 2 }; // submit and map access
enum { TVK_WAIT_WRITE = 1, TVK_WAIT_NOWAIT = 2 };   // wait flags
// Engine classes tesla-vulkan creates on MCP89 (M2MF, 2D, compute, NVAF 3D).
enum { TVK_CLASS_M2MF = 0x5039, TVK_CLASS_2D = 0x502d, TVK_CLASS_COMPUTE = 0x50c0, TVK_CLASS_3D = 0x8697 };
/* The video engines (nouveau's IGT21A_MSVLD, GT212_MSPDEC, GT212_MSPPP). A channel holds these or the others. */
enum { TVK_CLASS_MSVLD = 0x86b1, TVK_CLASS_MSPDEC = 0x85b2, TVK_CLASS_MSPPP = 0x85b3 };

struct tvk_hdr { uint32_t magic; uint16_t version, op; uint32_t size, reserved; };
TVK_SIZE(tvk_hdr, 16); TVK_AT(tvk_hdr, magic, 0); TVK_AT(tvk_hdr, version, 4);
TVK_AT(tvk_hdr, op, 6); TVK_AT(tvk_hdr, size, 8); TVK_AT(tvk_hdr, reserved, 12);

// Optional, no reply. DROP reserves the next generation before any write.
// Only PUBLISH supplies a layout. An imported host buffer means a deferred store.
// Offset is a byte offset in handle, never a VA or physical address.
#define TVK_OP_SHOW 14u
enum { TVK_SHOW_PUBLISH = 1, TVK_SHOW_DROP, TVK_SHOW_READY, TVK_SHOW_QUERY, TVK_SHOW_ABORT };
struct tvk_show_req {
    struct tvk_hdr hdr;
    uint64_t generation, offset;
    uint32_t surface, seed, handle, width, height, pitch, tile_mode, action;
    uint32_t host_handle, stride;
};
TVK_SIZE(tvk_show_req, 72); TVK_AT(tvk_show_req, generation, 16);
TVK_AT(tvk_show_req, surface, 32); TVK_AT(tvk_show_req, host_handle, 64);

struct tvk_get_info_req { struct tvk_hdr hdr; };
TVK_SIZE(tvk_get_info_req, 16); TVK_AT(tvk_get_info_req, hdr, 0);

struct tvk_info_reply {
    uint32_t abi_version, chipset, graph_units, pushbuf_domains;
    uint64_t vram_size, gart_size, bar_size, max_buffer_size;
    uint32_t max_buffers, max_channels, max_submit_buffers, max_pushes;
};
TVK_SIZE(tvk_info_reply, 64);
TVK_AT(tvk_info_reply, abi_version, 0); TVK_AT(tvk_info_reply, chipset, 4);
TVK_AT(tvk_info_reply, graph_units, 8); TVK_AT(tvk_info_reply, pushbuf_domains, 12);
TVK_AT(tvk_info_reply, vram_size, 16); TVK_AT(tvk_info_reply, gart_size, 24);
TVK_AT(tvk_info_reply, bar_size, 32); TVK_AT(tvk_info_reply, max_buffer_size, 40);
TVK_AT(tvk_info_reply, max_buffers, 48); TVK_AT(tvk_info_reply, max_channels, 52);
TVK_AT(tvk_info_reply, max_submit_buffers, 56); TVK_AT(tvk_info_reply, max_pushes, 60);

struct tvk_buffer_create_req {
    struct tvk_hdr hdr;
    uint64_t size;      // bytes, rounded up to a page
    uint32_t align;     // power of two, page to TVK_MAX_ALIGN
    uint32_t domain;    // exactly one TVK_DOMAIN_*
    uint32_t kind;      // Tesla storage type; 0 is linear
    uint32_t tile_mode; // must be 0, as tesla-vulkan sends
    uint32_t flags;     // TVK_BUF_*
    uint32_t reserved;
};
TVK_SIZE(tvk_buffer_create_req, 48);
TVK_AT(tvk_buffer_create_req, size, 16); TVK_AT(tvk_buffer_create_req, align, 24);
TVK_AT(tvk_buffer_create_req, domain, 28); TVK_AT(tvk_buffer_create_req, kind, 32);
TVK_AT(tvk_buffer_create_req, tile_mode, 36); TVK_AT(tvk_buffer_create_req, flags, 40);
TVK_AT(tvk_buffer_create_req, reserved, 44);

// Both page aligned. The reply is a tvk_buffer_reply.
struct tvk_import_req { struct tvk_hdr hdr; uint64_t address, size; };
TVK_SIZE(tvk_import_req, 32); TVK_AT(tvk_import_req, address, 16); TVK_AT(tvk_import_req, size, 24);

// Reply to both BUFFER_CREATE and BUFFER_INFO.
struct tvk_buffer_reply {
    uint32_t handle, domain;
    uint64_t size, gpu_va;
    uint32_t kind, flags;
};
TVK_SIZE(tvk_buffer_reply, 32);
TVK_AT(tvk_buffer_reply, handle, 0); TVK_AT(tvk_buffer_reply, domain, 4);
TVK_AT(tvk_buffer_reply, size, 8); TVK_AT(tvk_buffer_reply, gpu_va, 16);
TVK_AT(tvk_buffer_reply, kind, 24); TVK_AT(tvk_buffer_reply, flags, 28);

// BUFFER_INFO, BUFFER_CLOSE (buffer handle) and CHANNEL_DESTROY (channel handle). CLOSE and DESTROY have no reply.
struct tvk_handle_req { struct tvk_hdr hdr; uint32_t handle, reserved; };
TVK_SIZE(tvk_handle_req, 24); TVK_AT(tvk_handle_req, handle, 16); TVK_AT(tvk_handle_req, reserved, 20);

struct tvk_map_req { struct tvk_hdr hdr; uint32_t handle, access; };
TVK_SIZE(tvk_map_req, 24); TVK_AT(tvk_map_req, handle, 16); TVK_AT(tvk_map_req, access, 20);

// map_type is what the program then passes to IOConnectMapMemory.
struct tvk_map_reply { uint32_t map_type, access; uint64_t size; };
TVK_SIZE(tvk_map_reply, 16); TVK_AT(tvk_map_reply, map_type, 0);
TVK_AT(tvk_map_reply, access, 4); TVK_AT(tvk_map_reply, size, 8);

struct tvk_wait_req { struct tvk_hdr hdr; uint32_t handle, flags; uint64_t timeout_ns; };
TVK_SIZE(tvk_wait_req, 32); TVK_AT(tvk_wait_req, handle, 16);
TVK_AT(tvk_wait_req, flags, 20); TVK_AT(tvk_wait_req, timeout_ns, 24);

struct tvk_engine_object { uint32_t handle, oclass; };
TVK_SIZE(tvk_engine_object, 8); TVK_AT(tvk_engine_object, handle, 0); TVK_AT(tvk_engine_object, oclass, 4);

struct tvk_channel_create_req {
    struct tvk_hdr hdr;
    uint32_t object_count, reserved;
    struct tvk_engine_object objects[TVK_MAX_CHANNEL_OBJECTS]; // unused entries zero
};
TVK_SIZE(tvk_channel_create_req, 88); TVK_AT(tvk_channel_create_req, object_count, 16);
TVK_AT(tvk_channel_create_req, reserved, 20); TVK_AT(tvk_channel_create_req, objects, 24);

struct tvk_channel_reply { uint32_t channel, pushbuf_domains; };
TVK_SIZE(tvk_channel_reply, 8); TVK_AT(tvk_channel_reply, channel, 0); TVK_AT(tvk_channel_reply, pushbuf_domains, 4);

struct tvk_submit_buffer { uint32_t handle, access; };
TVK_SIZE(tvk_submit_buffer, 8); TVK_AT(tvk_submit_buffer, handle, 0); TVK_AT(tvk_submit_buffer, access, 4);

struct tvk_push { uint32_t buffer_index, reserved; uint64_t offset, length; };
TVK_SIZE(tvk_push, 24); TVK_AT(tvk_push, buffer_index, 0); TVK_AT(tvk_push, reserved, 4);
TVK_AT(tvk_push, offset, 8); TVK_AT(tvk_push, length, 16);

// 20512 bytes: never put one on a kernel stack.
struct tvk_submit_req {
    struct tvk_hdr hdr;
    uint32_t channel, buffer_count, push_count, flags; // flags must be 0
    struct tvk_submit_buffer buffers[TVK_MAX_SUBMIT_BUFFERS]; // unused entries zero
    struct tvk_push pushes[TVK_MAX_PUSHES];                   // unused entries zero
};
TVK_SIZE(tvk_submit_req, 20512); TVK_AT(tvk_submit_req, channel, 16);
TVK_AT(tvk_submit_req, buffer_count, 20); TVK_AT(tvk_submit_req, push_count, 24);
TVK_AT(tvk_submit_req, flags, 28); TVK_AT(tvk_submit_req, buffers, 32);
TVK_AT(tvk_submit_req, pushes, 8224);

struct tvk_submit_reply { uint64_t sequence; };
TVK_SIZE(tvk_submit_reply, 8); TVK_AT(tvk_submit_reply, sequence, 0);

#endif

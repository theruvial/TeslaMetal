/*
 * Translate the nouveau-shaped platform interface to TVK1 (2026-12-24).
 * One connection owns one address space. Never interpret its name as an fd.
 * SPDX-License-Identifier: MIT
 */
#include "tvk_iokit.h"

#define HEADER(op, type) { TVK_MAGIC, TVK_ABI_VERSION, TVK_OP_##op, sizeof(struct type), 0 }

static int
request_checked(tvk_dev_t dev, const struct tvk_hdr *hdr, void *reply, size_t size, bool *published)
{
   if (dev <= 0 || dev >= UINT32_MAX)
      return -EBADF;
   uint64_t status = UINT64_MAX;
   int ret = tvk_io_call(dev, hdr, reply, size, &status);
   /* Only a well-formed rejection proves that no PUT happened.
    * Transport errors and backend faults leave publication uncertain. The kext's "busy" is a rejection too: it gives it
    * before it runs the request, while the chip is off for lack of memory (review 2027-01-02). */
   if (published && (ret ? ret != -EBUSY : status == TVK_OK || status == TVK_E_DEVICE || status > TVK_E_REBIND))
      *published = true;
   if (ret)
      return ret;
   switch (status) {
   case TVK_OK: return 0;
   case TVK_E_INVALID: return -EINVAL;
   case TVK_E_VERSION: return -EPROTO;
   case TVK_E_NOENT: return -ENOENT;
   case TVK_E_PERM: return -EACCES;
   case TVK_E_QUOTA: return -ENOSPC;
   case TVK_E_NOMEM: return -ENOMEM;
   /* Only a core WAIT can be retried. A busy transport didn't run the wait. */
   case TVK_E_BUSY: return hdr->op == TVK_OP_WAIT ? -EAGAIN : -EBUSY;
   case TVK_E_REBIND: return hdr->op == TVK_OP_SUBMIT ? TVK_NEEDS_SETUP : -EPROTO;
   case TVK_E_BATCH: return hdr->op == TVK_OP_WAIT ? TVK_BATCH_FAILED : -EPROTO;
   case TVK_E_DEVICE: return -EIO;
   default: return -EPROTO;
   }
}

static int
request(tvk_dev_t dev, const struct tvk_hdr *hdr, void *reply, size_t size)
{
   return request_checked(dev, hdr, reply, size, NULL);
}

int
tvk_platform_show(tvk_dev_t dev, uint32_t action, uint32_t surface,
                  uint32_t seed, uint64_t generation, uint32_t handle,
                  uint64_t offset, uint32_t pitch, uint32_t tile_mode,
                  uint32_t host_handle, uint32_t stride)
{
   struct tvk_show_req q = {
      .hdr = HEADER(SHOW, tvk_show_req), .action = action, .surface = surface,
      .seed = seed, .generation = generation, .handle = handle, .offset = offset,
      .width = handle ? 1280 : 0, .height = handle ? 800 : 0,
      .pitch = pitch, .tile_mode = tile_mode, .host_handle = host_handle, .stride = stride
   };
   return request(dev, &q.hdr, NULL, 0);
}

static int
get_info(tvk_dev_t dev, struct tvk_info_reply *r)
{
   struct tvk_get_info_req q = { .hdr = HEADER(GET_INFO, tvk_get_info_req) };
   int ret = request(dev, &q.hdr, r, sizeof(*r));
   if (ret)
      return ret;
   if (r->abi_version != TVK_ABI_VERSION || r->max_submit_buffers != TVK_MAX_SUBMIT_BUFFERS ||
       r->max_pushes != TVK_MAX_PUSHES)
      return -EPROTO;
   return r->chipset == 0xaf ? 0 : -ENODEV; /* fixed engine classes below */
}

int
tvk_platform_probe(const void *candidate, uint16_t vendor, struct tvk_platform_info *info, tvk_dev_t *dev)
{
   const struct tvk_candidate *c = candidate;
   *dev = -1;
   *info = (struct tvk_platform_info){0};
   if (!c || vendor != 0x10de || c->vendor != vendor)
      return -ENODEV;
   int ret = tvk_io_open(c->service, dev);
   if (ret)
      return ret;
   struct tvk_info_reply r;
   ret = get_info(*dev, &r);
   if (ret) {
      tvk_platform_close(*dev);
      *dev = -1;
      return ret;
   }
   *info = c->info;
   return 0;
}

struct lookup {
   const char *path;
   tvk_dev_t *dev;
};

static int
open_match(const void *candidate, void *ctx)
{
   const struct tvk_candidate *c = candidate;
   struct lookup *lookup = ctx;
   if (strcmp(lookup->path, c->info.path))
      return 0;
   struct tvk_platform_info info;
   int ret = tvk_platform_probe(c, 0x10de, &info, lookup->dev);
   return ret ? ret : 1; /* stop enumeration */
}

int
tvk_platform_open(const char *path, tvk_dev_t *dev)
{
   *dev = -1;
   if (!path)
      return -EINVAL;
   struct lookup lookup = { path, dev };
   int ret = tvk_platform_enumerate(open_match, &lookup);
   return ret == 1 ? 0 : ret ? ret : -ENODEV;
}

int
tvk_platform_getparam(tvk_dev_t dev, uint64_t param, uint64_t *value)
{
   *value = 0;
   if (param == TVK_PARAM_SYSTEM_SIZE) {
      struct tvk_hdr q = HEADER(SYSTEM, tvk_hdr);
      struct tvk_system_reply r = {0};
      int ret = request(dev, &q, &r, sizeof(r));
      if (ret) return ret; /* Optional on kernels before 1.2. */
      if (r.bytes > (256ull << 20) || (r.bytes & (TVK_PAGE_SIZE - 1)))
         return -EPROTO;
      *value = r.bytes;
      return 0;
   }
   struct tvk_info_reply r;
   int ret = get_info(dev, &r);
   if (ret)
      return ret;
   switch (param) {
   case TVK_PARAM_FB_SIZE: *value = r.vram_size; break;
   case TVK_PARAM_AGP_SIZE: *value = r.gart_size; break;
   case TVK_PARAM_CHIPSET_ID: *value = r.chipset; break;
   case TVK_PARAM_GRAPH_UNITS: *value = r.graph_units; break;
   case TVK_PARAM_VRAM_BAR_SIZE: *value = r.bar_size; break;
   default: return -EINVAL;
   }
   return 0;
}

/* unmap has no dev argument. Keep both the connection and the generation-tagged
 * memory type in map_handle. Identical numeric handles on two ports are normal. */
static uint64_t
map_key(tvk_dev_t dev, uint32_t handle)
{
   return ((uint64_t)dev << 32) | handle;
}

static bool
owned(tvk_dev_t dev, const struct tvk_bo *bo)
{
   return bo && bo->handle && bo->map_handle == map_key(dev, bo->handle);
}

static void
describe(tvk_dev_t dev, struct tvk_bo *bo, const struct tvk_buffer_reply *r)
{
   bo->handle = r->handle;
   bo->domain = (r->flags & TVK_BUF_SYSTEM) ? TVK_DOMAIN_SYSTEM : r->domain;
   bo->scattered = (r->flags & TVK_BUF_SCATTER) != 0;
   bo->size = r->size;
   bo->offset = r->gpu_va;
   bo->map_handle = map_key(dev, r->handle);
   bo->tile_flags = r->kind << 8;
}

/* TVK_COUNT=1: once a second, and at a refusal, what this program holds in the kernel. A second program is refused at
 * 256 objects or at its share of memory, and both come back as the same error (Firefox quit that way, 2026-12-31). */
static void
count_bo(const struct tvk_bo *bo, int by, int refused, uint64_t size)
{
   static int on = -1;
   static _Atomic int n[3];
   static _Atomic int64_t bytes[3];
   static _Atomic uint64_t last;
#if defined(TVK_FAKE_IOKIT) || defined(TVK_SYNTAX_ONLY)
   on = 0;
#else
   if (on < 0) {
      const char *v = getenv("TVK_COUNT");
      on = v && !strcmp(v, "1");
   }
#endif
   if (!on)
      return;
   int k = 0;
   if (by) {
      k = bo->domain == TVK_DOMAIN_SYSTEM ? 2 : bo->tile_flags ? 1 : 0;
      n[k] += by;
      bytes[k] += by * (int64_t)bo->size;
   }
   uint64_t now = tvk_io_now();
   if (now - last < 1000000000ull && !refused)
      return;
   static _Atomic int told;
   if (refused && told++ > 20)
      return;
   last = now;
   fprintf(stderr, "TVKcount %s%d size %llu: linear %d %lld KiB, tiled %d %lld KiB, system %d %lld KiB\n",
           refused ? "REFUSED " : "", refused, (unsigned long long)size, n[0], (long long)bytes[0] >> 10,
           n[1], (long long)bytes[1] >> 10, n[2], (long long)bytes[2] >> 10);
}

int
tvk_bo_new(tvk_dev_t dev, uint64_t size, uint32_t align, uint32_t domain,
           uint32_t tile_mode, uint32_t tile_flags, struct tvk_bo *bo)
{
   *bo = (struct tvk_bo){0};
   if (tile_flags & 0xff)
      return -EINVAL;
   struct tvk_buffer_create_req q = {
      .hdr = HEADER(BUFFER_CREATE, tvk_buffer_create_req),
      .size = size, .align = align,
      .domain = domain == TVK_DOMAIN_SYSTEM ? TVK_DOMAIN_GART : domain,
      .flags = domain == TVK_DOMAIN_SYSTEM ? TVK_BUF_SYSTEM : 0,
      .kind = tile_flags >> 8, .tile_mode = tile_mode,
   };
   struct tvk_buffer_reply r;
   int ret = request(dev, &q.hdr, &r, sizeof(r));
   if (!ret)
      describe(dev, bo, &r);
   count_bo(bo, !ret, ret, size);
   return ret;
}

int
tvk_bo_info(tvk_dev_t dev, uint32_t handle, struct tvk_bo *bo)
{
   struct tvk_handle_req q = { .hdr = HEADER(BUFFER_INFO, tvk_handle_req), .handle = handle };
   struct tvk_buffer_reply r;
   int ret = request(dev, &q.hdr, &r, sizeof(r));
   if (!ret)
      describe(dev, bo, &r); /* preserve map */
   return ret;
}

int
tvk_bo_map_placed(tvk_dev_t dev, struct tvk_bo *bo, void *address)
{
   (void)dev;
   (void)bo;
   (void)address;
   return -ENOTSUP;
}

static int
map_access(tvk_dev_t dev, struct tvk_bo *bo, uint32_t access)
{
   if (!owned(dev, bo))
      return -ENOENT;
   if (bo->map)
      return bo->map_read_only == (access == TVK_ACCESS_READ) ? 0 : -EBUSY;
   struct tvk_map_req q = {
      .hdr = HEADER(BUFFER_MAP, tvk_map_req),
      .handle = bo->handle, .access = access,
   };
   struct tvk_map_reply r;
   int ret = request(dev, &q.hdr, &r, sizeof(r));
   if (ret)
      return ret;
   if (r.map_type != bo->handle || r.size != bo->size || r.access != q.access)
      return -EPROTO;

   uint64_t addr, size;
   ret = tvk_io_map(dev, r.map_type, &addr, &size);
   if (ret)
      return ret;
   if (!addr || size != r.size) {
      ret = tvk_io_unmap(dev, r.map_type, addr);
      return ret ? ret : -EPROTO;
   }
   bo->map = (void *)(uintptr_t)addr;
   bo->map_read_only = access == TVK_ACCESS_READ;
   return 0;
}

int
tvk_bo_map(tvk_dev_t dev, struct tvk_bo *bo)
{
   return map_access(dev, bo, TVK_ACCESS_READ | TVK_ACCESS_WRITE);
}

int
tvk_bo_map_read(tvk_dev_t dev, struct tvk_bo *bo)
{
   return map_access(dev, bo, TVK_ACCESS_READ);
}

int
tvk_bo_export(tvk_dev_t dev, struct tvk_bo *bo, int *dmabuf)
{
   (void)dev;
   (void)bo;
   *dmabuf = -1;
   return -ENOTSUP;
}

int
tvk_bo_import(tvk_dev_t dev, int dmabuf, struct tvk_bo *bo)
{
   (void)dev;
   (void)dmabuf;
   *bo = (struct tvk_bo){0};
   return -ENOTSUP;
}

int
tvk_bo_import_memory(tvk_dev_t dev, const void *address, uint64_t size, struct tvk_bo *bo)
{
   *bo = (struct tvk_bo){0};
   struct tvk_import_req q = {
      .hdr = HEADER(IMPORT, tvk_import_req),
      .address = (uintptr_t)address, .size = size,
   };
   struct tvk_buffer_reply r;
   int ret = request(dev, &q.hdr, &r, sizeof(r));
   if (!ret) {
      describe(dev, bo, &r);
      bo->host = address;
   }
   return ret;
}

void
tvk_bo_unmap(struct tvk_bo *bo)
{
   if (!bo->map)
      return;
   int ret = tvk_io_unmap(bo->map_handle >> 32, (uint32_t)bo->map_handle, (uintptr_t)bo->map);
   if (ret)
      fprintf(stderr, "tesla: unmap failed (%d)\n", ret);
   else
      bo->map = NULL;
}

void
tvk_bo_free(tvk_dev_t dev, struct tvk_bo *bo)
{
   if (!bo->handle)
      return;
   if (!owned(dev, bo)) {
      fprintf(stderr, "tesla: buffer belongs to another connection\n");
      return;
   }
   tvk_bo_unmap(bo);
   if (bo->map)
      return; /* leave both handles intact for retry */
   struct tvk_handle_req q = { .hdr = HEADER(BUFFER_CLOSE, tvk_handle_req), .handle = bo->handle };
   int ret = request(dev, &q.hdr, NULL, 0);
   if (ret)
      fprintf(stderr, "tesla: buffer close failed (%d)\n", ret);
   else {
      count_bo(bo, -1, 0, 0);
      *bo = (struct tvk_bo){0};
   }
}

int
tvk_bo_wait(tvk_dev_t dev, struct tvk_bo *bo, bool write, bool no_block)
{
   if (!owned(dev, bo))
      return -ENOENT;
   struct tvk_wait_req q = {
      .hdr = HEADER(WAIT, tvk_wait_req), .handle = bo->handle,
      .flags = (write ? TVK_WAIT_WRITE : 0) | (no_block ? TVK_WAIT_NOWAIT : 0),
      .timeout_ns = no_block ? 0 : TVK_MAX_WAIT_NS,
   };
   uint64_t start = tvk_io_now();
   for (;;) {
      int ret = request(dev, &q.hdr, NULL, 0);
      if (ret != -EAGAIN)
         return ret;
      if (no_block)
         return -EBUSY;
      /* A premature wake must never restart the ten-second budget. */
      uint64_t elapsed = tvk_io_now() - start;
      if (elapsed >= TVK_MAX_WAIT_NS)
         return -ETIMEDOUT;
      q.timeout_ns = TVK_MAX_WAIT_NS - elapsed;
   }
}

/* tvk_channel_init_state submits M2MF before tvk_device_init_engines.
 * Create the complete MCP89 set up front using tvk_private.h's names. */
static const struct tvk_engine_object engines[] = {
   { 0xbeef5039, TVK_CLASS_M2MF }, { 0xbeef5097, TVK_CLASS_3D },
   { 0xbeef50c0, TVK_CLASS_COMPUTE }, { 0xbeef502d, TVK_CLASS_2D },
};
#define ENGINE_COUNT (sizeof(engines) / sizeof(engines[0]))
_Static_assert(ENGINE_COUNT <= TVK_MAX_CHANNEL_OBJECTS, "engine count");

int
tvk_channel_new(tvk_dev_t dev, struct tvk_channel *chan)
{
   *chan = (struct tvk_channel){0};
   struct tvk_channel_create_req q = {
      .hdr = HEADER(CHANNEL_CREATE, tvk_channel_create_req), .object_count = ENGINE_COUNT,
   };
   memcpy(q.objects, engines, sizeof(engines));
   struct tvk_channel_reply r;
   int ret = request(dev, &q.hdr, &r, sizeof(r));
   if (ret)
      return ret;
   chan->fd = dev;
   chan->id = r.channel;
   if (!r.channel || !r.pushbuf_domains || (r.pushbuf_domains & ~(TVK_DOMAIN_VRAM | TVK_DOMAIN_GART))) {
      tvk_channel_free(chan);
      return -EPROTO;
   }
   chan->pushbuf_domains = r.pushbuf_domains;
   chan->notifier_offset = UINT32_MAX; /* no notifier in TVK1 */
   return 0;
}

int
tvk_channel_object_new(struct tvk_channel *chan, uint32_t handle, uint32_t oclass)
{
   if (!chan->id)
      return -ENOENT;
   for (uint32_t i = 0; i < ENGINE_COUNT; i++) {
      if (engines[i].handle != handle || engines[i].oclass != oclass)
         continue;
      for (uint32_t j = 0; j < chan->object_count; j++)
         if (chan->objects[j] == handle)
            return -EEXIST;
      chan->objects[chan->object_count++] = handle;
      return 0;
   }
   return -ENOTSUP;
}

void
tvk_channel_free(struct tvk_channel *chan)
{
   if (!chan->id)
      return;
   struct tvk_handle_req q = { .hdr = HEADER(CHANNEL_DESTROY, tvk_handle_req), .handle = chan->id };
   int ret = request(chan->fd, &q.hdr, NULL, 0);
   if (ret)
      fprintf(stderr, "tesla: channel destroy failed (%d)\n", ret);
   else
      *chan = (struct tvk_channel){0};
}

static int
add_bo(struct tvk_submit_req *q, tvk_dev_t dev, const struct tvk_bo *bo, uint32_t access)
{
   if (!owned(dev, bo))
      return -ENOENT;
   uint32_t i = 0;
   while (i < q->buffer_count && q->buffers[i].handle != bo->handle)
      i++;
   if (i == TVK_MAX_SUBMIT_BUFFERS)
      return -E2BIG;
   if (i == q->buffer_count) {
      q->buffers[i].handle = bo->handle;
      q->buffer_count++;
   }
   q->buffers[i].access |= access;
   return (int)i;
}

int
tvk_channel_submit(struct tvk_channel *chan, const struct tvk_push_entry *push, uint32_t push_count,
                   const struct tvk_submit_bo *bos, uint32_t bo_count)
{
   return tvk_channel_submit_checked(chan, push, push_count, bos, bo_count, NULL);
}

int
tvk_channel_submit_checked(struct tvk_channel *chan, const struct tvk_push_entry *push, uint32_t push_count,
                   const struct tvk_submit_bo *bos, uint32_t bo_count, bool *published)
{
   if (!chan->id)
      return -ENOENT;
   if (push_count > TVK_MAX_PUSHES)
      return -E2BIG;
   if (!push_count || !push || (bo_count && !bos))
      return -EINVAL;
   struct tvk_submit_req *q = calloc(1, sizeof(*q));
   if (!q)
      return -ENOMEM;
   q->hdr = (struct tvk_hdr)HEADER(SUBMIT, tvk_submit_req);
   q->channel = chan->id;
   q->push_count = push_count;
   int ret;
   for (uint32_t i = 0; i < push_count; i++) {
      ret = add_bo(q, chan->fd, push[i].bo, TVK_ACCESS_READ);
      if (ret < 0)
         goto out;
      q->pushes[i] = (struct tvk_push) {
         .buffer_index = (uint32_t)ret, .offset = push[i].offset, .length = push[i].bytes,
      };
   }
   for (uint32_t i = 0; i < bo_count; i++) {
      ret = add_bo(q, chan->fd, bos[i].bo, bos[i].write ? TVK_ACCESS_WRITE : TVK_ACCESS_READ);
      if (ret < 0)
         goto out;
   }
   struct tvk_submit_reply r;
   ret = request_checked(chan->fd, &q->hdr, &r, sizeof(r), published);
   if (!ret && !r.sequence)
      ret = -EPROTO;
out:
   free(q);
   return ret;
}

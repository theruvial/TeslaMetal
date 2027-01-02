/*
 * Run the user's transport against an in-process IOUserClient and tvk_core.
 * Each scenario starts in a fresh process. Only the fake clock advances.
 */
#include "tvk_iokit.h"
#include "fake_sdk.h"
/* The platform and kernel use this tag for different private layouts. */
#define tvk_channel kernel_channel
#include "tvk_core.h"
#undef tvk_channel
#include <assert.h>
#undef calloc

#define PATH_A "tvk:0000000100000001"
#define TEST(name) static void name(void)
#define OK(expr) assert((expr) == 0)

static struct tvk_core core;
static struct tvk_client clients[2];
static struct tvk_object objects[1030];
static struct tvk_config config = {
   .chipset = 0xaf, .graph_units = 0x3000003, .pushbuf_domains = TVK_DOMAIN_GART | TVK_DOMAIN_VRAM,
   .vram_size = 1 << 26, .gart_size = 1 << 27, .bar_size = 1 << 25,
   .max_buffer_size = 1 << 24, .vram_quota = 1 << 24, .gart_quota = 1 << 24,
   .max_buffers = 1024, .max_channels = 1, .max_pending = 2, .max_generation = 100,
};
struct page {
   void *bytes;
   uint64_t va, mapping;
   uint32_t owner, type;
};
static struct page pages[1031];
static unsigned live, ports, references, submitted, calls, waits, maps;
static bool fail_alloc, fail_channel, fail_submit, delayed_stop, complete_on_wait;
static uint64_t last_ref, last_sequence, now, wake, remaining;
static uint32_t last_flags, access[2];
static int match_error, property_error, open_error, call_error, map_error, unmap_error, close_error;
static int malformed, forced_status;
static bool fail_scratch;
static uint64_t system_bytes;

void *
tvk_test_calloc(size_t count, size_t size)
{
   assert(count == 1 && size == sizeof(struct tvk_submit_req));
   return fail_scratch ? NULL : calloc(count, size);
}

static uint8_t pci[] = { 0xde, 0x10, 0x89, 0x08, 2, 1, 5, 3, 1 };

static int
allocate(void *ctx, uint32_t owner, uint64_t size, uint32_t align, uint32_t domain,
         uint32_t kind, uint32_t flags, uint64_t *cookie, uint64_t *va)
{
   assert(ctx == &core && !flags && (!kind || domain == TVK_DOMAIN_VRAM));
   if (fail_alloc)
      return 1;
   uint32_t i = 1;
   while (pages[i].bytes)
      i++;
   *cookie = i;
   *va = (uint64_t)i << 24;
   assert(!(*va % align));
   pages[i] = (struct page){ .bytes = calloc(1, size), .owner = owner, .va = *va };
   assert(pages[i].bytes);
   live++;
   return 0;
}

static void
release(void *ctx, uint64_t cookie)
{
   struct page *p = &pages[cookie];
   assert(ctx == &core && p->bytes && !p->mapping);
   free(p->bytes);
   *p = (struct page){0};
   live--;
}

static int
create(void *ctx, uint32_t owner, uint64_t ref, const struct tvk_engine_object *engines,
       uint32_t count, uint64_t *cookie)
{
   assert(ctx == &core && count == 4);
   assert(engines[0].handle == 0xbeef5039 && engines[0].oclass == TVK_CLASS_M2MF);
   assert(engines[1].handle == 0xbeef5097 && engines[1].oclass == TVK_CLASS_3D);
   assert(engines[2].handle == 0xbeef50c0 && engines[2].oclass == TVK_CLASS_COMPUTE);
   assert(engines[3].handle == 0xbeef502d && engines[3].oclass == TVK_CLASS_2D);
   *cookie = owner;
   last_ref = ref;
   return fail_channel;
}

static int
stop(void *ctx, uint64_t cookie)
{
   assert(ctx == &core && cookie);
   return !delayed_stop;
}

static int
submit(void *ctx, uint64_t owner, uint64_t seq, const struct tvk_resolved_buffer *buffers,
       uint32_t nb, const struct tvk_resolved_push *pushes, uint32_t np)
{
   assert(ctx == &core && nb && np);
   for (uint32_t i = 0; i < nb; i++) {
      assert(pages[buffers[i].cookie].owner == owner);
      if (i < 2)
         access[i] = buffers[i].access;
   }
   assert(pushes[0].gpu_va == pages[buffers[0].cookie].va + 4);
   assert(pushes[0].length == 4 || pushes[0].length == TVK_MAX_PUSH_BYTES);
   if (np == 512)
      assert(nb == 1024 && pushes[511].gpu_va == pages[buffers[511].cookie].va + 4);
   if (fail_submit)
      return 1;
   last_sequence = seq;
   submitted++;
   return 0;
}

static const struct tvk_ops ops = { allocate, release, create, stop, submit, 0, 0 };

uint32_t mach_task_self(void) { return 99; }
uint64_t clock_gettime_nsec_np(int clock) { assert(clock == CLOCK_MONOTONIC); return now; }

static unsigned next_service;
CFMutableDictionaryRef IOServiceMatching(const char *name)
{
   assert(!strcmp(name, "TVKGPU"));
   return match_error == -1 ? NULL : &core;
}

int IOServiceGetMatchingServices(uint32_t main, CFMutableDictionaryRef match, io_iterator_t *it)
{
   assert(main == kIOMainPortDefault && match == &core);
   if (match_error)
      return match_error;
   next_service = 1;
   *it = 10;
   references++;
   return 0;
}

io_service_t IOIteratorNext(io_iterator_t it)
{
   assert(it == 10);
   if (next_service > 2)
      return 0;
   references++;
   return next_service++;
}

int IOObjectRelease(uint32_t obj) { assert(obj && references); references--; return 0; }
int IORegistryEntryGetRegistryEntryID(io_service_t service, uint64_t *id)
{
   *id = (1ull << 32) | service;
   return property_error == 1;
}
static int busy_for;
int getpid(void) { return 77; }
CFTypeRef IORegistryEntryCreateCFProperty(io_service_t service, const char *key, void *a, uint32_t options)
{
   assert(service && !a && !options);
   if (!strcmp(key, "TVKBusyFor")) {
      if (!busy_for) return NULL;
      references++;
      return &busy_for;
   }
   assert(!strcmp(key, "TVKPCI"));
   if (property_error == 2)
      return NULL;
   references++;
   return pci;
}
unsigned CFGetTypeID(CFTypeRef obj) { if (obj == &busy_for) return 1; assert(obj == pci); return property_error == 3 ? 2 : 1; }
unsigned CFDataGetTypeID(void) { return 1; }
long CFDataGetLength(CFTypeRef obj) { if (obj == &busy_for) return 4; assert(obj == pci); return property_error == 4 ? 8 : 9; }
const uint8_t *CFDataGetBytePtr(CFTypeRef obj) { return obj; }
void CFRelease(CFTypeRef obj) { assert(obj == pci || obj == &busy_for); references--; }

static unsigned open_calls, open_busy;
static int busy_answer = kIOReturnBusy;
int IOServiceOpen(io_service_t service, uint32_t task, uint32_t type, io_connect_t *port)
{
   assert(service && task == 99 && !type);
   open_calls++;
   if (open_busy) {
      open_busy--;
      return busy_answer;
   }
   if (open_error)
      return open_error;
   if (tvk_client_open(&core, port))
      return kIOReturnBusy;
   ports++;
   return 0;
}

static void
drop(struct page *p)
{
   uint64_t ref = p->mapping;
   p->mapping = 0;
   maps--;
   OK(tvk_unmapped(&core, ref));
}

int IOServiceClose(io_connect_t port)
{
   if (close_error)
      return close_error;
   for (unsigned i = 1; i <= 1030; i++)
      if (pages[i].owner == port && pages[i].mapping)
         drop(&pages[i]);
   OK(tvk_client_death(&core, port));
   ports--;
   return 0;
}

static unsigned expected_access = 3;
/* The shipped transport maps and unmaps with externalMethod selectors 1 and 2 (TVK_SHADOW_SELECTORS here). */
static int
map_buffer(io_connect_t port, uint32_t type, uint64_t *addr, uint64_t *size)
{
   struct tvk_mapping m;
   OK(tvk_mapping_take(&core, port, type, &m));
   assert(m.access == expected_access);
   if (map_error) {
      OK(tvk_unmapped(&core, m.ref));
      return map_error;
   }
   struct page *p = &pages[m.cookie];
   assert(p->owner == port && !p->mapping);
   p->mapping = m.ref;
   p->type = type;
   maps++;
   *addr = (uintptr_t)p->bytes;
   *size = m.size + (malformed == 6);
   return 0;
}

static int
unmap_buffer(io_connect_t port, uint32_t type)
{
   if (unmap_error)
      return unmap_error;
   for (unsigned i = 1; i <= 1030; i++) {
      struct page *p = &pages[i];
      if (p->owner == port && p->type == type && p->mapping) {
         drop(p);
         return 0;
      }
   }
   abort();
}

int IOConnectCallMethod(io_connect_t port, uint32_t selector, const uint64_t *scalars, uint32_t ns,
                        const void *input, size_t n, uint64_t *status, uint32_t *count,
                        void *output, size_t *size)
{
   if (selector == 1 || selector == 2) {
      /* Here the transport's `status` and `count` are the two scalars that come back. */
      assert(ns == 1 && scalars && !input && !n && !output && !size);
      if (selector == 2) {
         assert(!status && !count);
         return unmap_buffer(port, (uint32_t)scalars[0]);
      }
      assert(status && *count == 2);
      return map_buffer(port, (uint32_t)scalars[0], &status[0], &status[1]);
   }
   assert(!selector && !scalars && !ns && *count == 1 && (!!output == !!*size));
   calls++;
   if (call_error)
      return call_error;
   union {
      struct tvk_submit_req submit;
      struct tvk_wait_req wait;
      struct tvk_hdr hdr;
   } copy;
   _Alignas(8) unsigned char reply[64];
   assert(n <= sizeof(copy) && *size <= sizeof(reply));
   memcpy(&copy, input, n);
   if (copy.hdr.op == 12 && system_bytes) {
      assert(n == 16 && *size == 8);
      memcpy(output,&system_bytes,8);
      *status = TVK_OK;
      return 0;
   }
   *status = tvk_request(&core, port, &copy, n, reply, *size);
   if (copy.hdr.op == TVK_OP_WAIT) {
      waits++;
      last_flags = copy.wait.flags;
      remaining = copy.wait.timeout_ns;
      if (*status == TVK_E_BUSY && !(last_flags & TVK_WAIT_NOWAIT)) {
         now += wake && wake < remaining ? wake : remaining;
         if (complete_on_wait) {
            OK(tvk_completed(&core, last_ref, last_sequence));
            *status = tvk_request(&core, port, &copy, n, reply, *size);
         }
      }
   }
   if (forced_status)
      *status = forced_status;
   if (*size)
      memcpy(output, reply, *size);
   if (malformed == 1)
      *count = 0;
   if (malformed == 2)
      (*size)++;
   if (copy.hdr.op == TVK_OP_GET_INFO && malformed == 3)
      ((struct tvk_info_reply *)output)->abi_version++;
   if (copy.hdr.op == TVK_OP_GET_INFO && malformed == 4)
      ((struct tvk_info_reply *)output)->max_pushes--;
   if (copy.hdr.op == TVK_OP_BUFFER_MAP && malformed == 5)
      ((struct tvk_map_reply *)output)->map_type++;
   if (copy.hdr.op == TVK_OP_BUFFER_MAP && malformed == 7)
      ((struct tvk_map_reply *)output)->size++;
   if (copy.hdr.op == TVK_OP_BUFFER_MAP && malformed == 8)
      ((struct tvk_map_reply *)output)->access = TVK_ACCESS_READ;
   if (copy.hdr.op == TVK_OP_GET_INFO && malformed == 9)
      ((struct tvk_info_reply *)output)->max_submit_buffers--;
   if (copy.hdr.op == TVK_OP_SUBMIT && malformed == 10)
      ((struct tvk_submit_reply *)output)->sequence = 0;
   return 0;
}

static tvk_dev_t
open_dev(void)
{
   tvk_dev_t dev;
   OK(tvk_platform_open(PATH_A, &dev));
   return dev;
}

static struct tvk_bo
buffer(tvk_dev_t dev)
{
   struct tvk_bo bo;
   OK(tvk_bo_new(dev, 1, 4096, TVK_DOMAIN_GART, 0, 0, &bo));
   assert(bo.size == 4096 && bo.offset && bo.handle && !bo.map);
   return bo;
}

static int
visit(const void *candidate, void *ctx)
{
   struct tvk_platform_info info;
   tvk_dev_t dev;
   assert(tvk_platform_probe(candidate, 1, &info, &dev) == -ENODEV && dev == -1);
   OK(tvk_platform_probe(candidate, 0x10de, &info, &dev));
   assert(info.pci_device == 0x889 && info.pci_domain == 0x102 && info.pci_bus == 5);
   assert(info.pci_dev == 3 && info.pci_func == 1 && !info.render_major && !info.render_minor);
   tvk_platform_close(dev);
   int *seen = ctx;
   (*seen)++;
   return 0;
}

TEST(test_discovery_reopens_only_the_exact_registry_id)
{
   int seen = 0;
   OK(tvk_platform_enumerate(visit, &seen));
   assert(seen == 2);
   tvk_dev_t dev;
   assert(tvk_platform_enumerate(NULL, NULL) == -EINVAL);
   assert(tvk_platform_open(NULL, &dev) == -EINVAL);
   assert(tvk_platform_open(PATH_A "x", &dev) == -ENODEV && dev == -1);
   pci[0] = 0;
   assert(tvk_platform_open(PATH_A, &dev) == -ENODEV);
   pci[0] = 0xde;
   OK(tvk_platform_open("tvk:0000000100000002", &dev));
   uint64_t value;
   uint64_t expected[] = { config.vram_size, config.gart_size, config.chipset, config.graph_units, config.bar_size };
   unsigned params[] = { 8, 9, 11, 13, 18 };
   for (int i = 0; i < 5; i++) {
      OK(tvk_platform_getparam(dev, params[i], &value));
      assert(value == expected[i]);
   }
   assert(tvk_platform_getparam(dev, 10, &value) == -EINVAL && !value);
   assert(tvk_platform_getparam(-1, 8, &value) == -EBADF);
   close_error = 99;
   tvk_platform_close(dev);
   assert(ports == 1);
   close_error = 0;
   tvk_platform_close(dev);
   tvk_platform_close(-1);
}

TEST(test_failed_probes_release_the_iterator_property_service_and_port)
{
   tvk_dev_t dev;
   match_error = -1;
   assert(tvk_platform_open(PATH_A, &dev) == -ENOMEM);
   match_error = kIOReturnNoDevice;
   assert(tvk_platform_open(PATH_A, &dev) == -ENODEV);
   match_error = 0;
   for (property_error = 1; property_error <= 4; property_error++)
      assert(tvk_platform_open(PATH_A, &dev) == (property_error <= 2 ? -ENODEV : -EPROTO));
   property_error = 0;
   pci[7] = 32;
   assert(tvk_platform_open(PATH_A, &dev) == -EPROTO);
   pci[7] = 3;
   open_error = kIOReturnNotPermitted;
   assert(tvk_platform_open(PATH_A, &dev) == -EACCES);
   open_error = 0;
   for (malformed = 1; malformed <= 4; malformed++)
      assert(tvk_platform_open(PATH_A, &dev) == -EPROTO && dev == -1 && !ports);
   malformed = 9;
   assert(tvk_platform_open(PATH_A, &dev) == -EPROTO && dev == -1 && !ports);
   malformed = 0;
   core.config.chipset = 0xa3;
   assert(tvk_platform_open(PATH_A, &dev) == -ENODEV && dev == -1);
}

TEST(test_a_busy_chip_is_asked_again_but_a_refusal_is_final)
{
   tvk_dev_t dev;
   open_busy = 19;
   OK(tvk_platform_open(PATH_A, &dev));
   assert(open_calls == 20 && ports == 1);
   tvk_platform_close(dev);
   open_calls = 0;
   open_busy = 1000;
   assert(tvk_platform_open(PATH_A, &dev) == -EBUSY && dev == -1 && open_calls == 20 && !ports);
   open_calls = open_busy = 0;
   open_error = kIOReturnNotPrivileged;
   assert(tvk_platform_open(PATH_A, &dev) == -EACCES && open_calls == 1);
}

/* Monterey, 2027-01-01: the program gets "unsupported" for every refusal. */
TEST(test_a_busy_chip_is_asked_again_when_macos_hides_the_reason)
{
   tvk_dev_t dev;
   busy_answer = kIOReturnUnsupported;
   busy_for = 77;
   open_busy = 19;
   OK(tvk_platform_open(PATH_A, &dev));
   assert(open_calls == 20 && ports == 1);
   tvk_platform_close(dev);
   open_busy = 1000;
   for (int other = 0; other < 2; other++) { /* not let in at all: another process, or an older kext */
      busy_for = other ? 78 : 0;
      open_calls = 0;
      assert(tvk_platform_open(PATH_A, &dev) == -ENOTSUP && open_calls == 1);
   }
   open_busy = busy_for = 0;
   busy_answer = kIOReturnBusy;
}

TEST(test_system_query_accepts_only_bounded_pages_and_legacy_stays_usable)
{
   tvk_dev_t d = open_dev();
   uint64_t value = UINT64_MAX;
   assert(tvk_platform_getparam(d,TVK_PARAM_SYSTEM_SIZE,&value) == -EINVAL && !value);
   OK(tvk_platform_getparam(d,TVK_PARAM_FB_SIZE,&value));
   assert(value == config.vram_size);
   system_bytes = 256ull << 20;
   OK(tvk_platform_getparam(d,TVK_PARAM_SYSTEM_SIZE,&value));
   assert(value == system_bytes);
   system_bytes += 4096;
   assert(tvk_platform_getparam(d,TVK_PARAM_SYSTEM_SIZE,&value) == -EPROTO && !value);
   system_bytes = 4095;
   assert(tvk_platform_getparam(d,TVK_PARAM_SYSTEM_SIZE,&value) == -EPROTO && !value);
   tvk_platform_close(d);
}

TEST(test_protocol_and_transport_failures_keep_distinct_errors)
{
   tvk_dev_t dev = open_dev();
   uint64_t v;
   int errors[] = { 0, EINVAL, EPROTO, ENOENT, EACCES, ENOSPC, ENOMEM, EBUSY, EIO, EPROTO };
   for (forced_status = 1; forced_status <= 9; forced_status++)
      assert(tvk_platform_getparam(dev, 8, &v) == -errors[forced_status] && !v);
   forced_status = 0;
   int io[] = { 0, ENOMEM, ENODEV, EACCES, EBUSY, ETIMEDOUT, ENOTSUP, EIO };
   for (call_error = 1; call_error <= 7; call_error++)
      assert(tvk_platform_getparam(dev, 8, &v) == -io[call_error]);
   tvk_platform_close(dev);
}

TEST(test_invalid_allocations_and_unsupported_sharing_never_publish_a_buffer)
{
   tvk_dev_t d = open_dev();
   struct tvk_bo b;
   assert(tvk_bo_new(d, 0, 4096, 4, 0, 0, &b) == -EINVAL);
   assert(tvk_bo_new(d, UINT64_MAX, 4096, 4, 0, 0, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 8193, 4, 0, 0, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 4096, 6, 0, 0, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 4096, 4, 1, 0, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 4096, 2, 0, 1, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 4096, 2, 0, 0xff00, &b) == -EINVAL);
   assert(tvk_bo_new(d, 1, 4096, 4, 0, 0x7000, &b) == -EINVAL);
   fail_alloc = true;
   assert(tvk_bo_new(d, 1, 4096, 4, 0, 0, &b) == -ENOMEM && !b.handle);
   fail_alloc = false;
   OK(tvk_bo_new(d, 4097, 65536, 2, 0, 0x7000, &b));
   assert(b.size == 8192 && b.domain == 2 && b.tile_flags == 0x7000);
   assert(tvk_bo_map(d, &b) == -EACCES);
   tvk_bo_free(d, &b);
   OK(tvk_bo_new(d, 1, 4096, 2, 0, 0, &b));
   assert(tvk_bo_map(d, &b) == -EACCES);
   int fd;
   struct tvk_bo imported;
   assert(tvk_bo_import(d, 7, &imported) == -ENOTSUP && !imported.handle);
   assert(tvk_bo_export(d, &b, &fd) == -ENOTSUP && fd == -1);
   assert(tvk_bo_map_placed(d, &b, &b) == -ENOTSUP && !b.map);
   tvk_platform_close(d);
}

TEST(test_present_read_grant_never_silently_upgrades_to_writable)
{
   tvk_dev_t d = open_dev();
   struct tvk_bo b = buffer(d);
   expected_access = TVK_ACCESS_READ;
   OK(tvk_bo_map_read(d, &b));
   OK(tvk_bo_map_read(d, &b));
   assert(tvk_bo_map(d, &b) == -EBUSY && maps == 1);
   tvk_bo_unmap(&b);
   expected_access = TVK_ACCESS_READ | TVK_ACCESS_WRITE;
   OK(tvk_bo_map(d, &b));
   assert(tvk_bo_map_read(d, &b) == -EBUSY);
   tvk_bo_free(d, &b);
   tvk_platform_close(d);
}

TEST(test_mapping_failures_are_recoverable_and_info_preserves_the_pointer)
{
   tvk_dev_t d = open_dev();
   struct tvk_bo b = buffer(d), other = {0};
   for (malformed = 5; malformed <= 8; malformed++)
      assert(tvk_bo_map(d, &b) == -EPROTO && !maps);
   malformed = 0;
   map_error = kIOReturnNoMemory;
   assert(tvk_bo_map(d, &b) == -ENOMEM && !b.map);
   map_error = 0;
   OK(tvk_bo_map(d, &b));
   OK(tvk_bo_map(d, &b));
   void *ptr = b.map;
   OK(tvk_bo_info(d, b.handle, &b));
   assert(b.map == ptr && maps == 1);
   OK(tvk_bo_info(d, b.handle, &other));
   assert(tvk_bo_map(d, &other) == -EBUSY);
   *(int *)b.map = 42;
   unmap_error = 99;
   tvk_bo_free(d, &b);
   assert(b.map && b.handle && maps);
   unmap_error = 0;
   tvk_bo_unmap(&b);
   OK(tvk_bo_map(d, &b));
   assert(*(int *)b.map == 42);
   call_error = 99;
   tvk_bo_free(d, &b);
   assert(!b.map && b.handle && !maps);
   call_error = 0;
   tvk_bo_free(d, &b);
   tvk_bo_free(d, &b);
   assert(!live);
   tvk_platform_close(d);
}

TEST(test_clients_with_equal_handles_do_not_share_maps_or_buffers)
{
   tvk_dev_t a = open_dev(), b = open_dev(), extra;
   assert(tvk_platform_open(PATH_A, &extra) == -EBUSY);
   struct tvk_bo x = buffer(a), y = buffer(b);
   assert(x.handle == y.handle);
   OK(tvk_bo_map(a, &x));
   OK(tvk_bo_map(b, &y));
   *(int *)x.map = 17;
   assert(!*(int *)y.map);
   assert(tvk_bo_map(a, &y) == -ENOENT);
   assert(tvk_bo_wait(b, &x, false, true) == -ENOENT);
   tvk_bo_free(b, &x);
   assert(maps == 2);
   struct tvk_channel ch;
   OK(tvk_channel_new(a, &ch));
   struct tvk_push_entry push = { &y, 4, 4 };
   assert(tvk_channel_submit(&ch, &push, 1, NULL, 0) == -ENOENT);
   push.bo = &x;
   struct tvk_submit_bo wrong = { &y, true };
   assert(tvk_channel_submit(&ch, &push, 1, &wrong, 1) == -ENOENT);
   tvk_platform_close(a);
   assert(maps == 1 && live == 1);
   tvk_bo_free(b, &y);
   tvk_platform_close(b);
}


TEST(test_engine_names_are_bound_before_the_first_push_and_reuse_invalidates_handles)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch, extra;
   fail_channel = true;
   assert(tvk_channel_new(d, &ch) == -EIO && !ch.id);
   fail_channel = false;
   OK(tvk_channel_new(d, &ch));
   assert(ch.id && ch.pushbuf_domains == 6 && ch.notifier_offset == UINT32_MAX);
   assert(tvk_channel_new(d, &extra) == -ENOSPC);
   OK(tvk_channel_object_new(&ch, 0xbeef5039, TVK_CLASS_M2MF));
   struct tvk_bo b = buffer(d);
   struct tvk_push_entry push = { &b, 4, 4 };
   OK(tvk_channel_submit(&ch, &push, 1, NULL, 0));
   OK(tvk_completed(&core, last_ref, last_sequence));
   OK(tvk_channel_object_new(&ch, 0xbeef5097, TVK_CLASS_3D));
   OK(tvk_channel_object_new(&ch, 0xbeef50c0, TVK_CLASS_COMPUTE));
   OK(tvk_channel_object_new(&ch, 0xbeef502d, TVK_CLASS_2D));
   assert(tvk_channel_object_new(&ch, 0xbeef502d, TVK_CLASS_2D) == -EEXIST);
   assert(tvk_channel_object_new(&ch, TVK_NOTIFIER, TVK_CLASS_2D) == -ENOTSUP);
   assert(tvk_channel_object_new(&ch, 0xbeef5097, TVK_CLASS_2D) == -ENOTSUP);
   struct tvk_channel old = ch;
   call_error = 99;
   tvk_channel_free(&ch);
   assert(ch.id == old.id);
   call_error = 0;
   tvk_channel_free(&ch);
   tvk_channel_free(&ch);
   assert(tvk_channel_object_new(&ch, 1, 2) == -ENOENT);
   assert(tvk_channel_submit(&ch, &push, 1, NULL, 0) == -ENOENT);
   OK(tvk_channel_new(d, &ch));
   assert(ch.id != old.id && tvk_channel_submit(&old, &push, 1, NULL, 0) == -ENOENT);
   struct tvk_bo stale = b;
   tvk_bo_free(d, &b);
   b = buffer(d);
   assert(stale.handle != b.handle && (stale.handle & 4095) == (b.handle & 4095));
   assert(tvk_bo_info(d, stale.handle, &b) == -ENOENT);
   assert(tvk_bo_map(d, &stale) == -ENOENT);
   assert(tvk_bo_wait(d, &stale, true, false) == -ENOENT);
   push.bo = &stale;
   assert(tvk_channel_submit(&ch, &push, 1, NULL, 0) == -ENOENT);
   tvk_platform_close(d);
}

TEST(test_wait_tracks_readers_writers_and_a_single_deadline_across_wakes)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch;
   OK(tvk_channel_new(d, &ch));
   struct tvk_bo b = buffer(d), dest = buffer(d);
   struct tvk_push_entry p = { &b, 4, 4 };
   struct tvk_submit_bo bos[] = { { &dest, false }, { &dest, true }, { &b, false } };
   OK(tvk_channel_submit(&ch, &p, 1, bos, 3));
   assert(access[0] == TVK_ACCESS_READ && access[1] == 3);
   call_error = kIOReturnBusy;
   assert(tvk_bo_wait(d, &b, true, false) == -EBUSY && !waits);
   call_error = 0;
   OK(tvk_bo_wait(d, &b, false, true));
   assert(tvk_bo_wait(d, &b, true, true) == -EBUSY && last_flags == 3 && !remaining);
   assert(tvk_bo_wait(d, &dest, false, true) == -EBUSY && last_flags == 2);
   wake = 3000000000ull;
   assert(tvk_bo_wait(d, &dest, false, false) == -ETIMEDOUT);
   assert(now == TVK_MAX_WAIT_NS && waits == 7 && remaining == 1000000000ull);
   complete_on_wait = true;
   OK(tvk_bo_wait(d, &b, true, false));
   assert(last_flags == TVK_WAIT_WRITE);
   OK(tvk_bo_wait(d, &dest, false, true));
   forced_status = TVK_E_BATCH;
   assert(tvk_bo_wait(d, &b, false, true) == TVK_BATCH_FAILED);
   forced_status = 0;
   tvk_platform_close(d);
}

TEST(test_protocol_errors_do_not_replay_submissions_or_leak_mappings_after_death)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch;
   core.config.pushbuf_domains = 0;
   assert(tvk_channel_new(d, &ch) == -EPROTO && !ch.id);
   core.config.pushbuf_domains = 4;
   OK(tvk_channel_new(d, &ch));
   struct tvk_bo b = buffer(d);
   struct tvk_push_entry p = { &b, 4, 4 };
   malformed = 10;
   bool published = false;
   assert(tvk_channel_submit_checked(&ch, &p, 1, NULL, 0, &published) == -EPROTO);
   assert(published && submitted == 1);
   OK(tvk_completed(&core, last_ref, last_sequence));
   malformed = 6;
   unmap_error = kIOReturnNotPermitted;
   assert(tvk_bo_map(d, &b) == -EACCES && !b.map && maps == 1);
   tvk_bo_free(d, &b);
   assert(live == 1);
   tvk_platform_close(d);
}

TEST(test_bad_pushes_and_device_failure_queue_nothing)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch;
   OK(tvk_channel_new(d, &ch));
   struct tvk_bo b;
   OK(tvk_bo_new(d, 1 << 24, 4096, 4, 0, 0, &b));
   struct tvk_bo extra;
   assert(tvk_bo_new(d, 1, 4096, 4, 0, 0, &extra) == -ENOSPC);
   struct tvk_push_entry p = { &b, 4, 4 };
   assert(tvk_channel_submit(&ch, &p, 0, NULL, 0) == -EINVAL);
   assert(tvk_channel_submit(&ch, NULL, 1, NULL, 0) == -EINVAL);
   assert(tvk_channel_submit(&ch, &p, 1, NULL, 1) == -EINVAL);
   assert(tvk_channel_submit(&ch, &p, 513, NULL, 0) == -E2BIG);
   fail_scratch = true;
   bool published = false;
   assert(tvk_channel_submit_checked(&ch, &p, 1, NULL, 0, &published) == -ENOMEM);
   assert(!published);
   fail_scratch = false;
   struct tvk_push_entry bad[] = {
      { &b, 0, 0 }, { &b, 3, 4 }, { &b, 4, 3 }, { &b, 0, TVK_MAX_PUSH_BYTES + 4 },
      { &b, 1 << 24, 4 }, { &b, UINT32_MAX - 3, 8 },
   };
   for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
      assert(tvk_channel_submit(&ch, &bad[i], 1, NULL, 0) == -EINVAL);
   fail_submit = true;
   assert(tvk_channel_submit(&ch, &p, 1, NULL, 0) == -EIO && !submitted);
   OK(tvk_bo_wait(d, &b, true, true));
   fail_submit = false;
   p.bytes = TVK_MAX_PUSH_BYTES;
   /* The kext answers busy without running the request (a chip left off for lack of memory), so nothing was sent and
    * the program keeps its device (review 2027-01-02). */
   call_error = kIOReturnBusy;
   assert(tvk_channel_submit_checked(&ch, &p, 1, NULL, 0, &published) == -EBUSY);
   assert(!published && !submitted);
   call_error = 0;
   OK(tvk_channel_submit(&ch, &p, 1, NULL, 0));
   assert(last_sequence == 1);
   OK(tvk_channel_submit(&ch, &p, 1, NULL, 0));
   assert(tvk_channel_submit_checked(&ch, &p, 1, NULL, 0, &published) == -ENOSPC);
   assert(!published && submitted == 2);
   OK(tvk_completed(&core, last_ref, 2));
   tvk_platform_close(d);
}

TEST(test_exact_submit_limits_apply_after_merging_push_and_buffer_handles)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch;
   OK(tvk_channel_new(d, &ch));
   struct tvk_bo b[1025];
   struct tvk_push_entry p[512];
   struct tvk_submit_bo bos[1025];
   for (unsigned i = 0; i < 1024; i++) {
      b[i] = buffer(d);
      bos[i] = (struct tvk_submit_bo){ &b[i], false };
      if (i < 512)
         p[i] = (struct tvk_push_entry){ &b[i], 4, 4 };
   }
   assert(tvk_bo_new(d, 1, 4096, 4, 0, 0, &b[1024]) == -ENOSPC);
   bos[1024] = (struct tvk_submit_bo){ &b[0], true };
   OK(tvk_channel_submit(&ch, p, 512, bos, 1025));
   assert(access[0] == 3);
   OK(tvk_completed(&core, last_ref, last_sequence));
   b[1024] = b[1023];
   tvk_bo_free(d, &b[1023]);
   b[1023] = buffer(d);
   bos[1024].bo = &b[1024]; /* stale but distinct, a 1025th name cannot fit */
   unsigned before = calls;
   assert(tvk_channel_submit(&ch, p, 512, bos, 1025) == -E2BIG && calls == before);
   tvk_platform_close(d);
}

TEST(test_death_unmaps_before_stopping_and_retains_even_unlisted_memory)
{
   tvk_dev_t d = open_dev();
   struct tvk_channel ch;
   OK(tvk_channel_new(d, &ch));
   struct tvk_bo b = buffer(d), hidden = buffer(d);
   OK(tvk_bo_map(d, &b));
   struct tvk_push_entry p = { &b, 4, 4 };
   OK(tvk_channel_submit(&ch, &p, 1, NULL, 0));
   tvk_bo_free(d, &hidden);
   assert(live == 2);
   delayed_stop = true;
   tvk_platform_close(d);
   assert(!maps && live == 2);
   tvk_dev_t other = open_dev(), extra;
   assert(tvk_platform_open(PATH_A, &extra) == -EBUSY);
   OK(tvk_completed(&core, last_ref, last_sequence));
   assert(live == 2);
   OK(tvk_channel_stopped(&core, last_ref));
   assert(!live);
   extra = open_dev();
   assert(extra != d);
   tvk_platform_close(extra);
   tvk_platform_close(other);
}

int
main(int argc, char **argv)
{
   assert(argc == 2);
   OK(tvk_core_init(&core, &config, &ops, &core, clients, 2, objects, 1030));
#define RUN(name) if (!strcmp(argv[1], #name)) { name(); goto done; }
#include "scenarios.h"
   return 2;
done:
   assert(!ports && !live && !references && !maps);
   return 0;
}


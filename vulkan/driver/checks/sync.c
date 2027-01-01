/* SPDX-License-Identifier: MIT
 * Fake the clock and backend to observe the exact point a fence is published.
 */
#include <assert.h>
#include <stdio.h>
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "tvk_platform.h"
#include "vk_sync.h"

struct vk_device { bool lost; };
#define vk_device_is_lost_no_report(d) ((d)->lost)
#define vk_device_set_lost(d, ...) ((d)->lost = true, VK_ERROR_DEVICE_LOST)
static uint64_t now;
static uint64_t os_time_get_nano(void) { return now; }
static void (*signal_host)(void);
static void os_time_sleep(uint64_t us)
{
   now += 1000 * us;
   if (signal_host)
      signal_host();
}
#include "../tvk_macos_sync.c"

struct tvk_device {
   struct vk_device vk;
   tvk_dev_t fd;
   struct tvk_channel chan;
   struct tvk_bo ring, big, *running, code, txc;
   uint32_t txc_dirty;
   int code_lock;
   uint32_t ring_used, bda_count;
   int bda_lock;
   int map_lock;
   bool run_global, run_global_write, restoring, published;
};
struct tvk_device_memory { struct tvk_bo bo; };
struct vk_queue { struct { struct vk_device *device; } base; };
struct tvk_cmd_buffer { int vk; uint32_t batch_failed; };
static unsigned restored;
static bool recover, wake;
static VkResult tvk_restore_state(struct tvk_device *dev) {
   assert(!dev->ring_used);
   memset(dev->ring.map, 0, 16384);
   restored++;
   return VK_SUCCESS;
}
struct vk_queue_submit {
   uint32_t wait_count, signal_count, command_buffer_count;
   struct vk_sync_wait *waits;
   struct vk_sync_signal *signals;
   int **command_buffers;
};
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t,f)))
#define vk_queue_set_lost(q, ...) vk_device_set_lost((q)->base.device, "")
#define vk_sync_wait_many tvk_sync_wait_many
#define vk_sync_signal(d,s,v) tvk_sync_signal(d,s,v)
#define tvk_tls_aplicar(d) 0
#define tvk_debug_volcar(d,c) ((void)0)
#define simple_mtx_lock(m) assert(++*(m) == 1)
#define simple_mtx_unlock(m) assert(--*(m) == 0)
#define list_for_each_entry(t,m,l,f) for (t *m = NULL; m; m = NULL)
#define TVK_DEVICE_BO_COUNT 1
#define tvk_device_bos(d,b) ((b)[0] = (struct tvk_submit_bo){&(d)->txc, false})
#define align(x,n) (((x)+(n)-1)&~((n)-1))
#define util_next_power_of_two(x) (x)

static struct tvk_sync fence, timeline;
static void host_signal(void)
{
   assert(now == 1000000);
   timeline.value = 7;
   signal_host = NULL;
}
static unsigned allocated, submitted, waited;
static bool fail_wait, fail_unmap, reject, partial, long_push;
static struct tvk_device *active;
static unsigned expected_handle = 1, expected_bytes = 4, tables;
static int tvk_run_cmd(struct tvk_device *, struct tvk_cmd_buffer *);
int tvk_bo_new(tvk_dev_t fd, uint64_t size, uint32_t alignment, uint32_t domain,
               uint32_t mode, uint32_t flags, struct tvk_bo *bo)
{
   assert(!fd && alignment && domain && !mode && !flags);
   *bo = (struct tvk_bo){.handle = ++allocated, .size = size};
   return 0;
}
int tvk_bo_map(tvk_dev_t fd, struct tvk_bo *bo)
{
   assert(!fd);
   bo->map = calloc(1, bo->size);
   return bo->map ? 0 : -ENOMEM;
}
void tvk_bo_unmap(struct tvk_bo *bo)
{
   if (fail_unmap && bo == &active->code) { fail_unmap = false; return; }
   free(bo->map);
   bo->map = NULL;
}
void tvk_bo_free(tvk_dev_t fd, struct tvk_bo *bo)
{
   assert(!fd && allocated);
   tvk_bo_unmap(bo);
   allocated--;
   bo->handle = 0;
}
int tvk_channel_submit_checked(struct tvk_channel *chan, const struct tvk_push_entry *push,
                       uint32_t count, const struct tvk_submit_bo *bos, uint32_t n, bool *published)
{
   if (long_push) {
      assert(count == 2 && push[0].bytes == 0x7ffffc && push[1].bytes == 4);
      assert(push[1].offset == 0x7ffffc && push[1].bo == push[0].bo);
   } else assert(!chan->fd && count == 1 && push->bytes == expected_bytes);
   for (uint32_t i = 0; i < n; i++) tables += bos[i].bo == &active->txc;
   if (reject) { reject = false; return -ENOSPC; }
   assert(!active->code.map && !active->code_lock);
   if (n && bos[n-1].bo == &active->txc) n--;
   assert(n && bos[n-1].bo->handle == expected_handle && !bos[n-1].write);
   assert(waited == submitted && !fence.value && !timeline.value);
   if (wake && !submitted) assert(*(uint32_t *)active->ring.map == 42);
   if (wake && !restored) return TVK_NEEDS_SETUP;
   *published = true;
   submitted++;
   return 0;
}
int tvk_bo_wait(tvk_dev_t fd, struct tvk_bo *bo, bool write, bool no_block)
{
   assert(!fd && write && !no_block && bo->handle == expected_handle);
   assert(!fence.value && !timeline.value && ++waited == submitted);
   if (recover && waited == 1) return TVK_BATCH_FAILED;
   return fail_wait ? -EIO : 0;
}
#include "../tvk_borrow.h"
#include "../tvk_inside.h"
#include "queue.inc"
static int tvk_run_cmd(struct tvk_device *dev, struct tvk_cmd_buffer *cmd)
{
   uint32_t word = 42;
   if (!cmd->vk) {
      int ret = tvk_device_run(dev, &word, sizeof(word), NULL, 0, NULL, 0);
      if (ret || !partial) return ret;
      reject = true;
      return tvk_device_run(dev, &word, sizeof(word), NULL, 0, NULL, 0);
   }
   /* A GPU-written indirect buffer cannot be copied to the ring. */
   struct tvk_bo bo = {.handle = 7, .size = 4};
   struct tvk_cmd_ib ib = {.bo = &bo, .bytes = 4};
   struct tvk_submit_bo ref = {&bo, true};
   return tvk_device_run(dev, &word, 0, &ib, 1, &ref, 1);
}

int main(int argc, char **argv)
{
   assert(argc == 2);
   struct tvk_device dev = {0};
   active = &dev;
   struct vk_device *d = &dev.vk;
   const struct vk_sync_type *t = &tvk_macos_sync_type;
   timeline.base.flags = VK_SYNC_IS_TIMELINE;
   assert(t->init(d, &fence.base, 0) == VK_SUCCESS);
   assert(t->init(d, &timeline.base, 0) == VK_SUCCESS);
   struct vk_sync_wait waits[] = {{.sync=&fence.base}, {.sync=&timeline.base, .wait_value=7}};
   if (!strcmp(argv[1], "binary")) {
      struct tvk_sync temp = {0};
      assert(t->wait_many(d,1,waits,VK_SYNC_WAIT_PENDING,0) == VK_TIMEOUT);
      assert(t->signal(d,&fence.base,0) == VK_SUCCESS);
      assert(t->wait_many(d,1,waits,VK_SYNC_WAIT_PENDING,0) == VK_SUCCESS);
      assert(t->move(d,&temp.base,&fence.base) == VK_SUCCESS);
      assert(temp.value && !fence.value);
      assert(t->reset(d,&temp.base) == VK_SUCCESS && !temp.value);
   } else if (!strcmp(argv[1], "timeline")) {
      uint64_t value;
      assert(t->signal(d,&timeline.base,UINT64_MAX) == VK_SUCCESS);
      assert(t->signal(d,&timeline.base,7) == VK_SUCCESS);
      assert(t->get_value(d,&timeline.base,&value) == VK_SUCCESS && value == UINT64_MAX);
      assert(t->wait_many(d,2,waits,VK_SYNC_WAIT_ANY,0) == VK_SUCCESS);
      assert(t->wait_many(d,2,waits,VK_SYNC_WAIT_COMPLETE,0) == VK_TIMEOUT);
      d->lost = true;
      assert(t->wait_many(d,2,waits,VK_SYNC_WAIT_ANY,0) == VK_ERROR_DEVICE_LOST);
      assert(t->signal(d,&fence.base,0) == VK_ERROR_DEVICE_LOST && !fence.value);
   } else if (!strcmp(argv[1], "future")) {
      signal_host = host_signal;
      assert(t->wait_many(d,1,waits+1,VK_SYNC_WAIT_PENDING,UINT64_MAX) == VK_SUCCESS);
      assert(!signal_host && timeline.value == 7);
   } else if (!strcmp(argv[1], "bounded")) {
      assert(t->wait_many(d,1,waits,VK_SYNC_WAIT_PENDING,UINT64_MAX) == VK_TIMEOUT);
      assert(now == 15000000000ull && !d->lost);
   } else if (!strcmp(argv[1], "deadline")) {
      assert(t->wait_many(d,2,waits,0,11000000000ULL) == VK_TIMEOUT);
      assert(now == 11000000000ULL && !d->lost);
   } else {
      assert(!tvk_ring_new(&dev,&dev.ring,TVK_RING_SIZE));
      if (!strcmp(argv[1], "test_long_push_continues_without_an_intermediate_fence")) {
         long_push = true;
         expected_handle = 2;
         uint32_t *words = calloc(1, 1u << 23);
         assert(words && !tvk_device_run(&dev, words, 1u << 23, NULL, 0, NULL, 0));
         assert(submitted == 1 && waited == 1);
         free(words);
      } else if (!strcmp(argv[1], "grow_indices")) {
         /* A CPU-readable index fragment above the new initial ring size
          * should still be copied as it was with a 1 MiB ring. */
         assert(dev.ring.size == 65536);
         expected_bytes = 65540;
         expected_handle = 2;
         struct tvk_bo index = {.handle=11,.size=expected_bytes};
         assert(!tvk_bo_map(0, &index));
         memset(index.map, 0xa5, expected_bytes);
         struct tvk_cmd_ib ib = {.bo=&index,.bytes=expected_bytes};
         assert(!tvk_device_run(&dev, NULL, 0, &ib, 1, NULL, 0));
         assert(dev.big.size >= expected_bytes && !memcmp(index.map,dev.big.map,expected_bytes));
         assert(dev.ring.size == 65536 && allocated == 2 && submitted == 1 && waited == 1);
         tvk_bo_unmap(&index);
      } else if (!strcmp(argv[1], "test_texture_tables_are_named_only_after_a_write")) {
         uint32_t word = 42;
         dev.txc.handle = 77;
         dev.txc_dirty = 1;
         assert(!tvk_device_run(&dev, &word, 4, NULL, 0, NULL, 0) && tables == 1 && !dev.txc_dirty);
         assert(!tvk_device_run(&dev, &word, 4, NULL, 0, NULL, 0) && tables == 1);
         dev.txc_dirty = 1;
         reject = true; /* refused: the kernel may not have copied, so the next batch asks again */
         assert(tvk_device_run(&dev, &word, 4, NULL, 0, NULL, 0) && tables == 2 && dev.txc_dirty);
         assert(!tvk_device_run(&dev, &word, 4, NULL, 0, NULL, 0) && tables == 3 && !dev.txc_dirty);
      } else if (!strcmp(argv[1], "growth")) {
         assert(!tvk_ring_new(&dev,&dev.big,2*TVK_RING_SIZE));
         assert(!tvk_ring_new(&dev,&dev.big,4*TVK_RING_SIZE));
         assert(allocated == 2);
      } else if (!strcmp(argv[1], "test_one_big_batch_leaves_the_next_ones_small")) {
         /* small, big, small, bigger, small: each names and waits on its own ring */
         const uint32_t sizes[] = {4, 65540, 65536, 131072, 4};
         const unsigned handles[] = {1, 2, 1, 3, 1};
         uint32_t *words = calloc(1, 131072);
         assert(words);
         for (unsigned i = 0; i < 5; i++) {
            expected_bytes = sizes[i];
            expected_handle = handles[i];
            words[0] = 42 + i;
            assert(!tvk_device_run(&dev, words, sizes[i], NULL, 0, NULL, 0));
            assert(*(uint32_t *)(handles[i] == 1 ? &dev.ring : &dev.big)->map == 42 + i);
            assert(dev.ring.size == 65536 && !dev.ring_used && waited == i + 1);
         }
         free(words);
      } else {
         dev.code.handle = 101;
         dev.code.size = 4096;
         assert(!tvk_bo_map(0, &dev.code));
         struct tvk_cmd_buffer cmds[] = {{0,0},{1,0}};
         wake = !strcmp(argv[1], "wake");
         recover = !strcmp(argv[1], "recover");
         int *buffers[] = {&cmds[0].vk,&cmds[1].vk};
         struct vk_sync_signal signals[] = {{.sync=&timeline.base,.signal_value=7},{.sync=&fence.base}};
         struct vk_queue q = {.base.device=d};
         struct vk_queue_submit work = {.signal_count=2,.signals=signals,
                                        .command_buffer_count=2,.command_buffers=buffers};
         fail_wait = !strcmp(argv[1], "failure");
         fail_unmap = !strcmp(argv[1], "publication");
         reject = !strcmp(argv[1], "test_refusal_only_fails_one_recording");
         partial = !strcmp(argv[1], "test_refusal_after_a_put_stays_terminal");
         if (fail_unmap || reject) {
            assert(tvk_queue_submit(&q,&work) == VK_SUCCESS);
            assert(cmds[0].batch_failed && !cmds[1].batch_failed && !d->lost);
            assert(submitted == 1 && waited == 1 && fence.value && timeline.value == 7);
            assert(!dev.code.map && !dev.code_lock);
         } else if (fail_wait || partial) {
            assert(tvk_queue_submit(&q,&work) == VK_ERROR_DEVICE_LOST);
            assert(submitted == 1 && waited == 1 && !fence.value && !timeline.value && d->lost);
         } else {
            assert(tvk_queue_submit(&q,&work) == VK_SUCCESS);
            assert(!d->lost && cmds[0].batch_failed == recover && !cmds[1].batch_failed);
            assert(restored == (recover || wake));
            assert(submitted == 2 && waited == 2 && fence.value && timeline.value == 7);
         }
      }
      tvk_bo_free(0,&dev.ring);
      if (dev.big.handle) tvk_bo_free(0,&dev.big);
   }
   return 0;
}

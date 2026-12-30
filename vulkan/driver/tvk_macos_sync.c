/* SPDX-License-Identifier: MIT
 * TVK1 on Monterey has a synchronous queue. tvk_device_run waits on a BO
 * referenced by every batch before the queue can publish CPU-visible signals.
 * Mesa's assisted submit thread handles dependencies on future host signals.
 * No pending state can become visible earlier than the matching fence.
 */
#include "vk_sync.h"
#include "vk_device.h"
#include "util/os_time.h"

struct tvk_sync {
   struct vk_sync base;
   uint64_t value;
};

static inline uint64_t *
payload(struct vk_sync *sync)
{
   return &((struct tvk_sync *)sync)->value;
}

static VkResult
tvk_sync_init(struct vk_device *dev, struct vk_sync *sync, uint64_t initial)
{
   (void)dev;
   *payload(sync) = initial;
   return VK_SUCCESS;
}

static void
tvk_sync_finish(struct vk_device *dev, struct vk_sync *sync)
{
   (void)dev;
   (void)sync;
}

static VkResult
tvk_sync_signal(struct vk_device *dev, struct vk_sync *sync, uint64_t value)
{
   if (vk_device_is_lost_no_report(dev))
      return VK_ERROR_DEVICE_LOST;

   if (sync->flags & VK_SYNC_IS_TIMELINE) {
      /* Concurrent signals can race a CPU waiter. Never move backwards. */
      uint64_t old = __atomic_load_n(payload(sync), __ATOMIC_ACQUIRE);
      while (value > old) {
         if (__atomic_compare_exchange_n(payload(sync), &old, value, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            break;
      }
   } else {
      /* vk_sync_signal passes 0 for binary signals. */
      __atomic_store_n(payload(sync), 1, __ATOMIC_RELEASE);
   }
   return VK_SUCCESS;
}

static VkResult
tvk_sync_get(struct vk_device *dev, struct vk_sync *sync, uint64_t *value)
{
   if (vk_device_is_lost_no_report(dev))
      return VK_ERROR_DEVICE_LOST;
   *value = __atomic_load_n(payload(sync), __ATOMIC_ACQUIRE);
   return VK_SUCCESS;
}

static VkResult
tvk_sync_reset(struct vk_device *dev, struct vk_sync *sync)
{
   (void)dev;
   __atomic_store_n(payload(sync), 0, __ATOMIC_RELEASE);
   return VK_SUCCESS;
}

static VkResult
tvk_sync_move(struct vk_device *dev, struct vk_sync *dst, struct vk_sync *src)
{
   (void)dev;
   /* vk_queue_submit_move_binary_waits_to_temps waits for the signal first. */
   uint64_t value = __atomic_exchange_n(payload(src), 0, __ATOMIC_ACQ_REL);
   __atomic_store_n(payload(dst), value, __ATOMIC_RELEASE);
   return VK_SUCCESS;
}

static VkResult
tvk_sync_wait_many(struct vk_device *dev, uint32_t count,
                   const struct vk_sync_wait *waits, enum vk_sync_wait_flags flags,
                   uint64_t deadline)
{
   /* A never-signalled dependency must not strand the single submit thread.
    * Preserve shorter absolute deadlines, including non-blocking queries. */
   const uint64_t limit = os_time_get_nano() + 15000000000ull;
   if (deadline > limit) deadline = limit;
   const bool any = (flags & VK_SYNC_WAIT_ANY) != 0;
   for (;;) {
      if (vk_device_is_lost_no_report(dev))
         return VK_ERROR_DEVICE_LOST;
      uint32_t ready = 0;
      for (uint32_t i = 0; i < count; i++) {
         struct vk_sync *sync = waits[i].sync;
         const uint64_t goal = sync->flags & VK_SYNC_IS_TIMELINE ?
                               waits[i].wait_value : 1;
         if (__atomic_load_n(payload(sync), __ATOMIC_ACQUIRE) >= goal) {
            if (any)
               return VK_SUCCESS;
            ready++;
         } else if (!any) {
            break;
         }
      }
      if (ready == count)
         return VK_SUCCESS;
      const uint64_t now = os_time_get_nano();
      if (now >= deadline)
         return VK_TIMEOUT;
      const uint64_t remaining = deadline - now;
      /* Check for device loss at least once per millisecond when scheduled. */
      os_time_sleep(remaining >= 1000000 ? 1000 : (remaining + 999) / 1000);
   }
}

const struct vk_sync_type tvk_macos_sync_type = {
   .size = sizeof(struct tvk_sync),
   .features = VK_SYNC_FEATURE_BINARY | VK_SYNC_FEATURE_TIMELINE |
               VK_SYNC_FEATURE_GPU_WAIT | VK_SYNC_FEATURE_CPU_WAIT |
               VK_SYNC_FEATURE_CPU_RESET | VK_SYNC_FEATURE_CPU_SIGNAL |
               VK_SYNC_FEATURE_WAIT_ANY | VK_SYNC_FEATURE_WAIT_PENDING,
   .init = tvk_sync_init,
   .finish = tvk_sync_finish,
   .signal = tvk_sync_signal,
   .get_value = tvk_sync_get,
   .reset = tvk_sync_reset,
   .move = tvk_sync_move,
   .wait_many = tvk_sync_wait_many,
};

/* SPDX-License-Identifier: MIT */
/* Who owns a buffer's CPU mapping: the app (vkMapMemory) or a submit that reads it for a moment.
 *
 * Why (code review 2027-01-01): a submit did `mapped = bo->map != NULL; if (!mapped) map; read; if (!mapped) unmap;`
 * with no lock. vkUnmapMemory on another thread could take the mapping away under the read, and a vkMapMemory that
 * arrived while the submit's own mapping was up got a pointer the submit then unmapped. Vulkan lets the app do both:
 * only the memory object needs external synchronisation, not the queue.
 *
 * Rule: a reader takes a borrow and gives it back. While borrows are out the mapping stays, whoever asked for it.
 * borrowed_map says the mapping belongs to the borrowers, so the last one to give back removes it. The app mapping
 * a buffer in that state adopts the mapping; the app unmapping a borrowed buffer hands it to the borrowers.
 *
 * Pure logic, no lock of its own: every caller holds the device's map_lock (tvk_device.c). The test
 * driver/test_borrow.py runs it against a counting stand-in for the backend. */
#ifndef TVK_BORROW_H
#define TVK_BORROW_H

/* A submit wants to read the buffer. 0, or the backend's error with nothing taken. */
static inline int
tvk_borrow_take(tvk_dev_t fd, struct tvk_bo *bo)
{
   if (!bo->map) {
      int ret = tvk_bo_map(fd, bo);
      if (ret)
         return ret;
      bo->borrowed_map = true;
   }
   bo->borrows++;
   return 0;
}

/* The reader is done. The mapping goes with the last reader unless the app owns it. */
static inline void
tvk_borrow_give(struct tvk_bo *bo)
{
   if (--bo->borrows || !bo->borrowed_map)
      return;
   tvk_bo_unmap(bo);
   if (!bo->map) /* a failed unmap keeps the pointer; the next last reader tries again */
      bo->borrowed_map = false;
}

/* vkMapMemory. 0 with bo->map set, -EEXIST when the app already has it mapped, or the backend's error. */
static inline int
tvk_borrow_app_map(tvk_dev_t fd, struct tvk_bo *bo)
{
   if (!bo->map)
      return tvk_bo_map(fd, bo);
   if (!bo->borrowed_map)
      return -EEXIST;
   bo->borrowed_map = false; /* adopt the readers' mapping: they no longer remove it */
   return 0;
}

/* vkUnmapMemory or the memory's end. True when the app's mapping is gone or was handed to the readers;
 * false when the backend refused and the pointer is kept. */
static inline bool
tvk_borrow_app_unmap(struct tvk_bo *bo)
{
   if (!bo->map || bo->borrowed_map)
      return true; /* the app has no mapping of its own */
   if (bo->borrows) {
      bo->borrowed_map = true; /* a submit is reading through it: the last reader removes it */
      return true;
   }
   tvk_bo_unmap(bo);
   return !bo->map;
}

#endif

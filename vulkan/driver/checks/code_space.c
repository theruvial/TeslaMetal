/* Host checks for the shader code-segment allocator (tvk_shader.c).
 * The device struct here carries only the allocator's fields; the sliced
 * functions are the driver's own. Segment size is a flat 1024 bytes so the
 * arithmetic is easy to follow. */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define TVK_CODE_SEG_SIZE(s) (1024u)

#include "ranges.inc"

struct tvk_device {
   uint32_t code_used[3];
   struct tvk_code_range code_free[3][TVK_CODE_MAX_RANGES];
   uint32_t code_free_count[3];
   struct tvk_code_pending code_pending[TVK_CODE_MAX_RANGES];
   uint32_t code_pending_count;
};

#include "alloc.inc"

static int fails = 0;
#define CHECK(cond) do { if (!(cond)) { \
   printf("FAIL line %d: %s\n", __LINE__, #cond); fails++; } } while (0)

static void destroy_range(struct tvk_device *dev, unsigned seg,
                          uint32_t base, uint32_t size)
{
   /* What tvk_shader_destroy does: queue the range, free nothing yet. */
   dev->code_pending[dev->code_pending_count++] =
      (struct tvk_code_pending) { seg, base, size };
}

int main(void)
{
   struct tvk_device dev;
   uint32_t base = 0;
   memset(&dev, 0, sizeof dev);

   /* Bump allocation fills the segment; the next one does not fit. */
   CHECK(tvk_code_take_locked(&dev, 0, 0x100, &base) && base == 0x000);
   CHECK(tvk_code_take_locked(&dev, 0, 0x100, &base) && base == 0x100);
   CHECK(tvk_code_take_locked(&dev, 0, 0x200, &base) && base == 0x200);
   CHECK(dev.code_used[0] == 0x400);
   CHECK(!tvk_code_take_locked(&dev, 0, 0x40, &base));

   /* A destroyed shader's range is pending: NOT reusable before a flush. */
   destroy_range(&dev, 0, 0x100, 0x100);
   CHECK(!tvk_code_take_locked(&dev, 0, 0x100, &base));
   CHECK(dev.code_free_count[0] == 0);

   /* After the flush (queue empty in the driver) it becomes reusable. */
   tvk_code_flush_pending(&dev);
   CHECK(dev.code_pending_count == 0);
   CHECK(dev.code_free_count[0] == 1);
   CHECK(tvk_code_take_locked(&dev, 0, 0x80, &base) && base == 0x100);
   CHECK(tvk_code_take_locked(&dev, 0, 0x80, &base) && base == 0x180);
   CHECK(dev.code_free_count[0] == 0);

   /* Freeing everything, in pieces, coalesces back to one whole range. */
   destroy_range(&dev, 0, 0x000, 0x100);
   destroy_range(&dev, 0, 0x200, 0x200);
   destroy_range(&dev, 0, 0x100, 0x80);
   destroy_range(&dev, 0, 0x180, 0x80);
   tvk_code_flush_pending(&dev);
   CHECK(dev.code_free_count[0] == 1);
   CHECK(dev.code_free[0][0].base == 0 && dev.code_free[0][0].size == 0x400);
   CHECK(tvk_code_take_locked(&dev, 0, 0x400, &base) && base == 0);

   /* Segments are independent. */
   CHECK(tvk_code_take_locked(&dev, 1, 0x400, &base) && base == 0);
   CHECK(!tvk_code_take_locked(&dev, 1, 0x40, &base));
   CHECK(tvk_code_take_locked(&dev, 2, 0x40, &base) && base == 0);

   /* A full free list drops the range instead of corrupting itself. */
   struct tvk_code_range list[TVK_CODE_MAX_RANGES];
   uint32_t count = 0;
   for (uint32_t i = 0; i < TVK_CODE_MAX_RANGES; i++)
      CHECK(tvk_code_range_add(list, &count, i * 0x80, 0x40));
   CHECK(count == TVK_CODE_MAX_RANGES);
   CHECK(!tvk_code_range_add(list, &count, 0x8000, 0x40));
   CHECK(count == TVK_CODE_MAX_RANGES);

   /* Too-big takes fail cleanly. */
   uint32_t n = 1;
   list[0] = (struct tvk_code_range) { 0, 0x40 };
   CHECK(!tvk_code_range_take(list, &n, 0x80, &base));
   CHECK(n == 1 && list[0].size == 0x40);

   if (fails) {
      printf("FAIL: code_space checks, %d failure(s)\n", fails);
      return 1;
   }
   printf("PASS: code_space allocator (bump, pending, flush, reuse, coalesce)\n");
   return 0;
}

/* How much of what a program asked to read lies inside the buffer it named.
 *
 * Index data and the arguments of indirect draws are read by the processor when a batch is sent: the chip cannot
 * fetch them itself. The counts and offsets come from the program, and robustBufferAccess is offered, so a draw
 * that points past its buffer must not make the driver read past the mapping. Before 2027-01-01 (code review) the
 * reads went wherever the numbers pointed. Pure arithmetic, so the host checks can run it (test_inside.py). */
#ifndef TVK_INSIDE_H
#define TVK_INSIDE_H

#include <stdint.h>

/* Of `count` indices of `isz` bytes, the first at index `start` after byte `base`: how many lie inside `size`
 * bytes. The size is taken down to a multiple of four, because 8 and 16 bit indices are sent in whole words. */
static inline uint32_t
tvk_indices_inside(uint64_t size, uint64_t base, uint32_t isz, uint64_t start, uint32_t count)
{
   size &= ~3ull;
   if (!isz || base >= size)
      return 0;
   const uint64_t fit = (size - base) / isz;
   if (start >= fit)
      return 0;
   return count > fit - start ? (uint32_t)(fit - start) : count;
}

/* Of `count` records of `words` 32 bit words, `stride` bytes apart from byte `offset`: how many lie inside `size`
 * bytes. A stride of zero reads the same record every time. */
static inline uint32_t
tvk_records_inside(uint64_t size, uint64_t offset, uint32_t stride, uint32_t words, uint32_t count)
{
   const uint64_t need = 4ull * words;
   if (offset > size || size - offset < need)
      return 0;
   if (!stride)
      return count;
   const uint64_t fit = (size - offset - need) / stride + 1;
   return count > fit ? (uint32_t)fit : count;
}

#endif

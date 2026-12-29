/* Private ABI. Metal supplies only direct bindings for the next draw.
 * The shader's low address word selects a push field or a stage table field. */
#ifndef TVK_CONSTANTS_H
#define TVK_CONSTANTS_H
#include <stdint.h>

#define TVK_DIRECT_MAX 64
#define TVK_DIRECT_PUSH UINT32_MAX
struct tvk_direct {
   uint32_t push, field, bias, size;
   uint64_t address;
};

struct tvk_direct_list {
   unsigned count;
   struct tvk_direct items[TVK_DIRECT_MAX];
};

struct tvk_constant {
   uint32_t push, field, bias, end;
};

/* A slot starts on a 256-byte boundary. Size zero encodes 64 KiB.
 * Only exact bindings can authorize the fast shader. */
static inline uint64_t
tvk_constant_address(const struct tvk_direct_list *list, struct tvk_constant key)
{
   for (unsigned i = 0; i < list->count; i++) {
      const struct tvk_direct *d = &list->items[i];
      if (d->push == key.push && d->field == key.field && d->bias == key.bias &&
          !(d->address & 3) && d->address >= 256 && d->address < 0x80000000 &&
          key.end && key.end <= 0x80000000u - d->address &&
          key.end <= d->size && key.end <= 65536 - (d->address & 255))
         return d->address;
   }
   return 0;
}
#endif

/* The rectangle one M2MF copy reads or writes, and how a wide one is cut into pieces.
 *
 * Why (review 2027-01-02): the copy engine takes the start of a tiled side as (y << 16) | (x in bytes). A 16 byte picture
 * reaches x = 0x10000 bytes at 4096 pixels (2048 with 4 samples), and x then ran into y. The block linear layout is
 * columns of blocks, each 64 bytes wide, so moving the base on by whole columns leaves the same bytes under a small x.
 * Needs TVK_TILE_H and TVK_TILE_D (tvk_private.h). SPDX-License-Identifier: MIT
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct tvk_rect {
   uint64_t base;       /* dirección: en mosaico, el nivel/capa; en lineal, la del píxel (x, y) */
   uint32_t pitch;      /* solo lineal */
   bool tiled;
   uint32_t tile_mode;
   uint32_t width;      /* en píxeles, solo en mosaico */
   uint32_t height;
   uint32_t x, y;       /* solo en mosaico */
};

/* Bytes one piece may span: half the 16 bit field, so that the start (below 64) plus the piece stays inside it. */
#define TVK_RECT_PIECE 0x8000u

/* Whether a copy of w pixels of cpp bytes has to be cut. Only a tiled side has the 16 bit start. */
static inline bool
tvk_rect_wide(const struct tvk_rect *r, uint32_t cpp, uint32_t w)
{
   return r->tiled && 64 % cpp == 0 && (uint64_t)(r->x + w) * cpp > 0x10000;
}

/* The same rectangle, starting i pixels further right. */
static inline struct tvk_rect
tvk_rect_from(struct tvk_rect r, uint32_t i, uint32_t cpp)
{
   if (!r.tiled) {
      r.base += (uint64_t)i * cpp;
   } else if (64 % cpp == 0) {
      const uint32_t byte = (r.x + i) * cpp;
      r.base += (uint64_t)(byte / 64) * 64 * TVK_TILE_H(r.tile_mode) * TVK_TILE_D(r.tile_mode);
      r.x = byte % 64 / cpp;
   } else {
      r.x += i;
   }
   return r;
}

"""Wide 16 byte pictures are copied in pieces; only storage use is limited to 4096 across (review 2027-01-02)."""
import os, subprocess, tempfile
from pathlib import Path

here = Path(__file__).resolve().parent
cc = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin")) / "clang.exe"
SOURCE = r'''
#include <assert.h>
#define TVK_TILE_H(m) (4u << (((m) >> 4) & 0xf))
#define TVK_TILE_D(m) (1u << (((m) >> 8) & 0xf))
#include "tvk_rect.h"
/* Where a tiled byte lies: columns of blocks 64 bytes wide, rows of blocks TILE_H lines high. */
static uint64_t at(struct tvk_rect r, uint32_t cpp, uint32_t px, uint32_t y) {
   const uint64_t columns = (r.width * (uint64_t)cpp + 63) / 64, block = 64 * TVK_TILE_H(r.tile_mode);
   const uint32_t byte = (r.x + px) * cpp, row = y / TVK_TILE_H(r.tile_mode);
   return r.base + (row * columns + byte / 64) * block + (y % TVK_TILE_H(r.tile_mode)) * 64 + byte % 64;
}
int main(void) {
   const struct { uint32_t cpp, w, x, mode; } cases[] = {
      {16, 8192, 0, 0x40}, {16, 5000, 3, 0x30}, {16, 16384, 0, 0x40}, {8, 16384, 7, 0x20}, {4, 16384, 0, 0x40}};
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
      const uint32_t cpp = cases[c].cpp, w = cases[c].w - cases[c].x;
      const struct tvk_rect r = {.base = 0x100000, .tiled = true, .tile_mode = cases[c].mode, .width = cases[c].w,
                                 .height = 64, .x = cases[c].x};
      const bool wide = (uint64_t)(r.x + w) * cpp > 0x10000;
      assert(tvk_rect_wide(&r, cpp, w) == wide);
      for (uint32_t i = 0; i < w; i += TVK_RECT_PIECE / cpp) {
         const struct tvk_rect p = tvk_rect_from(r, i, cpp);
         const uint32_t n = w - i < TVK_RECT_PIECE / cpp ? w - i : TVK_RECT_PIECE / cpp;
         assert((p.x + n) * (uint64_t)cpp <= 0x10000); /* the start and the whole piece stay inside the 16 bits */
         for (uint32_t px = 0; px < n; px += 97)
            for (uint32_t y = 0; y < 64; y += 13)
               assert(at(p, cpp, px, y) == at(r, cpp, i + px, y)); /* the same bytes as before */
      }
   }
   const struct tvk_rect linear = {.base = 0x1000, .pitch = 131072};
   assert(!tvk_rect_wide(&linear, 16, 8192) && tvk_rect_from(linear, 2048, 16).base == 0x1000 + 32768);
   return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "t.c"
    src.write_text(SOURCE)
    subprocess.run([str(cc), "-std=c11", "-O1", "-UNDEBUG", "-I", str(here), str(src), "-o", str(Path(tmp) / "t.exe")],
                   check=True, cwd=tmp)
    subprocess.run([str(Path(tmp) / "t.exe")], check=True)


def body(file, name):
    text = (here/file).read_text(encoding='utf8')
    text = text[text.index('\n' + name + '('):]
    return text[:text.index('\n}\n')]


copies = (here/'tvk_cmd_image.c').read_text(encoding='utf8')
assert 'tvk_m2mf_piece(cmd, &d, &s, cpp, MIN2(w - i, TVK_RECT_PIECE / cpp), h);' in copies
query = body('tvk_format.c', 'tvk_GetPhysicalDeviceImageFormatProperties2')
assert 'f->bpp == 16 && !f->blk && (pInfo->usage & VK_IMAGE_USAGE_STORAGE_BIT)' in query
assert query.index('ext.width = MIN2(ext.width, 4096);') < query.index('.maxExtent = ext,')
assert 'ext.height = MIN2(ext.height, 4096);' not in query
create = body('tvk_image.c', 'tvk_CreateImage')
assert '(pCreateInfo->usage & VK_IMAGE_USAGE_STORAGE_BIT) && pCreateInfo->extent.width > 4096)' in create
print('Wide 16 byte pictures are copied in pieces, and only storage use is limited.')

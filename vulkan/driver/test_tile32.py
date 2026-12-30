"""Check row geometry in the production layout function, including opt-out."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
source = (here/'tvk_image.c').read_text(encoding='utf8')
program = """
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
enum { VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
       VK_IMAGE_USAGE_STORAGE_BIT=8 };
struct tvk_image_level { uint64_t offset; unsigned pitch,tile_mode; };
struct fmt { unsigned bpp; };
struct tvk_image {
    bool linear;
    unsigned ms_x,ms_y;
    struct { unsigned image_type,mip_levels,array_layers,format,usage;
             struct {unsigned width,height,depth;} extent; } vk;
    struct fmt *fmt;
    struct tvk_image_level level[2];
    uint64_t size,layer_stride;
};
#define MAX2(a,b) ((a)>(b)?(a):(b))
#define align(a,b) (((a)+(b)-1)&~((b)-1))
#define align64 align
#define DIV_ROUND_UP(a,b) (((a)+(b)-1)/(b))
#define tvk_fmt_blocks(f,v) (v)
#define u_minify(v,l) MAX2((v)>>(l),1u)
""" + ''.join(line+'\n' for line in (here/'tvk_private.h').read_text(encoding='utf8').splitlines()
              if line.startswith('#define TVK_TILE_')) + source[source.index('static uint32_t\ntvk_choose_tile_mode'):source.index('/* BC6H/BC7')] + """
static void test_only_single_level_screen_images_change(unsigned on) {
    struct fmt f={4};
    struct tvk_image i={.fmt=&f,.vk={.format=VK_FORMAT_B8G8R8A8_UNORM,.mip_levels=1,
        .array_layers=1,.extent={1280,800,1}}};
    tvk_image_layout(&i);
    assert(i.level[0].tile_mode==(on?0x30:0x40));
    assert(i.level[0].pitch==5120 && i.size==5120*(on?800:832));
    i.vk.format=VK_FORMAT_R8G8B8A8_UNORM;
    assert(tvk_screen_tiles(&i)==on);
    i.ms_x=1; assert(!tvk_screen_tiles(&i)); i.ms_x=0;
    i.vk.array_layers=2; assert(!tvk_screen_tiles(&i)); i.vk.array_layers=1;
    i.vk.mip_levels=2; assert(!tvk_screen_tiles(&i)); i.vk.mip_levels=1;
    i.vk.extent.height--; assert(!tvk_screen_tiles(&i)); i.vk.extent.height++;
    i.linear=true; tvk_image_layout(&i); assert(!i.level[0].tile_mode);
}
int main(int argc,char **argv) {
    assert(argc==2); test_only_single_level_screen_images_change(atoi(argv[1])); return 0;
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp,'test.c').write_text(program,encoding='utf8')
    subprocess.run([cc,'-std=c11','-D_CRT_SECURE_NO_WARNINGS','-Wall','-Werror','test.c','-o','test.exe'],cwd=tmp,check=True)
    for value in ('0','1','yes','10'):
        subprocess.run([Path(tmp,'test.exe'),str(int(value=='1'))],env=dict(os.environ,TVK_TILE32=value),check=True)

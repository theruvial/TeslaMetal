"""A batch lists only the memory its draws can read, when the Metal layer named all of it (2026-12-30).

The kernel compares every listed buffer with its last copy, so listing all addressable memory cost every window
time. Listing too little is worse: the chip would read old bytes. So every doubt must bring the whole list back."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
read = lambda name: (here / name).read_text(encoding="utf8")
cmd, draw, device = read("tvk_cmd_buffer.c"), read("tvk_cmd_draw.c"), read("tvk_device.c")
ref = cmd[cmd.index("void\ntvk_cmd_ref_bo("):cmd.index("static struct tvk_bo *\ntvk_cmd_new_bo(")]
names = cmd[cmd.index("static void\ntvk_name_address("):cmd.index("/* Only for the synthetic Metal")]
kernel = cmd[cmd.index("cmd->usa_global = true;"):cmd.index("p = tvk_cmd_mthd(cmd, TVK_SUBC_CP, NV50_COMPUTE_GLOBAL(i), 5);")]
line = lambda text, start: text[text.index(start):text.index(";", text.index(start)) + 1]
source = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define PUBLIC
struct tvk_bo { uint32_t handle; uint64_t offset, size; };
struct tvk_submit_bo { struct tvk_bo *bo; bool write; };
struct tvk_device_memory { struct tvk_bo bo; };
struct tvk_device { int bda_lock; unsigned bda; struct tvk_device_memory mem[4]; bool run_global; };
struct refs { struct tvk_submit_bo data[8]; unsigned n; };
struct tvk_cmd_buffer { struct tvk_device *dev; struct refs refs; bool usa_global, global_write, names, nameless, cs_names; };
typedef struct tvk_cmd_buffer *VkCommandBuffer;
#define VK_FROM_HANDLE(t, v, h) struct t *v = (h)
#define tvk_cmd_device(c) ((c)->dev)
#define tvk_const_index_note_write(b) ((void)(b))
#define simple_mtx_lock(m) assert(++*(m) == 1)
#define simple_mtx_unlock(m) assert(--*(m) == 0)
#define list_for_each_entry(t, m, l, f) for (t *m = dev->mem; m < dev->mem + *(l); m++)
#define util_dynarray_foreach(a, t, r) for (t *r = (a)->data; r < (a)->data + (a)->n; r++)
#define util_dynarray_append(a, v) ((a)->data[(a)->n++] = (v))
""" + ref + names + r"""
static void a_draw_reads_through_addresses(struct tvk_cmd_buffer *cmd) {
   """ + line(draw, "cmd->usa_global = true;") + line(draw, "cmd->nameless |=") + r"""
}
static void a_kernel_stores_through_addresses(struct tvk_cmd_buffer *cmd) {
   """ + kernel + r"""
}
static bool lists_everything(struct tvk_cmd_buffer *cmd) {
   struct tvk_device *dev = cmd->dev;
   """ + line(device, "dev->run_global = cmd->usa_global") + r"""
   return dev->run_global;
}
int main(void) {
   struct tvk_device dev = { .bda = 4, .mem = {{{1, 0x10000, 0x1000}}, {{2, 0x11000, 0x1000}},
                                               {{3, 0x20000, 0x800}}, {{2, 0x40000, 0x1000}}} };
   struct tvk_cmd_buffer c = { .dev = &dev };
   /* neighbours are told apart at the last and the first byte, and each is listed once */
   tvk_MetalNames1(&c, 0x10fff);
   tvk_MetalNames1(&c, 0x11000);
   tvk_MetalNames1(&c, 0x11ffc);
   assert(c.refs.n == 2 && c.refs.data[0].bo == &dev.mem[0].bo && c.refs.data[1].bo == &dev.mem[1].bo);
   assert(!c.refs.data[0].write && !c.refs.data[1].write);
   tvk_MetalNames1(&c, 0x40000); /* the same handle again */
   assert(c.refs.n == 2);
   a_draw_reads_through_addresses(&c);
   assert(!lists_everything(&c));
   /* a write already listed stays a write */
   c.refs.data[0].write = true;
   tvk_MetalNames1(&c, 0x10000);
   assert(c.refs.n == 2 && c.refs.data[0].write);
   /* a kernel whose buffers nobody named may store anywhere, also after a draw that was named */
   a_kernel_stores_through_addresses(&c);
   assert(c.global_write && lists_everything(&c));
   /* a kernel with its buffers named lists those as written, and nothing else (57 ms per WebGL draw, 2026-12-31) */
   c = (struct tvk_cmd_buffer){ .dev = &dev };
   tvk_MetalNames1(&c, 0x10000);
   tvk_MetalNames2(&c, 0x10000, true);
   tvk_MetalNames2(&c, 0x11000, false);
   assert(c.refs.n == 2 && c.refs.data[0].write && !c.refs.data[1].write);
   a_kernel_stores_through_addresses(&c);
   assert(c.global_write && !lists_everything(&c));
   /* one kernel's names do not speak for the next kernel */
   a_kernel_stores_through_addresses(&c);
   assert(lists_everything(&c));
   c = (struct tvk_cmd_buffer){ .dev = &dev };
   tvk_MetalNames2(&c, 0x20800, true);
   a_kernel_stores_through_addresses(&c);
   assert(lists_everything(&c));
   c = (struct tvk_cmd_buffer){ .dev = &dev };
   tvk_MetalNames1(&c, 0x10000);
   tvk_MetalNames1(&c, 0x11000);
   a_draw_reads_through_addresses(&c);
   assert(c.refs.n == 2 && !lists_everything(&c));
   /* an address past the end of a memory belongs to nobody */
   tvk_MetalNames1(&c, 0x20800);
   assert(c.refs.n == 2 && lists_everything(&c));
   /* an older Metal layer names nothing, and naming later does not undo an earlier draw */
   c = (struct tvk_cmd_buffer){ .dev = &dev };
   a_draw_reads_through_addresses(&c);
   assert(lists_everything(&c));
   tvk_MetalNames1(&c, 0x10000);
   assert(lists_everything(&c));
   /* and work without addresses never needed the list */
   c = (struct tvk_cmd_buffer){ .dev = &dev };
   assert(!lists_everything(&c));
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    Path(tmp, "test.c").write_text(source, encoding="utf8")
    subprocess.run([Path(os.environ["CLANG_BIN"]) / "clang.exe", "-Wall", "-Werror", "test.c", "-o", "test.exe"],
                   cwd=tmp, check=True)
    subprocess.run([Path(tmp, "test.exe")], check=True)
assert "cmd->usa_global = cmd->names = cmd->nameless = false;" in cmd
layer = (here / "../../metal/TVKMetal.m").read_text(encoding="utf8")
hold = layer.index("if(c->borrowed&&(nameKernel||nameAddress)){")
assert hold < layer.index("if(nameKernel&&compute){") < layer.index("if(nameAddress&&!compute){")
assert "[c->inlineData addObject:b]" in layer[hold:hold + 300] and "[c->inlineData addObject:p]" in layer[hold:hold + 300]
assert "cmd->cs_names = false;" in cmd

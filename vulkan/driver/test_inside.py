"""Reads that a program's numbers point at stay inside the buffer (2027-01-01 review).

Runs the real helpers of tvk_inside.h on the host, and checks that the two places that read by the processor at
submit use them: the draw emitter for index data, the indirect runner for argument records and counts.
"""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
program = r"""
#include <assert.h>
#include <stdio.h>
#include "tvk_inside.h"
int main(void) {
    /* 16 bit indices in a 4096 byte buffer, data from byte 96: 2000 fit */
    assert(tvk_indices_inside(4096, 96, 2, 0, 6) == 6);
    assert(tvk_indices_inside(4096, 96, 2, 1990, 100) == 10);
    assert(tvk_indices_inside(4096, 96, 2, 2000, 1) == 0);
    assert(tvk_indices_inside(4096, 96, 2, 0, 0xffffffffu) == 2000);
    /* a first index that would wrap in 32 bits, and a start past the end */
    assert(tvk_indices_inside(4096, 0, 4, 0x100000000ull + 2, 3) == 0);
    assert(tvk_indices_inside(4096, 8192, 4, 0, 3) == 0);
    /* the padded word of 8 bit indices stays inside: a size that is not a multiple of four loses its tail */
    assert(tvk_indices_inside(4099, 0, 1, 4090, 100) == 6);
    assert(tvk_indices_inside(4096, 0, 0, 0, 3) == 0);
    /* indexed indirect draws: 5 words, 20 bytes apart */
    assert(tvk_records_inside(4096, 0, 20, 5, 10) == 10);
    assert(tvk_records_inside(4096, 4000, 20, 5, 10) == 4);   /* 4000, 4020, 4040, 4060; 4080 + 20 > 4096 */
    assert(tvk_records_inside(4096, 4076, 20, 5, 10) == 1);
    assert(tvk_records_inside(4096, 4080, 20, 5, 10) == 0);
    assert(tvk_records_inside(4096, 0xffffffffffull, 20, 5, 10) == 0);
    assert(tvk_records_inside(4096, 0, 0, 5, 10) == 10);      /* stride 0: one record, read ten times */
    assert(tvk_records_inside(4096, 4092, 0, 1, 1) == 1 && tvk_records_inside(4096, 4093, 0, 1, 1) == 0);
    assert(tvk_records_inside(4096, 0, 0x80000000u, 4, 0xffffffffu) == 1);
    puts("inside ok");
    return 0;
}
"""
tools = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))
with tempfile.TemporaryDirectory(dir=here) as folder:
    path = Path(folder)
    (path/'check.c').write_text(program)
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', here, 'check.c', '-o', 'check.exe'],
                   cwd=folder, check=True, env=dict(os.environ, TMP=folder, TEMP=folder))
    subprocess.run([path/'check.exe'], check=True, cwd=folder)

draw = (here/'tvk_cmd_draw.c').read_text(encoding='utf8')
emit = draw[draw.index('void\ntvk_emit_draw('):]
assert emit.index('tvk_indices_inside(d->ib_bo->size') < emit.index('tvk_emit_draw_view(cmd, d, 0)')
device = (here/'tvk_device.c').read_text(encoding='utf8')
run = device[device.index('   if (ind->kind == TVK_IND_BYTE_COUNT) {'):device.index('/* Un command buffer entero')]
loop = run.index('for (uint32_t k = 0; k < count; k++)')
assert 'count = tvk_records_inside(bo->size, ind->offset, ind->stride,' in run[:loop]
assert 'tvk_records_inside(cbo->size, ind->count_offset, 0, 1, 1)' in run[:loop]
assert run.count('->map + ind->count_offset') == 1 and 'tvk_records_inside(bo->size, ind->offset, 0, 1, 1)' in run
# The transform feedback counter and the blocks of an emulated BC6H/BC7 copy: both offsets come from the program
# (review 2027-01-02).
whole = device[device.index('tvk_run_indirect(struct tvk_device *dev'):device.index('/* Un command buffer entero')]
xfb = whole[whole.index('if (ind->kind == TVK_IND_XFB) {'):whole.index('struct tvk_bo *bo = ind->bo;')]
assert xfb.index('tvk_records_inside(cbo->size, ind->xfb_offset[b], 0, 1, 1)') < xfb.index('->map + ind->xfb_offset[b]')
dec = whole[whole.index('if (ind->kind == TVK_IND_DECODE) {'):whole.index('if (ind->kind == TVK_IND_QUERY_SUB) {')]
assert (dec.index('tvk_records_inside(bo->size, ind->offset, ind->stride, ind->dec.bw * 4, ind->dec.bh)')
        < dec.index('tvk_decodificar(ind,'))
print('Index data and indirect arguments are read only inside their buffers.')

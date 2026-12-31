"""TVK_LAZY_FLUSH (2026-12-30): a draw flushes the code/constant and texture-table caches only when something can have
changed. A one-pixel draw spent most of its 20 to 55 us on these. Runs the real helpers."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
read = lambda name: (here/name).read_text(encoding='utf8')
draw = read('tvk_cmd_draw.c')
program = """
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
struct tvk_cmd_buffer {
    struct { struct { bool active,reuse_tables,tables_flushed; } rp; } gfx;
    struct { bool on,code,tables; } lazy;
    unsigned code, tables;
};
enum { S3D=3,NV50_3D_TIC_FLUSH=4,NV50_3D_TSC_FLUSH=5,NV50_3D_CODE_CB_FLUSH=6 };
static void tvk_cmd_1(struct tvk_cmd_buffer *cmd,unsigned sub,unsigned method,unsigned v) {
    assert(sub==3 && !v);
    if (method==NV50_3D_CODE_CB_FLUSH) cmd->code++; else cmd->tables++;
}
""" + draw[draw.index('static void\ntvk_flush_code'):draw.index('static bool\ntvk_flush_gfx')] + """
int main(void) {
    struct tvk_cmd_buffer cmd={0};
    for (int i=0;i<5;i++) { tvk_flush_code(&cmd); tvk_flush_tables(&cmd); }
    assert(cmd.code==5 && cmd.tables==10);                       /* off: every draw, as before */
    cmd=(struct tvk_cmd_buffer){ .lazy.on=true };
    for (int i=0;i<5;i++) { tvk_flush_code(&cmd); tvk_flush_tables(&cmd); }
    assert(cmd.code==1 && cmd.tables==2);                        /* on: the first draw only */
    cmd.lazy.code=false;                                         /* what a barrier, copy or dispatch does */
    for (int i=0;i<5;i++) { tvk_flush_code(&cmd); tvk_flush_tables(&cmd); }
    assert(cmd.code==2 && cmd.tables==2);
    return 0;
}
"""
# Everything through which the chip itself can change constants must ask for a new flush.
for name, function in (('tvk_cmd_buffer.c', 'tvk_CmdPipelineBarrier2('), ('tvk_cmd_buffer.c', 'tvk_cmd_m2mf_copy('),
                       ('tvk_cmd_buffer.c', 'tvk_CmdDispatchBase('), ('tvk_cmd_buffer.c', 'tvk_CmdDispatchIndirect('),
                       ('tvk_event.c', 'tvk_CmdWaitEvents2(')):
    source = read(name)
    start = source.index('\n' + function)
    assert 'cmd->lazy.code = false;' in source[start:source.index('\n}', start)], function
assert 'getenv("TVK_LAZY_FLUSH")' in read('tvk_cmd_buffer.c')
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp,'test.c').write_text(program,encoding='utf8')
    subprocess.run([cc,'-std=c11','-D_CRT_SECURE_NO_WARNINGS','-Wall','-Werror','test.c','-o','test.exe'],cwd=tmp,check=True)
    subprocess.run([Path(tmp,'test.exe')],check=True)
print('lazy flush: PASS')

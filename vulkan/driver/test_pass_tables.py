"""Check descriptor invalidations at pass boundaries with real draw helpers."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
source = (here/'tvk_cmd_draw.c').read_text(encoding='utf8')
start = source.index('   memset(&cmd->gfx.rp, 0,')
program = """
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
struct tvk_cmd_buffer {
    struct { struct { bool active,reuse_tables,tables_flushed; } rp; } gfx;
    struct { bool on,code,tables; } lazy;
    unsigned words;
};
enum { S3D=3,NV50_3D_TIC_FLUSH=4,NV50_3D_TSC_FLUSH=5 };
static void tvk_cmd_1(struct tvk_cmd_buffer *cmd,unsigned sub,unsigned method,unsigned v) {
    assert(sub==3 && method==4+(cmd->words%2) && !v);
    cmd->words++;
}
static void begin(struct tvk_cmd_buffer *cmd) {
""" + source[start:source.index('   cmd->gfx.rp.area',start)] + "}\n" + source[
    source.index('static void\ntvk_flush_tables'):source.index('static bool\ntvk_flush_gfx')] + """
static void test_every_pass_flushes_before_the_first_sample(unsigned on) {
    struct tvk_cmd_buffer cmd={0};
    for(unsigned pass=0;pass<7;pass++) {
        begin(&cmd);
        unsigned n=cmd.words;
        for(unsigned i=0;i<17;i++) {
            tvk_flush_tables(&cmd);
            assert(cmd.words==n+2*(on?1:i+1));
        }
    }
    cmd.gfx.rp.active=false;
    unsigned n=cmd.words;
    tvk_flush_tables(&cmd); tvk_flush_tables(&cmd);
    assert(cmd.words==n+4);
}
int main(int argc,char **argv) {
    assert(argc==2); test_every_pass_flushes_before_the_first_sample(atoi(argv[1])); return 0;
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp,'test.c').write_text(program,encoding='utf8')
    subprocess.run([cc,'-std=c11','-D_CRT_SECURE_NO_WARNINGS','-Wall','-Werror','test.c','-o','test.exe'],cwd=tmp,check=True)
    for value in ('0','1','yes','10'):
        subprocess.run([Path(tmp,'test.exe'),str(int(value=='1'))],env=dict(os.environ,TVK_PASS_TABLES=value),check=True)

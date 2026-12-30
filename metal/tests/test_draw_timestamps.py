"""Exercise the watch-only query allocation with a counting Vulkan stub."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class Watch(unittest.TestCase):
    def test_disabled_timestamps_never_allocate_or_reset_a_query_pool(self):
        here = Path(__file__).resolve().parent
        s = (here.parent / 'TVKMetal.m').read_text(encoding='utf8')
        start = s.index('#ifdef TVK_WATCH', s.index('@"Vulkan command allocation"'))
        block = s[start:s.index('#endif', start)+6]
        program = """
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#define TVK_WATCH 1
#define VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO 1
#define VK_QUERY_TYPE_TIMESTAMP 2
typedef struct { unsigned sType,queryType,queryCount; } VkQueryPoolCreateInfo;
static unsigned creates,resets;
static int vkCreateQueryPool(int gpu,VkQueryPoolCreateInfo *info,void *allocator,int *pool){
    assert(gpu && !allocator && info->queryCount==255);
    *pool=++creates;
    return 0;
}
static void vkCmdResetQueryPool(int cb,int pool,int first,int count){
    assert(cb && pool && !first && count==255);
    resets++;
}
int main(int argc,char **argv){
    int watchPool=0,gpu=1,cb=1;
""" + block + """
    assert(argc==2 && creates==(unsigned)atoi(argv[1]) && creates==resets);
    assert((watchPool!=0)==(creates!=0));
    return 0;
}
"""
        cc = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
        with tempfile.TemporaryDirectory(dir=here) as folder:
            exe = Path(folder)/'test.exe'
            Path(folder,'test.c').write_text(program,encoding='utf8')
            env = dict(os.environ,TMP=folder,TEMP=folder)
            subprocess.run([cc,'-std=c11','-D_CRT_SECURE_NO_WARNINGS','-Wall','-Werror',
                            'test.c','-o',exe],cwd=folder,env=env,check=True)
            for flag in (None,'0','yes','10','1'):
                env.pop('TVK_NO_DRAW_TIMESTAMPS',None)
                if flag is not None:
                    env['TVK_NO_DRAW_TIMESTAMPS']=flag
                subprocess.run([exe,'0' if flag=='1' else '1'],cwd=folder,env=env,check=True)


if __name__ == '__main__':
    unittest.main()

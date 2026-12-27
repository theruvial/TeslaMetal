"""Native test of loader refusal, SPIR-V framing and both independent image checks."""
from pathlib import Path
import tempfile, subprocess, os, json
import shaders

root = Path(__file__).resolve().parents[1]
cc = Path(os.getenv('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
assert (root/'vulkan-tests/shaders.h').read_text() == shaders.header()
for fragment in [False,True]:
    words = shaders.assemble(fragment)
    i = 5
    while i < len(words):
        size = words[i] >> 16
        assert size and i + size <= len(words)
        i += size

with tempfile.TemporaryDirectory(dir=root/'vulkan-tests') as d:
    tmp = Path(d)
    env = dict(os.environ,TMP=d,TEMP=d)
    def build(name,*files):
        exe = tmp/(name+'.exe')
        subprocess.run([cc,'-std=c11','-O1','-Wall','-Wextra','-Werror','-D_CRT_SECURE_NO_WARNINGS',
                        '-I'+d,'-I'+str(root/'mesa/include'),'-I'+str(root/'window'),
                        '-I'+str(root/'vulkan-tests'),*files,'-o',exe],cwd=d,env=env,check=True)
        return exe
    (tmp/'dlfcn.h').write_text("""
#define RTLD_NOW 2
#define RTLD_LOCAL 0
static void *dlopen(const char *p,int n){(void)p;(void)n;return 0;}
static const char *dlerror(void){return "offline";}
static void *dlsym(void *p,const char *s){(void)p;(void)s;return 0;}
""")
    (tmp/'unistd.h').write_text('')
    exe=build('loader',root/'vulkan-tests/run.c')
    result=subprocess.run([exe],cwd=d,capture_output=True)
    assert result.returncode==1 and json.loads(result.stdout)['operation']=='dlopen'
    (tmp/'frame_test.c').write_text("""
#include "reference.h"
#include "frame.h"
#include <assert.h>
int main(void) {
    static uint32_t rgba[PIXELS];
    static uint8_t dst[256*1088];
    assert(copy_pattern(0)==0x31415926);
    for(int i=0;i<PIXELS;++i) {
        assert(expected_pixel(i,0)==0xffff0000);
        rgba[i]=expected_pixel(i,1);
    }
    assert(!tvk_copy_frame((void*)rgba,sizeof rgba-1,dst,1088,sizeof dst));
    assert(!tvk_copy_frame((void*)rgba,sizeof rgba,dst,1023,sizeof dst));
    assert(!tvk_copy_frame((void*)rgba,sizeof rgba,dst,1088,sizeof dst-1));
    assert(tvk_copy_frame((void*)rgba,sizeof rgba,dst,1088,sizeof dst));
    assert(tvk_verify_frame(dst,1088,sizeof dst));
    dst[255*1088+1023]^=1;
    assert(!tvk_verify_frame(dst,1088,sizeof dst));
}
""")
    subprocess.run([build('frame',tmp/'frame_test.c',root/'window/frame.c')],cwd=d,check=True)
print('Passed shader regeneration, instruction sizes, missing ICD refusal, frame stride and corruption tests')

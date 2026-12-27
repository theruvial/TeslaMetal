"""Cross-compile public probes. Exercise C pixel masks against independent host fixtures."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

import words

base = Path(__file__).resolve().parent
root = base.parent
tools = Path(os.getenv('CLANG_BIN', 'C:/Program Files/LLVM/bin'))
assert (base/'words.h').read_text() == words.header()
for name in ('attribute_vs', 'uniform_vs', 'color_fs', 'texture_fs'):
    spirv = words.module(name)
    i = 5
    ops = []
    while i < len(spirv):
        n = spirv[i] >> 16
        assert n > 0
        ops.append(spirv[i] & 65535)
        i += n
    assert i == len(spirv) and ops[0:3] == [17, 14, 15] and ops[-2:] == [253, 56]
    assert (87 in ops) == (name == 'texture_fs')
    assert (65 in ops) == (name == 'uniform_vs')

with tempfile.TemporaryDirectory(dir=base) as folder:
    d = Path(folder)
    env = dict(os.environ, TEMP=folder, TMP=folder)
    (d/'mach').mkdir()
    (d/'mach/mach.h').write_text("""
typedef struct { unsigned long long resident_size; } mach_task_basic_info_data_t;
typedef unsigned mach_msg_type_number_t;
typedef int *task_info_t;
#define MACH_TASK_BASIC_INFO_COUNT 1
#define MACH_TASK_BASIC_INFO 1
#define KERN_SUCCESS 0
int mach_task_self(void);
int task_info(int,int,task_info_t,mach_msg_type_number_t*);
""")
    common = [tools/'clang.exe', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
              '-I'+folder, '-I'+str(root/'mesa/include')]
    args = [*common, '-target', 'x86_64-apple-macos12', '-march=core2', '-ffreestanding',
            '-I'+str(root/'build-tools/standins'), '-c', base/'run.c', '-o', 'run.o']
    subprocess.run(args, cwd=d, env=env, check=True)
    symbols = subprocess.check_output([tools/'llvm-nm.exe', 'run.o'], cwd=d, text=True)
    assert all((s+'\n') in symbols for s in ['_main', '_dlopen', '_dlsym', '_task_info'])
    assert 'U _vk' not in symbols and 'U _tvk' not in symbols
    (d/'unistd.h').write_text('')
    (d/'dlfcn.h').write_text("""
#define RTLD_NOW 2
#define RTLD_LOCAL 0
static void *dlopen(const char *p,int n){(void)p;(void)n;return 0;}
static const char *dlerror(void){return "offline";}
static void *dlsym(void *p,const char *s){(void)p;(void)s;return 0;}
""")
    (d/'mach_stub.c').write_text("""
#include <mach/mach.h>
int mach_task_self(void){return 0;}
int task_info(int a,int b,task_info_t p,mach_msg_type_number_t *n){
    (void)a;(void)b;(void)p;(void)n;return -1;
}
""")
    subprocess.run([*common,base/'run.c','mach_stub.c','-o','cli.exe'],cwd=d,env=env,check=True)
    for risk, names in [('low','large attributes blend repeat pair'), ('medium','uniform indexed'),
                        ('high','tiled image-copy depth texture')]:
        for name in names.split():
            p = subprocess.run([d/'cli.exe',name],cwd=d,capture_output=True)
            row = json.loads(p.stdout)
            assert p.returncode == 1 and row['test']==name and row['loss_risk']==risk
            assert row['operation']=='dlopen' and row['ok'] is False
    assert subprocess.run([d/'cli.exe','dep'],cwd=d).returncode == 2
    (d/'verify.c').write_text("""
#include "reference.h"
#include <assert.h>
#include <string.h>
static uint32_t out[640*480];
int main(void) {
    for(int i=0;i<COUNT;++i) {
        int big=i==LARGE || i==IMAGE_COPY;
        unsigned first=0, w=big?640:256, h=big?480:256, n=w*h;
        for (unsigned a=0;a<n;++a) {
            float x=(a%w+.5f)/w;
            float y=(a/w+.5f)/h;
            unsigned char rgba[]={0,0,255,255};
            if (x<.5f) {
                rgba[0]=255; rgba[2]=0;
                if(i==ATTR){rgba[0]=(x*2+y>1)*255;rgba[1]=255-rgba[0];rgba[2]=255;}
                if(i==BLEND){rgba[0]=255/3;rgba[2]=255-255/3;}
                if(i==UNIFORM) rgba[1]=255;
            } else if (i==DEPTH) {rgba[1]=255;rgba[2]=0;}
            if(i==TEXTURE) {
                unsigned a=x*2,b=y*2;
                rgba[0]=(a==b)*255;rgba[1]=a*255;rgba[2]=b*255;
            }
            memcpy(out+a,rgba,4);
        }
        assert(compare(i,0,out,&first)==0);
        if(i==PAIR || i==REPEAT) assert(compare(i,1,out,&first)==n/2);
        out[n-1]^=1;
        assert(compare(i,0,out,&first)==1 && first==n-1);
    }
}
""")
    subprocess.run([*common, '-I'+str(base), 'verify.c', '-o', 'verify.exe'], cwd=d, env=env, check=True)
    subprocess.run([d/'verify.exe'],cwd=d,check=True)
print('Passed features Mach-O compile and imports, SPIR-V framing, CLI refusal, masks, stale frames and corruption.')

"""Compile the AppKit program, check public imports and test actual cube math on the host."""
from pathlib import Path
import os
import subprocess
import tempfile
import shaders

here=Path(__file__).resolve().parent
root=here.parent
bin=Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))
cc=bin/'clang.exe'
assert (here/'shaders.h').read_bytes()==shaders.header().encode()
# Uniform storage is 2. The identically named decoration is 26. Decode
# the SPIR-V binary directly, independent of the generator's enum tables.
for vertex in [False,True]:
    words=shaders.assemble(vertex)
    i=5
    variables=[]
    while i<len(words):
        n,op=divmod(words[i],65536)
        assert n and i+n<=len(words)
        if op==32:  # OpTypePointer
            assert words[i+2] in (1,2,3)
        if op==59:  # OpVariable
            variables.append(words[i+3])
        i+=n
    assert sorted(variables)==([1,1,2,3,3] if vertex else [1,3])
with tempfile.TemporaryDirectory(dir=here) as d:
    tmp=Path(d)
    env=dict(os.environ,TMP=d,TEMP=d)
    def run(*args):
        return subprocess.check_output(args,cwd=d,env=env)
    # Only the Foundation/AppKit/QuartzCore section. POSIX comes from the Mesa stubs.
    (tmp/'appkit.h').write_text((root/'window/standins.h').read_text().split('/* Foundation,')[1].split('*/',1)[1])
    run(cc,'-std=c11','-target','x86_64-apple-macos12','-ffreestanding','-fobjc-arc',
        '-Wall','-Wextra','-Werror','-O2','-DLIVE_OFFLINE','-I'+d,
        '-I'+str(root/'mesa/include'),'-I'+str(root/'build-tools/standins'),
        '-c',here/'main.m','-o','live.o')
    nm=run(bin/'llvm-nm.exe','-u','live.o')
    assert b'_dlsym' in nm and b'_vk' not in nm and b'Metal' not in nm and b'IOConnect' not in nm
    (tmp/'test.c').write_text("""
#include "cube.h"
#include <assert.h>
int main(void) {
    struct options o;
    assert(options(&o,1,NULL) && o.w==640 && o.h==480);
    assert(o.fps==60 && o.seconds==10 && !o.soak && !o.resize);
    assert(options(&o,5,(char*[]){NULL,"--resize-test","--fps","0","--soak"}));
    assert(o.fps==0 && o.seconds==3600 && o.soak && o.resize);
    assert(options(&o,6,(char*[]){NULL,"--seconds","50","--soak","--fps","30"}));
    assert(o.fps==30 && o.seconds==50 && o.soak);
    assert(!options(&o,3,(char*[]){NULL,"--fps","-1"}));
    assert(!options(&o,3,(char*[]){NULL,"--fps","60.5"}));
    assert(!options(&o,3,(char*[]){NULL,"--fps","12345678901234567890"}));
    assert(!options(&o,2,(char*[]){NULL,"--fps"}));
    double due=0;
    for(int i=0;i<120;i++) due=next_frame(due,due+.011,60);
    assert(fabs(due-2)<1e-8);
    assert(next_frame(2,2.4,60)==2.4 && next_frame(2,2.001,0)==2.001);
    due=10;
    assert(!sample_due(9.999,&due) && sample_due(10,&due) && !sample_due(10.02,&due));
    assert(sample_due(20.01,&due) && sample_due(42,&due) && due==50);
    assert(N_RESIZES>=3);
    for (unsigned i=1;i<N_RESIZES;i++)
        assert(script[i].w!=script[i-1].w && script[i].h!=script[i-1].h);
    assert(!options(&o,3,(char*[]){NULL,"--size","1x0"}));
    assert(!options(&o,3,(char*[]){NULL,"--seconds","nan"}));
    assert(options(&o,7,(char*[]){NULL,"--seconds",".5","--capture","a","--size","320x600"}));
    assert(o.w==320 && o.h==600 && o.seconds==.5 && !strcmp(o.capture,"a"));
    struct scene s;
    geometry(&s);
    int corners[8]={0};
    for(int i=0;i<24;i++) {
        float *p=s.vertices[i].p;
        corners[(p[0]>0)+2*(p[1]>0)+4*(p[2]>0)]++;
    }
    for(int i=0;i<8;i++) assert(corners[i]==3);
    for(int i=0;i<36;i+=3) {
        float ab=0,bc=0,ac=0;
        for(int j=0;j<3;j++) {
            assert(s.indices[i+j]<24);
            float x=s.vertices[s.indices[i]].p[j], y=s.vertices[s.indices[i+1]].p[j];
            float z=s.vertices[s.indices[i+2]].p[j];
            ab+=(x-y)*(x-y);bc+=(y-z)*(y-z);ac+=(x-z)*(x-z);
        }
        assert(ab*bc*ac==128);
    }
    for(int t=0;t<150;t++) {
        float m[16];
        camera(m,o.w,o.h,t*.1f);
        for(int i=0;i<24;i++) {
            float *p=s.vertices[i].p;
            double norm=0;
            for(int k=0;k<3;k++) {
                float x=m[12+k];
                for(int j=0;j<3;j++) x+=m[j*4+k]*p[j];
                assert(x<1 && x>(k==2?0:-1));
                x=k==2?(x-.5f)*4:2*x*(k?600.f/320:1);
                norm+=x*x;
            }
            assert(fabs(norm-3)<1e-5);
        }
    }
}
""")
    run(cc,'-std=c11','-I'+str(here),'test.c','-o','test.exe')
    run(tmp/'test.exe')
    # Exercise actual timing arithmetic and report serialization with a
    # synthetic clock. Verify detailed and legacy pipe payloads separately.
    import json
    app = (here/'main.m').read_text()
    loop = (here/'loop.inc').read_text()
    # Simulate the actual run loop. Replace only the Objective-C calls and
    # system clock. An incorrect extent or missing present must abort a run.
    body=loop[loop.index("        double epoch="):loop.index("        REQUIRE(!opt.capture")]
    body=body[:body.index("                for (int i=0;i<32")] + body[body.index("                now=CACurrentMediaTime();"):]
    head='block:^(NSTimer *timer) {'
    start=body.index('        NSTimer *drag=')
    stop=body.index('forMode:NSEventTrackingRunLoopMode];',start)
    tick=body[body.index(head,start)+len(head):body.index('}];',start)]
    tick=tick.replace('(void)timer;','').replace('window.isVisible','1')
    body=body[:start]+body[stop+len('forMode:NSEventTrackingRunLoopMode];'):]
    body=body.replace('[drag invalidate];','')
    body=body.replace("@autoreleasepool","").replace("window.isVisible","1")
    (tmp/'drag.c').write_text('''
#include <assert.h>
static struct { int swap; int width; } t;
static struct { unsigned frames,dragged; } stats;
static int window_width=640, resizes_fail;
static int resize(void) { if(resizes_fail) return 0; t.swap=1; t.width=window_width; return 1; }
/* As frame() does: an outdated swapchain is dropped and nothing is shown. */
static void frame(double epoch) {
    (void)epoch;
    if (t.width!=window_width) { t.swap=0; return; }
    stats.frames++;
}
static void drag_tick(double epoch) {''' + tick + '''}
int main(void) {
    resize();
    for (int i=1;i<=50;i++) { window_width=640+i; drag_tick(0); assert(stats.frames==(unsigned)i); }
    assert(stats.dragged==50);
    /* No swapchain can be made (empty window): nothing is counted. */
    t.swap=0; resizes_fail=1; drag_tick(0);
    assert(stats.frames==50 && stats.dragged==50);
}
''')
    run(cc,'-std=c11','drag.c','-o','drag.exe')
    run(tmp/'drag.exe')
    body=body.replace("[window setContentSize:NSMakeSize(size.w,size.h)]","requested=size")
    body=body.replace("[app updateWindows];","").replace("[CATransaction flush];","")
    (tmp/'run.c').write_text("""
#include "cube.h"
#include <stdio.h>
static struct dimensions requested;
static struct { int swap; struct { unsigned width,height; } size; unsigned count; } t;
static struct { unsigned frames,resizes; double throttle,elapsed; unsigned long long initial; } stats;
static double elapsed;
static int fault;
static unsigned long long resident(void) { return 1234567; }
static void usleep(unsigned n) { elapsed+=n/1e6; }
static double CACurrentMediaTime(void) { return elapsed; }
static void frame(double epoch) { elapsed+=.005; if(fault!=2 || !stats.frames) stats.frames++; }
static int resize(void) {
    t.swap=1;
    t.size.width=requested.w+(fault==1);
    t.size.height=requested.h;
    t.count=2;
    return 1;
}
#define REQUIRE(x,y) do { if (!(x)) return 1; } while (0)
int main(int argc,char **argv) {
    fault=atoi(argv[1]);
    struct options opt;
    REQUIRE(options(&opt,argc-1,argv+1),"options");
    requested=(struct dimensions){opt.w,opt.h};
    resize();
""" + body + """
    return 0;
}
""")
    run(cc,'-std=c11','-I'+str(here),'run.c','-o','run.exe')
    rows=[json.loads(row) for row in run(tmp/'run.exe','0','--resize-test','--soak','--seconds','20').splitlines()]
    assert [(r['width'],r['height'],r['frame']) for r in rows[:4]]==[(320,240,2),(640,480,3),(384,288,4),(512,384,5)]
    assert len(rows)==6
    for n,row in enumerate(rows[4:],1):
        assert row['rss_bytes']==1234567 and abs(row['soak_s']-10*n)<.01
        assert abs(row['frames']-600*n)<=1
    for fault in ('1','2'):
        assert subprocess.run([tmp/'run.exe',fault,'--resize-test'],cwd=d).returncode==1
    layer = (root/'driver/tvk_layer.m').read_text()
    (tmp/'timing.c').write_text("""
#include <stdint.h>
#include <stdio.h>
static unsigned long long resident(void) { return 123; }
static int present_quad;
static const char *present_name="copy";
""" + app[app.index('static struct {'):app.index('static unsigned long long resident')] +
        app[app.index('static void report('):app.index('static void fail(',app.index('static void report('))] +
        """
int main(void) {
    double start=0,a=.125,b=.375,c=.875,endTime=1.875;
    uint64_t ns[5];
""" + layer[layer.index('ns[0] = (b-a)'):layer.index('return VK_SUCCESS;',layer.index('ns[0] = (b-a)'))] +
        # Pace and commit are timed where the surface is handed over.
        """
    double ready=b, *ended=&endTime;
""" + layer[layer.index('ns[3] = (c-ready)'):layer.index('return VK_SUCCESS;',layer.index('ns[3] = (c-ready)'))] +
        """
    double e=2, d=0;
    stats.fps_limit=60; stats.resizes=4; stats.throttle=.25;
    for (int sampled=40; sampled>=16; sampled-=24) {
        stats.frames++;
        stats.elapsed+=2;
""" + loop[loop.index('stats.present_total+='):loop.index('if (opt.capture) {',loop.index('stats.present_total+='))] +
        """
        report(NULL,0,0);
    }
}
""")
    run(cc,'-std=c11','timing.c','-o','timing.exe')
    rows=[json.loads(row) for row in run(tmp/'timing.exe').splitlines()]
    assert len(rows)==2
    for n, row in enumerate(rows,1):
        assert row['resizes']==4 and row['fps_limit']==60 and row['throttle_ms']==250
        assert row['detail_samples']==1 and row['copy_samples']==n
        assert row['prepare_ms']==125 and row['pace_ms']==500 and row['commit_ms']==1000
        assert row['copy_ms']==250*n and row['present_ms']==1625*n
        assert row['present_total_ms']==2000*n and row['fps']==.5
    (tmp/'pixels.c').write_text("""
#include "tvk_pixels.h"
#include <assert.h>
#include <string.h>
int main(void) {
    uint8_t src[8200],dst[8200],ref[8200];
    for (int i=0;i<8200;i++) src[i]=(uint8_t)(i*41+23);
    for (int w=1;w<=641;w++) {
        memset(dst,0x23,sizeof(dst));
        memset(ref,0x23,sizeof(ref));
        int pitch=w*4+5,stride=w*4+11;
        for (int y=0;y<3;y++) for (int x=0;x<w;x++) {
            int i=1+y*pitch+4*x, j=3+y*stride+4*x;
            for (int k=0;k<3;k++) ref[j+k]=src[i+2-k];
            ref[j+3]=255;
        }
        assert(tvk_copy_opaque(dst+3,stride,3*stride,src+1,pitch,w,3));
        assert(!memcmp(dst,ref,sizeof(dst)));
    }
}
""")
    for flag in ('-mno-ssse3','-mssse3'):
        run(cc,'-std=c11','-O2',flag,'-I'+str(root/'driver'),'pixels.c','-o','pixels.exe')
        run(tmp/'pixels.exe')
    # The quad probe's checker, against memory filled here without its code.
    (tmp/'probe.c').write_text(r"""
    #include "probe_check.h"
    #include <assert.h>
    #include <string.h>
    enum { W=331, H=197, PITCH=1536, BYTES=PITCH*200+64, ROUND=3 };
    static uint8_t m[BYTES];
    static void right(void) {
        memset(m,0xa5,sizeof m);
        for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
            uint8_t *p=m+y*PITCH+4*x;
            p[2]=(uint8_t)(x+33); p[1]=(uint8_t)(y*3+104);
            p[0]=(uint8_t)(((x>>8)|(y>>8<<4))^55); p[3]=(uint8_t)(x+5*y+51);
        }
    }
    static int ok(void) { char why[200]; return probe_matches(m,BYTES,PITCH,W,H,ROUND,why,sizeof why); }
    int main(void) {
        right(); assert(ok());
        right(); uint8_t t=m[4]; m[4]=m[6]; m[6]=t; assert(!ok());              /* red and blue swapped */
        right(); for (unsigned i=0;i<4*W;i++) { t=m[i]; m[i]=m[(H-1)*PITCH+i]; m[(H-1)*PITCH+i]=t; } assert(!ok());
        right(); m[4*W]=0; assert(!ok());                                        /* row padding */
        right(); m[H*PITCH]=0; assert(!ok());                                    /* spare row */
        right(); m[BYTES-1]=0; assert(!ok());                                    /* end of allocation */
        right(); m[100*PITCH+400]=0xa5; m[100*PITCH+401]=0xa5; assert(!ok());    /* never written */
        memset(m,0xa5,sizeof m); assert(!ok());
        return 0;
    }
    """)
    run(cc,'-std=c11','-I'+str(root/'big'),'probe.c','-o','probe.exe')
    run(tmp/'probe.exe')
print('Passed legacy and detailed timing JSON, unaligned scalar and SSSE3 conversion.')
print('Passed cube geometry, CLI, projection, shader regeneration, Mach-O compilation and imports')

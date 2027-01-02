/* Offline MMIO stand-in for the real allocator, ring and display copy.
 * Check the pictures' page entries at PUT, then retire the fence on a later poll.
 * SPDX-License-Identifier: MIT */
#include "tvk_hw.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct gpu g;
static uint32_t arena[0x300000/4], ctrl, get, puts_seen, waits, slot, source, tile;
static uint64_t ticks;
static unsigned reads, plain, trap;
static uint32_t load(void *p, uint32_t a) {
    (void)p;
    assert(a >= GPU_BASE && a-GPU_BASE < sizeof arena && !(a&3));
    return arena[(a-GPU_BASE)/4];
}
static void store(void *p, uint32_t a, uint32_t v) {
    (void)load(p,a);
    arena[(a-GPU_BASE)/4] = v;
}
static void zeros(void *p, uint32_t a, uint32_t n) {
    (void)p;
    if (a < GPU_USER + 2*GPU_FULL_PT && a + n <= GPU_BASE + sizeof arena)
        memset(&arena[(a-GPU_BASE)/4],0,n);
    else assert(a < g.limit && n <= g.limit-a);
}
static uint32_t read_reg(void *p,uint32_t a) {
    (void)p;
    ++reads;
    switch(a) {
    case 0x400100: return trap;
    case 0x400108: return trap==0x200000 ? 2 : 0; /* a memory trap, which a restart may clear */
    case 0x200: return 0x201100;
    case 0x2604: return 0x80000000u | ((GPU_INST+0x4200)>>8);
    case 0x400500: return ctrl;
    case 0xc02088: return get;
    default: return 0;
    }
}
static void check_leaves(void) {
    const unsigned end = 0x1000000 + 4*0x640000;
    for(unsigned va=0x10000;va<=end;va+=4096) {
        uint32_t at=GPU_USER+(va/4096)*8;
        int mapped=va>=0x1000000 && va<end; /* never the boot picture at 0x10000 */
        assert(load(0,at)==(mapped ? GPU_PHYS+va+0x31 : 0));
        assert(load(0,at+4)==(mapped ? 0x7000 : 0));
    }
}
static void write_reg(void *p,uint32_t a,uint32_t v) {
    (void)p;
    if(a==0x400500) ctrl=v;
    if(a!=0xc0208c) return;
    ++puts_seen;
    if(plain) return;
    check_leaves();
    if (g.share.mode) {
        assert(load(0,GPU_IB+get*8)==GPU_PUSH && load(0,GPU_IB+get*8+4)==128*256);
        get=(get+1)&1023;
    }
    assert(v==((get+2)&1023));
    uint32_t at=load(0,GPU_IB+get*8), stop=at+(load(0,GPU_IB+get*8+4)>>8);
    assert(at>=GPU_PUSH+156 && stop<=GPU_PUSH+4096);
    unsigned blits=0, serial=0;
    uint32_t m[0x900/4]={0};
    while(at<stop) {
        uint32_t h=load(0,at), count=h>>18, sub=(h>>13)&7, reg=h&8191;
        at+=4;
        assert(count && at+count*4<=stop);
        if(sub==3 && reg==0x110) ++serial;
        else if(sub==4) {
            for(unsigned j=0;j<count;j++) {
                assert(reg<sizeof m);
                m[reg/4]=load(0,at+j*4);
                if(reg==0x8dc) {
#define R(x) m[(x)/4]
                    assert(R(0x2ac)==3 && R(0x26c)==1 && !R(0x290) && !R(0x29c));
                    assert(R(0x200)==0xcf && R(0x230)==0xcf && !R(0x204) && !R(0x234));
                    assert(R(0x208)==0x30 && R(0x238)==tile);
                    assert(R(0x218)==2048 && R(0x248)==1280);
                    assert(R(0x21c)==800 && R(0x24c)==800 && !R(0x220) && !R(0x250));
                    assert(R(0x254)==source);
                    assert(R(0x224)==0x1000000+slot*0x640000);
                    assert(R(0x8b8)==1280 && R(0x8bc)==800 && R(0x8c4)==1 && R(0x8cc)==1);
                    ++blits;
                }
                reg+=4;
            }
        }
        at+=count*4;
    }
    assert(blits==1 && serial==2);
}
static uint64_t clock_ns(void *p){(void)p;return ticks;}
static void delay(void *p,uint32_t us) {
    (void)p;
    ticks+=us*1000;
    if(plain) { ticks+=100000000; return; } /* nothing moves: let the watchdog come soon */
    assert(puts_seen);
    check_leaves();
    if(++waits==2) {
        get=g.s.put;
        store(0,GPU_SEM,load(0,GPU_PUSH+148));
    }
}
int gpu_flush(struct gpu *d){(void)d;return 0;}
int gpu_wait(struct gpu *d,uint32_t a,uint32_t mask,uint32_t expected){
    return (rd(d,a)&mask)!=expected;
}
static unsigned restarts;
int gpu_restart(struct gpu *d,uint64_t ref){assert(ref);++restarts;d->s.lost=0;return 0;}
int gpu_drain_beside(struct gpu *d){(void)d;return 0;} /* one channel here */
unsigned gpu_turn(struct gpu *d,unsigned role){(void)d;(void)role;assert(0);return 0;}
static void test_present(unsigned place,int scatter) {
    memset(&g,0,sizeof g);
    g.io=(struct gpu_io){0,read_reg,write_reg,load,store,zeros,clock_ns,delay,0};
    g.limit=GPU_SHORT_END;
    g.core.system_limit=1u<<24;
    g.core.object_count=1;
    g.s.level=3;
    assert(!gpu_show_enable(&g) && g.show_slots==4 && gpu_show_enable(&g));
    assert(!gpu_vm(&g));
    store(0,GPU_SEM,0); /* channel creation clears the fence page */
    g.s.up=g.s.bound=1; g.ref=1; g.s.active=65537;
    g.binding_count=2;
    g.bindings[0]=(struct tvk_engine_object){0xbeef502d,TVK_CLASS_2D};
    g.bindings[1]=(struct tvk_engine_object){0xbeef5097,TVK_CLASS_3D};
    ctrl=0x10001;
    get=g.s.put=1023; puts_seen=waits=0;
    tile=scatter?0x40:0x30; slot=place;
    uint64_t cookie,va;
    unsigned size=5120*(scatter?832:800);
    g.scatter_mode=scatter?2:0;
    assert(!gpu_alloc(&g,65537,size,4096,TVK_DOMAIN_VRAM,0x70,0,&cookie,&va));
    source=(unsigned)va;
    struct tvk_object *o=g.objects;
    o->size=size; o->gpu_va=va; o->domain=TVK_DOMAIN_VRAM; o->kind=0x70; o->used=o->open=1;
#define SHOW(s) gpu_show(&g,s,tile,slot)
    assert(SHOW(0x10000) && SHOW(0x1000000) && SHOW(va+256) && SHOW(va+(1ull<<32)));
    o->client=1; assert(SHOW(va)); o->client=0;
    o->size--; assert(SHOW(va)); o->size++;
    o->open=0; assert(SHOW(va)); o->open=1;
    g.pending=7; assert(SHOW(va)); g.pending=0;
    assert(gpu_show(&g,va,tile,4));
    assert(!puts_seen); check_leaves();
    assert(!SHOW(va) && puts_seen==1 && waits==2 && get==1);
    g.share.mode=1; g.first=1; waits=0;
    assert(!SHOW(va) && puts_seen==2 && waits==2 && get==4 && !g.first);
    assert(!g.pending && !g.s.submitted && !g.s.completed && !g.s.lost);
    check_leaves();
}
static void test_window_is_in_reach_and_screen_pictures_stay_out(void) {
    memset(&g,0,sizeof g);
    g.io=(struct gpu_io){0,read_reg,write_reg,load,store,zeros,clock_ns,delay,0};
    g.limit=GPU_SHORT_END; g.core.system_limit=1u<<24; g.s.level=3;
    assert(!gpu_vm(&g) && gpu_vm_end(&g)==GPU_SYS+(1u<<24));
    g.core.move_images=1;
    assert(!gpu_vm(&g) && gpu_vm_end(&g)==GPU_MOVE_END);
    g.s.up=g.s.bound=1; g.ref=1; g.s.active=65537; ctrl=0x10001; get=g.s.put=0;
    store(0,GPU_SEM,0);
    uint64_t c,va;
    assert(!gpu_alloc(&g,65537,65536,4096,TVK_DOMAIN_VRAM,0x70,0,&c,&va));
    assert(va>=GPU_MOVE_BASE && va+65536<=gpu_vm_end(&g));
    assert(!gpu_alloc(&g,65537,5120*800,4096,TVK_DOMAIN_VRAM,0x70,0,&c,&va) && va<g.limit);
}
static void test_a_running_batch_costs_no_register_read_until_its_fence_or_a_millisecond(void) {
    const struct tvk_resolved_buffer b={GPU_USER+0x200000,TVK_ACCESS_READ};
    const struct tvk_resolved_push p={GPU_USER+0x200000,8};
    for(unsigned fault=0;fault<2;++fault) {
        memset(&g,0,sizeof g);
        g.io=(struct gpu_io){0,read_reg,write_reg,load,store,zeros,clock_ns,delay,0};
        g.limit=GPU_SHORT_END; g.s.level=3; g.s.up=g.s.bound=1; g.ref=1;
        get=0; trap=0; plain=1; ticks=5000000;
        store(0,GPU_SEM,0);
        assert(!gpu_submit(&g,1,1,&b,1,&p,1) && g.pending==1);
        reads=0;
        assert(!gpu_poll(&g) && g.pending && reads);       /* the first look is a full one */
        reads=0; ticks+=100000; trap=fault;
        assert(!gpu_poll(&g) && g.pending && !reads && !g.s.lost);
        ticks+=900000;
        if(fault) { assert(gpu_poll(&g)<0 && g.s.lost && g.s.reason==0x400100); break; }
        assert(!gpu_poll(&g) && g.pending && reads);
        ticks+=100000; reads=0;
        store(0,GPU_SEM,g.fence);                          /* the fence alone releases nothing */
        assert(!gpu_poll(&g) && g.pending && reads);
        get=g.s.put;
        assert(!gpu_drain(&g) && !g.s.lost);
    }
    plain=trap=0;
}
static void test_a_screen_copy_that_hangs_restarts_the_chip_and_is_still_reported(void) {
    memset(&g,0,sizeof g);
    g.io=(struct gpu_io){0,read_reg,write_reg,load,store,zeros,clock_ns,delay,0};
    g.limit=GPU_SHORT_END; g.core.system_limit=1u<<24; g.core.object_count=1; g.s.level=3;
    assert(!gpu_show_enable(&g) && !gpu_vm(&g));
    store(0,GPU_SEM,0);
    g.s.up=g.s.bound=1; g.ref=1; g.s.active=65537; g.recover=1;
    g.binding_count=2;
    g.bindings[0]=(struct tvk_engine_object){0xbeef502d,TVK_CLASS_2D};
    g.bindings[1]=(struct tvk_engine_object){0xbeef5097,TVK_CLASS_3D};
    ctrl=0x10001; get=g.s.put=0; plain=1; waits=2; puts_seen=0; tile=0x30; slot=0; /* the queue never takes it */
    uint64_t cookie,va;
    assert(!gpu_alloc(&g,65537,5120*800,4096,TVK_DOMAIN_VRAM,0x70,0,&cookie,&va));
    struct tvk_object *o=g.objects;
    o->size=5120*800; o->gpu_va=va; o->domain=TVK_DOMAIN_VRAM; o->kind=0x70; o->used=o->open=1;
    restarts=0;
    assert(gpu_show(&g,va,tile,slot)<0 && restarts==1 && !g.s.lost && g.resets==1);
    /* The desktop hears that it has to set things up again: no batch was there to fail. */
    assert(g.rebind==1 && gpu_show(&g,va,tile,slot)<0 && restarts==1);
    /* A fault that is there before the copy starts restarts the chip as well. */
    g.rebind=0; ticks+=100000000000ull; trap=0x200000; get=g.s.put=0;
    assert(gpu_show(&g,va,tile,slot)<0 && restarts==2 && g.rebind==1);
    /* So does a fence that no longer matches. */
    g.rebind=0; trap=0; store(0,GPU_SEM,g.fence+1);
    assert(gpu_show(&g,va,tile,slot)<0 && restarts==3);
    plain=0;
}
int main(void) {
    test_a_running_batch_costs_no_register_read_until_its_fence_or_a_millisecond();
    test_window_is_in_reach_and_screen_pictures_stay_out();
    test_a_screen_copy_that_hangs_restarts_the_chip_and_is_still_reported();
    test_present(0,0);
    test_present(2,1);
    test_present(1,0);
    puts("Display copy, ring wrap, ownership and VM checks passed");
}


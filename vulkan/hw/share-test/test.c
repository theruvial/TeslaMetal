/* Run the captured triangle through the real TVK1 core and an independent
 * fake decoder. All state is static to avoid large stack frames. */
#include "fake.h"
#include "dispatch.inc"
#include "fixture.inc"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"check %d failed: %s (lost %x)\n",__LINE__,#x,dev.s.reason); exit(1); } } while(0)
#define HEADER(q,op) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(q),0}
#define CALL(id,q,r) dispatch_request(&dev,&d,id,&q,sizeof(q),&r,sizeof(r))
unsigned invalidations,reads,regWrites,fifoResets,waits,deathAt,deathQueued;

enum { PINS=40 };
static struct gpu_system pinned[PINS];
static uint64_t dma[PINS];
static unsigned importer; /* whose own pages the next import takes */
static unsigned pins;
static struct gpu_system *wire(void *p,uint32_t n) {
    CHECK(p==&hw && n==4096 && pins<PINS);
    dma[pins]=0x201000000ull+pins*0x1000000ull;
    pinned[pins].dma=&dma[pins];
    return &pinned[pins++];
}
static struct gpu_system *import_page(void *p,uint64_t addr,uint32_t n) {
    if (dev.s.active!=d.owner[importer].id || addr!=0x10000) return NULL;
    return wire(p,n);
}
static int unwire(struct gpu_system *s) {
    CHECK(s && pins && !dev.pending);
    --pins;
    return 0;
}
static void setup(unsigned mode) {
    boot(3);
    memset(&d,0,sizeof d);
    importer=APP;

    hw.enabled=1;
    gpu_enable_system(&dev,1,wire,unwire);
    gpu_enable_import(&dev,import_page);
    CHECK(!gpu_share_enable(&dev,mode));
    CHECK(!enroll(&dev,&d,DESKTOP));
    CHECK(!enroll(&dev,&d,APP));
}
static int create(unsigned role,unsigned n,unsigned domain,struct tvk_buffer_reply *r) {
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=n,.align=65536,.domain=domain};
    return dispatch_request(&dev,&d,d.owner[role].id,&q,sizeof q,r,sizeof *r);
}
static uint32_t entry(unsigned role,uint32_t va) {
    return *phys(0x4100000+role*0x200000+8*(va>>12));
}
struct scene {
    struct tvk_bo bo[NRES+1];
    struct tvk_submit_req submit;
};
static struct scene scenes[2];
static void prepare(unsigned role) {
    struct scene *s=&scenes[role];
    memset(s,0,sizeof *s);
    unsigned id=d.owner[role].id;
    for (unsigned i=0;i<=NRES;i++) {
        struct tvk_buffer_reply r;
        CHECK(!create(role,(i==NRES?1:pages[i])*4096,TVK_DOMAIN_VRAM,&r));
        CHECK(r.gpu_va>=0x4400000);
        for (unsigned j=0;j<r.size;j+=4096) {
            unsigned a=(unsigned)r.gpu_va+j;
            CHECK(entry(role,a)==((GPU_PHYS+a)|0x31u));
            CHECK(!hw.owner[(a-CLIENT)/4096]);
            hw.owner[(a-CLIENT)/4096]=id;
        }
        s->bo[i].map=phys((unsigned)r.gpu_va);
        s->bo[i].offset=r.gpu_va;
        s->submit.buffers[i]=(struct tvk_submit_buffer){r.handle,3};
    }
    init_data(s->bo);
    struct tvk_channel_create_req q={.hdr=HEADER(q,CHANNEL_CREATE),.object_count=1,
        .objects={{0xbeef5097,TVK_CLASS_3D}}};
    struct tvk_channel_reply r;
    CHECK(!CALL(id,q,r));
    s->submit.hdr=(struct tvk_hdr)HEADER(s->submit,SUBMIT);
    s->submit.channel=r.channel;
    s->submit.buffer_count=NRES+1;
    s->submit.push_count=1;
    s->submit.pushes[0].buffer_index=NRES;
}
static void draw(unsigned role) {
    struct scene *s=&scenes[role];
    uint8_t *p=s->bo[NRES].map;
    size_t n=emit_setup(s->bo,p);
    n+=emit_clear(s->bo,p+n);
    n+=emit_draw(s->bo,p+n);
    CHECK(n<=4096);
    s->submit.pushes[0].length=n;
    struct tvk_submit_reply r;
    CHECK(!CALL(d.owner[role].id,s->submit,r));
    CHECK(dev.pending && hw.scheduled);
}
static void test_clients_draw_in_turn_and_never_map_each_others_pages(void) {
    setup(1);
    prepare(0);
    *phys(GPU_CTX+0x55000)=0x12345678;
    draw(0);
    unsigned before=invalidations;
    prepare(1);
    CHECK(invalidations==before+12); /* select, ten allocations, bind */
    CHECK(hw.draws==1);
    for (unsigned a=0x4400000;a<LIMIT;a+=4096) {
        unsigned owner=hw.owner[(a-CLIENT)/4096];
        for (unsigned i=0;i<2;i++)
            CHECK(!!entry(i,a)==(owner==d.owner[i].id));
    }
    for (unsigned i=0;i<2;i++) {
        CHECK(*phys(GPU_INST+0x200+i*BANK_BYTES)==0x4100003+i*BANK_BYTES);
        CHECK(entry(i,GPU_SEM+i*BANK_BYTES)==((GPU_PHYS+GPU_SEM+i*BANK_BYTES)|0x31u));
        CHECK(!entry(i,GPU_INST) && !entry(i,GPU_CTX));
    }
    draw(1);
    for (unsigned streak=0;streak<=8;streak++) {
        CHECK(gpu_yield_turn(1,1,streak)==(streak<8));
        CHECK(gpu_yield_turn(0,1,streak)==(streak==8));
        CHECK(!gpu_yield_turn(1,0,streak));
    }
    CHECK(hw.scheduled);
    CHECK(!gpu_sync(&dev));
    unsigned r0=reads,w0=hw.writes,wr=regWrites,wt=waits;
    uint64_t ns=hw.ns;
    CHECK(!gpu_select(&dev,d.owner[0].id));
    printf("register writes %u waits %u ",regWrites-wr,waits-wt);
    printf("switch reads %u writes including memory %u delay ns %llu\n",reads-r0,hw.writes-w0,(unsigned long long)(hw.ns-ns));
    draw(0);
    CHECK(hw.draws==2 && *phys(GPU_CTX+0x55000)==0x12345678);
    CHECK(!depart(&dev,&d,1)); /* other owner's batch in flight */
    CHECK(hw.draws==3 && !hw.scheduled);
    draw(0);
    CHECK(!depart(&dev,&d,0)); /* dies during own work */
    CHECK(hw.draws==4 && !dev.s.up);
}
static void test_app_death_drains_before_desktop_reuses_memory(void) {
    setup(1);
    prepare(0); prepare(1); draw(1);
    CHECK(!depart(&dev,&d,1) && hw.draws==1);
    draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==2);
    CHECK(!depart(&dev,&d,0));
}
static void test_a_hung_app_reports_loss_after_one_watchdog(void) {
    setup(1);
    prepare(0); prepare(1);
    hw.inject=STALL;
    draw(1);
    uint64_t start_ns=hw.ns;
    CHECK(select_owner(&dev,&d,d.owner[0].id)==TVK_E_DEVICE);
    CHECK(dev.s.lost && dev.s.active==d.owner[1].id && hw.ns-start_ns==1000000000ull);
}
static void test_one_hundred_app_generations_release_every_page(void) {
    setup(1);
    struct tvk_buffer_reply r;
    CHECK(!create(0,4096,TVK_DOMAIN_VRAM,&r));
    *phys((unsigned)r.gpu_va)=123;
    for (unsigned i=0;i<100;i++) {
        unsigned id=d.owner[1].id;
        struct tvk_buffer_reply a;
        CHECK(!create(1,4096,TVK_DOMAIN_GART,&a));
        CHECK(!*phys((unsigned)a.gpu_va));
        *phys((unsigned)a.gpu_va)=456;
        CHECK(!depart(&dev,&d,1));
        CHECK(!entry(1,(unsigned)a.gpu_va) && *phys((unsigned)r.gpu_va)==123);
        CHECK(!enroll(&dev,&d,1));
        CHECK(select_owner(&dev,&d,id)==TVK_E_NOENT);
    }
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0));
    for (unsigned i=0;i<ARRAY_N(dev.occupied);i++) CHECK(!dev.occupied[i]);
    for (unsigned i=0;i<1024;i++) CHECK(!dev.objects[i].used);
}
static void test_full_arena_and_object_limits_leave_desktop_room(void) {
    setup(1);
    struct tvk_buffer_reply r;
    /* The pool is the arena less three banks: 10 MiB here, a third of it
     * the app's, the rest the desktop's to fill. */
    CHECK(!create(1,3473408,TVK_DOMAIN_VRAM,&r));
    CHECK(create(1,4096,TVK_DOMAIN_GART,&r)==TVK_E_QUOTA);
    CHECK(!create(0,7012352,TVK_DOMAIN_VRAM,&r));
    CHECK(create(0,4096,TVK_DOMAIN_GART,&r)==TVK_E_NOMEM);
    CHECK(!depart(&dev,&d,0) && !depart(&dev,&d,1));
    setup(1);
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,.domain=TVK_DOMAIN_VRAM};
    for (unsigned i=0;i<512;i++) CHECK(!CALL(d.owner[1].id,q,r));
    CHECK(CALL(d.owner[1].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==1 && dev.share.held_objects==512);
    CHECK(!CALL(d.owner[0].id,q,r));
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0));
}
static void test_import_needs_mode_two_and_the_callers_page(void) {
    for (unsigned mode=1;mode<=2;mode++) {
        setup(mode);
        struct tvk_import_req q={.hdr=HEADER(q,IMPORT),.address=0x10000,.size=4096};
        struct tvk_buffer_reply r;
        unsigned id=d.owner[1].id;
        CHECK(!select_owner(&dev,&d,d.owner[0].id));
        CHECK(CALL(id,q,r)==(mode==1?TVK_E_PERM:TVK_OK));
        if (mode==2) {
            CHECK(entry(1,GPU_SYS) && !entry(0,GPU_SYS));
            q.address=0x20000;
            CHECK(CALL(id,q,r)==TVK_E_NOMEM);
            q.address=0x10000;
            CHECK(!CALL(id,q,r));
            CHECK(CALL(id,q,r)==TVK_E_QUOTA);
        }
        CHECK(!depart(&dev,&d,1) && !pins && !depart(&dev,&d,0));
    }
}
/* A playing video has up to 29 pictures and the desktop keeps them all registered (2027-01-01). */
static void test_the_desktop_keeps_forty_imports_and_the_app_still_two(void) {
    setup(2);
    struct tvk_import_req q={.hdr=HEADER(q,IMPORT),.address=0x10000,.size=4096};
    struct tvk_buffer_reply r;
    CHECK(!CALL(d.owner[1].id,q,r) && !CALL(d.owner[1].id,q,r));
    CHECK(CALL(d.owner[1].id,q,r)==TVK_E_QUOTA);
    importer=DESKTOP;
    for (unsigned i=2;i<40;i++) CHECK(!CALL(d.owner[0].id,q,r));
    CHECK(CALL(d.owner[0].id,q,r)==TVK_E_NOMEM && pins==40);
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0) && !pins);
}
static uint32_t image[GPU_OWNERS*BANK_BYTES/4];
static void test_sleep_preserves_every_owner_or_rejects_a_changed_table(void) {
    setup(1);
    prepare(0); prepare(1);
    CHECK(!enroll(&dev,&d,MEDIA));
    struct tvk_buffer_reply r;
    CHECK(!create(MEDIA,4096,TVK_DOMAIN_VRAM,&r));
    draw(1);
    CHECK(!power(&dev,&d,image,0));
    CHECK(!hw.bind && !dev.pending && hw.draws==1);
    CHECK(select_owner(&dev,&d,d.owner[0].id)==TVK_E_BUSY);
    CHECK(!power(&dev,&d,image,1));
    draw(0); draw(1);
    CHECK(entry(MEDIA,(unsigned)r.gpu_va)==((GPU_PHYS+(unsigned)r.gpu_va)|0x31u));
    CHECK(!power(&dev,&d,image,0) && hw.draws==3);
    *phys(0x4400000)^=1; /* the media bank's table, third in the image */
    CHECK(power(&dev,&d,image,1)==TVK_E_DEVICE && dev.s.lost && !hw.bind);
}
static void test_a_failed_invalidation_prevents_binding_the_next_owner(void) {
    setup(1);
    prepare(0);
    hw.inject=HANG_TLB;
    CHECK(select_owner(&dev,&d,d.owner[1].id)==TVK_E_DEVICE);
    CHECK(dev.s.lost && !hw.bind);
}
static void test_late_unmap_reaps_only_the_original_clients_page(void) {
    setup(1);
    unsigned id=d.owner[1].id;
    struct tvk_buffer_reply r;
    CHECK(!create(1,4096,TVK_DOMAIN_GART,&r));
    struct tvk_map_req q={.hdr=HEADER(q,BUFFER_MAP),.handle=r.handle,.access=1};
    struct tvk_map_reply reply;
    CHECK(CALL(d.owner[0].id,q,reply)==TVK_E_NOENT);
    CHECK(!CALL(id,q,reply));
    struct tvk_mapping mapping;
    CHECK(!tvk_mapping_take(&dev.core,id,reply.map_type,&mapping));
    struct tvk_handle_req close={.hdr=HEADER(close,BUFFER_CLOSE),.handle=r.handle};
    CHECK(!dispatch_request(&dev,&d,id,&close,sizeof close,NULL,0));
    prepare(0); draw(0);
    CHECK(entry(1,(unsigned)r.gpu_va));
    CHECK(!finish_mapping(&dev,&d,mapping.ref));
    CHECK(!entry(1,(unsigned)r.gpu_va) && hw.draws==1);
    CHECK(finish_mapping(&dev,&d,mapping.ref)==TVK_E_NOENT);
    draw(0);
    CHECK(!depart(&dev,&d,0) && !depart(&dev,&d,1));
}
static void test_scatter_padding_counts_and_system_quota_is_separate(void) {
    setup(1);
    dev.scatter_mode=2;
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,
        .domain=TVK_DOMAIN_VRAM,.kind=0x70};
    struct tvk_buffer_reply r;
    unsigned id=d.owner[1].id;
    CHECK(!select_owner(&dev,&d,d.owner[0].id));
    for (unsigned i=0;i<53;i++) { /* 53 chunks are the app's third of the pool */
        CHECK(!CALL(id,q,r));
        CHECK(r.gpu_va>=GPU_SCATTER && entry(1,(unsigned)r.gpu_va) && !entry(0,(unsigned)r.gpu_va));
    }
    CHECK(CALL(id,q,r)==TVK_E_QUOTA);
    q.kind=0; q.domain=TVK_DOMAIN_GART; q.flags=TVK_BUF_SYSTEM;
    q.size=512*1024+1;
    CHECK(CALL(id,q,r)==TVK_E_QUOTA);
    q.size=4096;
    CHECK(!CALL(id,q,r));
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0) && !pins);
}
static void test_an_app_mmu_fault_is_reported_before_desktop_rebind(void) {
    setup(1);
    prepare(0); prepare(1);
    hw.inject=MMU;
    draw(1);
    CHECK(select_owner(&dev,&d,d.owner[0].id)==TVK_E_DEVICE);
    CHECK(dev.s.lost && dev.s.reason==0x100c90 && dev.s.active==d.owner[1].id);
    CHECK(select_owner(&dev,&d,d.owner[0].id)==TVK_E_DEVICE);
}
static void test_an_early_fence_cannot_release_the_ring(void) {
    setup(1); prepare(0); prepare(1);
    hw.inject=STALL;
    draw(1);
    *phys(GPU_SEM+BANK_BYTES)=dev.fence;
    CHECK(!gpu_poll(&dev) && dev.pending && hw.scheduled);
    hw.inject=NONE;
    CHECK(!gpu_sync(&dev));
    *phys(GPU_SEM+BANK_BYTES)^=1;
    struct tvk_submit_reply r;
    CHECK(CALL(d.owner[1].id,scenes[1].submit,r)==TVK_E_DEVICE);
    CHECK(d.owner[1].failed && !dev.s.lost);
    draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==2);
}
static void test_app_hang_resets_before_the_desktop_returns(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1); hw.inject=STALL;
    draw(1);
    CHECK(!gpu_select(&dev,d.owner[0].id));
    CHECK(dev.resets==1 && d.owner[1].failed && !dev.s.lost);
    CHECK(!d.owner[0].resets && d.owner[1].resets==1);
    hw.inject=NONE; draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==1);
}
/* The fault record as the chip fills it: the channel's instance in words 1 and 2. */
static void page_fault_by(unsigned role) {
    uint32_t inst=(GPU_INST+role*BANK_BYTES)>>12;
    hw.record[1]=inst&0xffff; hw.record[2]=inst>>16;
    hw.record[3]=0x5000; hw.record[4]=0x3000; hw.record[5]=0;
    hw.inject=MMU;
}
static void test_an_app_page_fault_costs_only_the_app(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(1);
    draw(1);
    CHECK(!gpu_sync(&dev) && !dev.s.lost && dev.resets==1);
    CHECK(d.owner[1].failed && d.owner[1].resets==1 && !d.owner[0].resets);
    CHECK(dev.vm_fault[3]==0x5000 && !(hw.regs[0x100c90/4]&0x80000000u));
    hw.inject=NONE; draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==1 && !dev.s.lost);
}
/* The media owner is a guest like the app: its page fault resets the
 * channel, fails it alone, and leaves desktop and app drawing. */
static void test_a_media_page_fault_costs_only_the_media_owner(void) {
    setup(2); dev.recover=1;
    prepare(0);
    CHECK(!enroll(&dev,&d,MEDIA));
    struct tvk_buffer_reply buffer;
    CHECK(!create(MEDIA,4096,TVK_DOMAIN_VRAM,&buffer));
    struct tvk_channel_create_req video={.hdr=HEADER(video,CHANNEL_CREATE),.object_count=3,
        .objects={{0xbeef85b1,TVK_CLASS_MSVLD},{0xbeef85b2,TVK_CLASS_MSPDEC},
                  {0xbeef85b3,TVK_CLASS_MSPPP}}};
    struct tvk_channel_reply channel;
    unsigned id=d.owner[MEDIA].id;
    CHECK(!CALL(id,video,channel));
    dev.video_mc=hw.regs[0x200/4]; /* engines on: PMC as it was before them */
    static struct tvk_submit_req submit;
    submit=(struct tvk_submit_req){.hdr=HEADER(submit,SUBMIT),.channel=channel.channel,
        .buffer_count=1,.push_count=1};
    submit.buffers[0]=(struct tvk_submit_buffer){buffer.handle,3};
    submit.pushes[0]=(struct tvk_push){0,0,0,4};
    page_fault_by(MEDIA);
    struct tvk_submit_reply reply;
    CHECK(!CALL(id,submit,reply) && dev.pending);
    CHECK(!gpu_sync(&dev) && !dev.s.lost && dev.resets==1);
    CHECK(d.owner[MEDIA].failed && d.owner[MEDIA].resets==1);
    CHECK(!d.owner[0].failed && !d.owner[1].failed && !d.owner[0].resets);
    CHECK(dev.vm_fault[3]==0x5000 && !(hw.regs[0x100c90/4]&0x80000000u));
    hw.inject=NONE; draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==1 && !dev.s.lost);
}
static void test_a_page_fault_with_unit_traps_is_acknowledged_whole(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(1);
    draw(1);
    hw.regs[0x400100/4]=0x200000; hw.regs[0x400108/4]=0x002|0x100;
    hw.regs[0x406800/4]=0x80000002;
    CHECK(!gpu_sync(&dev) && !dev.s.lost && dev.resets==1 && d.owner[1].failed);
    CHECK(!hw.regs[0x400108/4] && !(hw.regs[0x406800/4]&0x7fffffff));
    hw.inject=NONE; draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==1);
}
static void test_a_page_fault_from_another_channel_stays_fatal(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(0); /* the desktop's channel, while the app's is running */
    draw(1);
    CHECK(gpu_sync(&dev)<0 && dev.s.lost && dev.s.reason==0x100c90 && !dev.resets);
    CHECK(hw.regs[0x100c90/4]&0x80000000u);
}
static void test_a_trap_outside_memory_stays_fatal(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(1);
    draw(1);
    hw.regs[0x400100/4]=0x200000; hw.regs[0x400108/4]=0x001; /* DISPATCH */
    CHECK(gpu_sync(&dev)<0 && dev.s.lost && !dev.resets);
}
static void test_a_desktop_page_fault_fails_its_batch_and_leaves_the_app(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(0);
    draw(0);
    CHECK(!gpu_sync(&dev) && !dev.s.lost && dev.resets==1);
    CHECK(d.owner[0].resets==1 && !d.owner[1].failed);
    hw.inject=NONE; draw(1);
    CHECK(!gpu_sync(&dev) && hw.draws==1);
}
static void fault_and_recover(unsigned role) {
    page_fault_by(role);
    draw(role);
    CHECK(!gpu_sync(&dev) && !dev.s.lost);
    hw.inject=NONE;
}
static void test_a_fourth_page_fault_within_a_minute_is_fatal(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    fault_and_recover(1); /* one count for both owners */
    fault_and_recover(0);
    fault_and_recover(0);
    CHECK(dev.resets==3);
    page_fault_by(0); draw(0);
    CHECK(gpu_sync(&dev)<0 && dev.s.lost && dev.s.reason==0x100c90 && dev.resets==3);
}
static void test_the_reset_limit_is_a_sliding_minute(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    fault_and_recover(0);
    hw.ns+=30000000000ull;
    fault_and_recover(0);
    fault_and_recover(0);
    hw.ns+=30000000000ull; /* the first is now a minute old, the other two are not */
    fault_and_recover(0);
    CHECK(dev.resets==4);
    page_fault_by(0); draw(0);
    CHECK(gpu_sync(&dev)<0 && dev.s.lost && dev.resets==4);
}
static void test_sleep_and_wake_after_a_reset(void) {
    for (unsigned role=0; role<2; ++role) {
        setup(1); dev.recover=1;
        prepare(0); prepare(1);
        draw(1-role); CHECK(!gpu_sync(&dev));
        fault_and_recover(role);
        CHECK(!power(&dev,&d,image,0) && !hw.bind && !dev.pending);
        CHECK(!power(&dev,&d,image,1) && !dev.s.lost);
        draw(0); CHECK(!gpu_sync(&dev));
        CHECK(d.owner[1].failed==(role==1));
        if (!role) { draw(1); CHECK(!gpu_sync(&dev)); }
        CHECK(!dev.s.lost && dev.resets==1);
    }
}
static void test_sleep_while_the_faulting_batch_is_still_running(void) {
    setup(1); dev.recover=1;
    prepare(0); prepare(1);
    page_fault_by(1);
    draw(1);
    CHECK(!power(&dev,&d,image,0) && !dev.s.lost && dev.resets==1 && d.owner[1].failed);
    hw.inject=NONE;
    CHECK(!power(&dev,&d,image,1));
    draw(0);
    CHECK(!gpu_sync(&dev) && !dev.s.lost);
}
static void test_only_the_desktop_maps_show_pages(void) {
    setup(1); dev.show_slots=1;
    prepare(0); prepare(1);
    CHECK(entry(0,GPU_SHOW_BASE) && !entry(1,GPU_SHOW_BASE));
    CHECK(!entry(0,GPU_IB+BANK_BYTES) && !entry(1,GPU_IB));
    CHECK(gpu_enroll(&dev,1)==TVK_E_BUSY);
}
static void test_one_hundred_switches_reset_only_on_app_death(void) {
    setup(1); prepare(0); prepare(1);
    unsigned before=fifoResets;
    for (unsigned i=0;i<100;++i) CHECK(!gpu_select(&dev,d.owner[i%2].id));
    CHECK(fifoResets==before);
    CHECK(!gpu_depart(&dev,GPU_APP) && fifoResets==before+1);
    draw(0);
    CHECK(!gpu_sync(&dev));
}
static void test_close_queued_at_every_switch_write_runs_after_unlock(void) {
    setup(1); prepare(0); prepare(1);
    unsigned base=regWrites;
    CHECK(!gpu_select(&dev,d.owner[0].id));
    unsigned steps=regWrites-base;
    CHECK(steps);
    for (unsigned role=0;role<2;role++) for (unsigned step=1;step<=steps;step++) {
        setup(1); prepare(0); prepare(1);
        deathQueued=0; deathAt=regWrites+step;
        CHECK(!gpu_select(&dev,d.owner[0].id) && deathQueued);
        deathAt=0;
        CHECK(!gpu_depart(&dev,role));
        draw(1-role);
        CHECK(!gpu_sync(&dev) && hw.draws==1);
        CHECK(!gpu_depart(&dev,1-role));
    }
}
static void test_move_directory_and_slots_are_private_to_each_owner(void) {
    boot(3);
    dev.core.move_images=1;
    gpu_enable_system(&dev,1,wire,unwire);
    CHECK(!gpu_share_enable(&dev,1));
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=65536,.align=65536,
        .domain=TVK_DOMAIN_VRAM,.kind=0x70};
    struct tvk_buffer_reply r;
    for (unsigned i=0;i<3;i++) {
        CHECK(!gpu_enroll(&dev,i));
        CHECK(!CALL(d.owner[i].id,q,r));
        CHECK(r.gpu_va==GPU_MOVE_BASE+i*GPU_CHUNK);
        CHECK(*phys(GPU_INST+i*0x300000+0x208)==0x4200003+i*0x300000);
    }
    CHECK(*phys(0x4200000) && !*phys(0x4200080) && !*phys(0x4200100));
    CHECK(!*phys(0x4500000) && *phys(0x4500080) && !*phys(0x4500100));
    CHECK(!*phys(0x4800000) && !*phys(0x4800080) && *phys(0x4800100));
    CHECK(!gpu_depart(&dev,2) && !gpu_depart(&dev,0) && !gpu_depart(&dev,1));
}
static void test_an_unstarted_client_closes_without_touching_the_chip(void) {
    setup(1);
    CHECK(!gpu_depart(&dev,1) && !gpu_depart(&dev,0) && !hw.writes);
}
static void test_looking_the_device_up_takes_no_turn(void) {
    setup(1); prepare(0); draw(0);
    unsigned before=fifoResets, id=d.owner[1].id;
    struct tvk_hdr look=HEADER(look,GET_INFO), sys=HEADER(sys,SYSTEM);
    struct tvk_info_reply info;
    struct tvk_system_reply bytes;
    CHECK(!CALL(id,look,info) && !CALL(id,sys,bytes));
    CHECK(dev.s.active==d.owner[0].id && dev.pending && !d.owner[1].initialized);
    CHECK(!gpu_depart(&dev,1) && fifoResets==before);
    CHECK(!gpu_sync(&dev) && hw.draws==1);
}
/* 2026-12-31 on the test Mac: our driver attaches its engines once. The desktop's
 * first batch after another program had the chip met an empty channel, the
 * chip reported 0x2100 and WindowServer died. */
static void test_engines_attached_once_survive_every_switch(void) {
    setup(1);
    static struct tvk_submit_req q[2];
    uint32_t *push[2];
    for (unsigned i=0;i<2;i++) {
        unsigned id=d.owner[i].id;
        struct tvk_buffer_reply r;
        CHECK(!create(i,3*4096,TVK_DOMAIN_VRAM,&r));
        for (unsigned j=0;j<3;j++) hw.owner[((unsigned)r.gpu_va-CLIENT)/4096+j]=id;
        push[i]=phys((unsigned)r.gpu_va);
        struct tvk_channel_create_req c={.hdr=HEADER(c,CHANNEL_CREATE),.object_count=1,
            .objects={{0xbeef5039,TVK_CLASS_M2MF}}};
        struct tvk_channel_reply channel;
        CHECK(!CALL(id,c,channel));
        q[i]=(struct tvk_submit_req){.hdr=HEADER(q[i],SUBMIT),.channel=channel.channel,
            .buffer_count=1,.push_count=1};
        q[i].buffers[0]=(struct tvk_submit_buffer){r.handle,3};
        const uint32_t from=(uint32_t)r.gpu_va+4096, sub=5u<<13;
        const uint32_t words[]={ /* set up once, like tvk_setup_copy, then copy a page */
            (1u<<18)|sub,0xbeef5039, (3u<<18)|sub|0x180,2,1,1,
            (1u<<18)|sub|0x200,1, (1u<<18)|sub|0x21c,1,
            (2u<<18)|sub|0x238,0,0, (8u<<18)|sub|0x30c,from,from+4096,4096,4096,4096,1,0x101,0};
        memcpy(push[i],words,sizeof words);
        q[i].pushes[0].length=sizeof words;
        struct tvk_submit_reply done;
        CHECK(!CALL(id,q[i],done) && !gpu_sync(&dev));
        memset(push[i],0,40); /* from here on the batches only copy */
    }
    for (unsigned n=0;n<6;n++) {
        struct tvk_submit_reply done;
        for (unsigned twice=0;twice<2;twice++) {
            push[n%2][1024]=0x51a70000+2*n+twice;
            CHECK(!CALL(d.owner[n%2].id,q[n%2],done) && !gpu_sync(&dev));
            CHECK(push[n%2][2048]==0x51a70000+2*n+twice);
        }
    }
    CHECK(!depart(&dev,&d,1));
    struct tvk_submit_reply done;
    CHECK(!CALL(d.owner[0].id,q[0],done) && !gpu_sync(&dev) && !dev.s.lost);
    CHECK(!depart(&dev,&d,0));
}
/* The media process gets a bank and a slot of its own. It may hold the
 * video engines and nothing else: no graphics channel, no import, no
 * show pages, and none of the other owners' pages in its table. */
static void test_three_owners_never_map_each_others_pages(void) {
    setup(2);
    dev.show_slots=1;
    CHECK(!enroll(&dev,&d,MEDIA));
    CHECK(gpu_enroll(&dev,MEDIA)==TVK_E_BUSY);
    struct tvk_buffer_reply r[3];
    for (unsigned i=0;i<3;i++) CHECK(!create(i,4096,TVK_DOMAIN_VRAM,&r[i]));
    for (unsigned i=0;i<3;i++) for (unsigned j=0;j<3;j++)
        CHECK(!!entry(i,(unsigned)r[j].gpu_va)==(i==j));
    CHECK(entry(0,GPU_SHOW_BASE) && !entry(1,GPU_SHOW_BASE) && !entry(MEDIA,GPU_SHOW_BASE));
    CHECK(!entry(MEDIA,GPU_IB) && !entry(MEDIA,GPU_IB+BANK_BYTES));
    CHECK(entry(MEDIA,GPU_IB+2*BANK_BYTES));
    unsigned id=d.owner[MEDIA].id;
    struct tvk_channel_create_req bad={.hdr=HEADER(bad,CHANNEL_CREATE),.object_count=1,
        .objects={{0xbeef5097,TVK_CLASS_3D}}};
    struct tvk_channel_reply channel;
    CHECK(CALL(id,bad,channel)==TVK_E_PERM);
    struct tvk_channel_create_req mixed={.hdr=HEADER(mixed,CHANNEL_CREATE),.object_count=2,
        .objects={{0xbeef85b1,TVK_CLASS_MSVLD},{0xbeef5039,TVK_CLASS_M2MF}}};
    CHECK(CALL(id,mixed,channel)==TVK_E_PERM);
    struct tvk_channel_create_req video={.hdr=HEADER(video,CHANNEL_CREATE),.object_count=3,
        .objects={{0xbeef85b1,TVK_CLASS_MSVLD},{0xbeef85b2,TVK_CLASS_MSPDEC},
                  {0xbeef85b3,TVK_CLASS_MSPPP}}};
    CHECK(!CALL(id,video,channel));
    struct tvk_import_req import={.hdr=HEADER(import,IMPORT),.address=0x10000,.size=4096};
    struct tvk_buffer_reply imported;
    CHECK(CALL(id,import,imported)==TVK_E_PERM && !pins);
    struct tvk_hdr show=HEADER(show,SHOW);
    CHECK(dispatch_request(&dev,&d,id,&show,sizeof show,NULL,0)==TVK_E_PERM);
    /* Leaving with its channel bound disturbs nobody else. */
    CHECK(!depart(&dev,&d,MEDIA));
    CHECK(entry(0,(unsigned)r[0].gpu_va) && entry(1,(unsigned)r[1].gpu_va));
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0));
    for (unsigned i=0;i<ARRAY_N(dev.occupied);i++) CHECK(!dev.occupied[i]);
}
static void test_media_quotas_and_restrictions(void) {
    setup(2);
    CHECK(!enroll(&dev,&d,MEDIA));
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,
        .domain=TVK_DOMAIN_VRAM};
    struct tvk_buffer_reply r;
    for (unsigned i=0;i<64;i++) CHECK(!CALL(d.owner[MEDIA].id,q,r));
    CHECK(CALL(d.owner[MEDIA].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==1 && dev.share.held_objects==64);
    CHECK(!CALL(d.owner[1].id,q,r)); /* the app's objects are its own */
    CHECK(!depart(&dev,&d,MEDIA) && !enroll(&dev,&d,MEDIA));
    /* Arena: the cap and the desktop's fifth both hold. The pool here is
     * 10 MiB, so the fifth is 2 MiB of the 10 MiB free. */
    CHECK(!create(MEDIA,4<<20,TVK_DOMAIN_VRAM,&r));
    CHECK(!create(MEDIA,(4<<20)-4096,TVK_DOMAIN_VRAM,&r)); /* the app's page above */
    CHECK(create(MEDIA,4096,TVK_DOMAIN_VRAM,&r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==3);
    CHECK(!create(0,1<<20,TVK_DOMAIN_VRAM,&r)); /* the desktop's room is still there */
    q.domain=TVK_DOMAIN_GART; q.flags=TVK_BUF_SYSTEM; q.size=17u<<20;
    CHECK(CALL(d.owner[MEDIA].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==4);
    CHECK(!depart(&dev,&d,MEDIA) && !depart(&dev,&d,1) && !depart(&dev,&d,0));
}
/* A hung decode fails the media owner alone (video-test). What remains
 * here: its requests then refuse, the others draw on, and its departure
 * after the failure resets nothing for them. */
static void test_a_failed_media_owner_costs_the_others_nothing(void) {
    setup(1);
    CHECK(!enroll(&dev,&d,MEDIA));
    prepare(0); prepare(1);
    struct tvk_buffer_reply r;
    CHECK(!create(MEDIA,4096,TVK_DOMAIN_VRAM,&r));
    draw(1);
    CHECK(!depart(&dev,&d,MEDIA) && hw.draws==1); /* leaves during the app's batch */
    CHECK(!enroll(&dev,&d,MEDIA));
    CHECK(!create(MEDIA,4096,TVK_DOMAIN_VRAM,&r));
    d.owner[MEDIA].failed=1; /* as the watchdog leaves it */
    CHECK(create(MEDIA,4096,TVK_DOMAIN_VRAM,&r)==TVK_E_DEVICE);
    draw(0); draw(1);
    CHECK(!gpu_sync(&dev) && hw.draws==3 && !dev.s.lost);
    CHECK(!depart(&dev,&d,MEDIA));
    draw(0);
    CHECK(!gpu_sync(&dev) && hw.draws==4 && !dev.s.lost);
    CHECK(!depart(&dev,&d,1) && !depart(&dev,&d,0));
}
/* Quota subtraction must saturate: if used ever passes the quota (a
 * future share change, a bug), the wrapped left must not admit sizes. */
static void test_quota_subtraction_never_wraps(void) {
    setup(2);
    unsigned index=(d.owner[1].id&0xffffu)-1;
    dev.clients[index].system_used=UINT64_MAX/2; /* past any share */
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,
        .domain=TVK_DOMAIN_GART,.flags=TVK_BUF_SYSTEM};
    struct tvk_buffer_reply r;
    CHECK(CALL(d.owner[1].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==4);
    struct tvk_import_req import={.hdr=HEADER(import,IMPORT),.address=0x10000,.size=4096};
    CHECK(CALL(d.owner[1].id,import,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==2);
    dev.clients[index].system_used=0;
    /* The media tiled charge saturates too: an absurd size refuses. */
    CHECK(!enroll(&dev,&d,MEDIA));
    struct tvk_buffer_create_req huge={.hdr=HEADER(huge,BUFFER_CREATE),
        .size=UINT64_MAX-4095,.align=4096,.domain=TVK_DOMAIN_VRAM,.kind=0x70};
    CHECK(CALL(d.owner[MEDIA].id,huge,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==3);
    CHECK(!depart(&dev,&d,MEDIA) && !depart(&dev,&d,1) && !depart(&dev,&d,0));
}
/* The desktop is capped at the objects left after the guests' reserve:
 * opening its fill first must not starve the media decoder or the app. */
static void test_desktop_cannot_starve_the_guests_of_objects(void) {
    setup(2);
    CHECK(!enroll(&dev,&d,MEDIA));
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,
        .domain=TVK_DOMAIN_VRAM};
    struct tvk_buffer_reply r;
    for (unsigned i=0;i<448;i++) CHECK(!CALL(d.owner[0].id,q,r));
    CHECK(CALL(d.owner[0].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==1 && dev.share.held_objects==448);
    for (unsigned i=0;i<11;i++) CHECK(!CALL(d.owner[MEDIA].id,q,r)); /* the decoder's buffers */
    CHECK(!CALL(d.owner[1].id,q,r)); /* the app's reserve is intact */
    CHECK(!depart(&dev,&d,MEDIA) && !depart(&dev,&d,1) && !depart(&dev,&d,0));
}
int main(void) {
    test_engines_attached_once_survive_every_switch();
    test_looking_the_device_up_takes_no_turn();
    test_an_unstarted_client_closes_without_touching_the_chip();
    test_move_directory_and_slots_are_private_to_each_owner();
    test_close_queued_at_every_switch_write_runs_after_unlock();
    test_one_hundred_switches_reset_only_on_app_death();
    test_only_the_desktop_maps_show_pages();
    test_an_early_fence_cannot_release_the_ring();
    test_app_hang_resets_before_the_desktop_returns();
    test_an_app_mmu_fault_is_reported_before_desktop_rebind();
    test_an_app_page_fault_costs_only_the_app();
    test_a_media_page_fault_costs_only_the_media_owner();
    test_a_page_fault_with_unit_traps_is_acknowledged_whole();
    test_a_page_fault_from_another_channel_stays_fatal();
    test_a_trap_outside_memory_stays_fatal();
    test_a_desktop_page_fault_fails_its_batch_and_leaves_the_app();
    test_a_fourth_page_fault_within_a_minute_is_fatal();
    test_the_reset_limit_is_a_sliding_minute();
    test_sleep_and_wake_after_a_reset();
    test_sleep_while_the_faulting_batch_is_still_running();
    test_late_unmap_reaps_only_the_original_clients_page();
    test_scatter_padding_counts_and_system_quota_is_separate();
    test_sleep_preserves_every_owner_or_rejects_a_changed_table();
    test_three_owners_never_map_each_others_pages();
    test_media_quotas_and_restrictions();
    test_desktop_cannot_starve_the_guests_of_objects();
    test_quota_subtraction_never_wraps();
    test_a_failed_media_owner_costs_the_others_nothing();
    test_a_failed_invalidation_prevents_binding_the_next_owner();
    test_clients_draw_in_turn_and_never_map_each_others_pages();
    test_app_death_drains_before_desktop_reuses_memory();
    test_a_hung_app_reports_loss_after_one_watchdog();
    test_one_hundred_app_generations_release_every_page();
    test_full_arena_and_object_limits_leave_desktop_room();
    test_import_needs_mode_two_and_the_callers_page();
    test_the_desktop_keeps_forty_imports_and_the_app_still_two();
    printf("passed production sharing, dispatch %zu gpu %zu\n",sizeof d,sizeof dev);
}
const uint32_t *expected_stream, *expected_end;

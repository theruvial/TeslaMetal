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
static struct scene scenes[GPU_OWNERS];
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
    CHECK(!create(1,4<<20,TVK_DOMAIN_VRAM,&r));
    CHECK(create(1,4096,TVK_DOMAIN_GART,&r)==TVK_E_QUOTA);
    CHECK(!create(0,8<<20,TVK_DOMAIN_VRAM,&r));
    CHECK(create(0,4096,TVK_DOMAIN_GART,&r)==TVK_E_NOMEM);
    CHECK(!depart(&dev,&d,0) && !depart(&dev,&d,1));
    setup(1);
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,.domain=TVK_DOMAIN_VRAM};
    for (unsigned i=0;i<512;i++) CHECK(!CALL(d.owner[1].id,q,r));
    CHECK(CALL(d.owner[1].id,q,r)==TVK_E_QUOTA);
    CHECK(dev.share.refused==1 && dev.share.held_objects==512);
    CHECK(!CALL(d.owner[0].id,q,r));
    CHECK(!dev.share.refused); /* the log must not lay the app's refusal on the desktop's next request */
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
static void test_sleep_preserves_both_owners_or_rejects_a_changed_table(void) {
    setup(1);
    prepare(0); prepare(1); draw(1);
    CHECK(!power(&dev,&d,image,0));
    CHECK(!hw.bind && !dev.pending && hw.draws==1);
    CHECK(select_owner(&dev,&d,d.owner[0].id)==TVK_E_BUSY);
    CHECK(!power(&dev,&d,image,1));
    draw(0); draw(1);
    CHECK(!power(&dev,&d,image,0) && hw.draws==3);
    *phys(0x4300000)^=1;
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
    for (unsigned i=0;i<64;i++) {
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
static void test_a_desktop_hang_restarts_the_chip(void) {
    for(int fence=0;fence<2;fence++){
        setup(1); dev.recover=1;
        prepare(0); prepare(1);
        if(!fence) hw.inject=STALL; /* the queue never takes the batch */
        draw(0);
        if(fence){ hw.regs[GET/4]=dev.s.put; hw.scheduled=0; } /* it took it, and the fence never came */
        CHECK(!gpu_sync(&dev) && !dev.s.lost && dev.resets==1);
        CHECK(d.owner[0].resets==1 && !d.owner[0].failed && !d.owner[1].failed);
        hw.inject=NONE; draw(1);
        CHECK(!gpu_sync(&dev) && hw.draws==1);
    }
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
    for (unsigned i=0;i<2;i++) {
        CHECK(!gpu_enroll(&dev,i));
        CHECK(!CALL(d.owner[i].id,q,r));
        CHECK(r.gpu_va==GPU_MOVE_BASE+i*GPU_CHUNK);
        CHECK(*phys(GPU_INST+i*0x300000+0x208)==0x4200003+i*0x300000);
    }
    CHECK(*phys(0x4200000) && !*phys(0x4200080));
    CHECK(!*phys(0x4500000) && *phys(0x4500080));
    CHECK(!gpu_depart(&dev,0) && !gpu_depart(&dev,1));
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
/* Desktop, app and a player of our own, in that order of joining. */
static void enroll_three(void) {
    boot(3);
    memset(&d,0,sizeof d);
    hw.enabled=1;
    gpu_enable_system(&dev,1,wire,unwire);
    gpu_enable_import(&dev,import_page);
    d.owners=3;
    CHECK(!gpu_share_enable(&dev,1) && dev.core.config.vram_size==LIMIT-GPU_BASE-3*BANK_BYTES);
    for (unsigned i=0;i<3;i++) CHECK(!enroll(&dev,&d,i));
}
static void setup_three(void) { enroll_three(); for (unsigned i=0;i<3;i++) prepare(i); }
static void test_without_its_switch_there_is_no_player(void) {
    setup(1);
    CHECK(d.owners==2 && gpu_enroll(&dev,GPU_PLAYER)==TVK_E_DEVICE);
}
static void test_three_draw_in_turn_with_their_own_tables(void) {
    setup_three();
    for (unsigned a=0x4600000;a<LIMIT;a+=4096) {
        unsigned owner=hw.owner[(a-CLIENT)/4096];
        for (unsigned i=0;i<3;i++) CHECK(!!entry(i,a)==(owner && owner==d.owner[i].id));
    }
    for (unsigned a=0x4100000;a<0x4600000;a+=4096) /* nobody's buffer lies in the control memory */
        CHECK(!hw.owner[(a-CLIENT)/4096]);
    for (unsigned i=0;i<12;i++) { draw((i*2)%3); CHECK(!gpu_sync(&dev) && hw.draws==i+1); }
}
static void test_any_order_of_closing_leaves_the_others_drawing(void) {
    static const uint8_t order[6][3]={{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
    for (unsigned k=0;k<6;k++) {
        setup_three();
        for (unsigned n=0;n<3;n++) {
            if (n<2) draw(order[k][n]); /* dies with its own batch running; the simulator takes no two of one client in a row */
            CHECK(!depart(&dev,&d,order[k][n]) && !dev.s.lost);
            for (unsigned m=n+1;m<3;m++) { draw(order[k][m]); CHECK(!gpu_sync(&dev)); }
        }
        CHECK(!dev.s.up);
        for (unsigned i=0;i<ARRAY_N(dev.occupied);i++) CHECK(!dev.occupied[i]);
    }
}
static void test_a_fault_costs_only_the_one_that_made_it(void) {
    for (unsigned who=1;who<3;who++) {
        setup_three(); dev.recover=1;
        fault_and_recover(who);
        for (unsigned i=0;i<3;i++) CHECK(!!d.owner[i].failed==(i==who) && d.owner[i].resets==(i==who));
        struct tvk_submit_reply r;
        CHECK(CALL(d.owner[who].id,scenes[who].submit,r)==TVK_E_DEVICE);
        draw(0); CHECK(!gpu_sync(&dev));
        draw(3-who); CHECK(!gpu_sync(&dev) && !dev.s.lost);
        CHECK(!depart(&dev,&d,who) && !enroll(&dev,&d,who)); /* and its place is free again */
    }
}
static void test_sleep_keeps_all_three_or_rejects_a_changed_table(void) {
    setup_three();
    draw(2);
    CHECK(!power(&dev,&d,image,0) && !power(&dev,&d,image,1));
    for (unsigned i=0;i<3;i++) { draw(i); CHECK(!gpu_sync(&dev)); }
    CHECK(!power(&dev,&d,image,0));
    *phys(0x4500000)^=1;
    CHECK(power(&dev,&d,image,1)==TVK_E_DEVICE && dev.s.lost && !hw.bind);
}
static void test_a_player_may_not_show_pictures_or_hoard_objects(void) {
    enroll_three();
    unsigned id=d.owner[GPU_PLAYER].id;
    struct tvk_show_req show={.hdr=HEADER(show,SHOW)};
    CHECK(dispatch_request(&dev,&d,id,&show,sizeof show,NULL,0)==TVK_E_PERM);
    struct tvk_import_req import={.hdr=HEADER(import,IMPORT),.address=0x10000,.size=4096};
    struct tvk_buffer_reply r;
    CHECK(CALL(id,import,r)==TVK_E_PERM);
    unsigned n=0;
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=4096,.align=4096,.domain=TVK_DOMAIN_VRAM};
    while (n<128) { CHECK(!CALL(id,q,r)); ++n; }
    CHECK(CALL(id,q,r)==TVK_E_QUOTA && dev.share.refused==1);
    CHECK(!CALL(d.owner[1].id,q,r) && !CALL(d.owner[0].id,q,r));
}
int main(void) {
    test_without_its_switch_there_is_no_player();
    test_three_draw_in_turn_with_their_own_tables();
    test_any_order_of_closing_leaves_the_others_drawing();
    test_a_fault_costs_only_the_one_that_made_it();
    test_sleep_keeps_all_three_or_rejects_a_changed_table();
    test_a_player_may_not_show_pictures_or_hoard_objects();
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
    test_a_page_fault_with_unit_traps_is_acknowledged_whole();
    test_a_page_fault_from_another_channel_stays_fatal();
    test_a_trap_outside_memory_stays_fatal();
    test_a_desktop_page_fault_fails_its_batch_and_leaves_the_app();
    test_a_desktop_hang_restarts_the_chip();
    test_a_fourth_page_fault_within_a_minute_is_fatal();
    test_the_reset_limit_is_a_sliding_minute();
    test_sleep_and_wake_after_a_reset();
    test_sleep_while_the_faulting_batch_is_still_running();
    test_late_unmap_reaps_only_the_original_clients_page();
    test_scatter_padding_counts_and_system_quota_is_separate();
    test_sleep_preserves_both_owners_or_rejects_a_changed_table();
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

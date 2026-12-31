/* Replay each framework boundary, including error unwind, without a timer
 * thread. A fresh diagnostic connection must see the first loss unchanged. */
#include "fake.h"
#include "raw.h"

static int replay(int test) {
 int rc=raw_run(test,test,"faults",fake_kill);
 char name[32];
 snprintf(name,sizeof(name),"faults/raw-%d.json",test);
 assert(!remove(name));
 if (test==6) {
   remove("faults/raw-clear.bin");
   remove("faults/raw-triangle.bin");
 }
 return rc;
}
static void loss(enum injection inject,unsigned reason) {
 boot(3);
 hw.inject=inject;
 assert(replay(5)!=0);
 assert(dev.s.lost && dev.s.reason==reason && hw.ns<2000000000ull);
 if (inject!=HANG_TLB) assert(dev.pending && dev.s.bound);
 if (inject==CORRUPT || inject==UNOWNED || inject==READONLY)
   assert(hw.denied==1 && !hw.copies && !*phys(LIMIT-4096));
 unsigned writes=hw.writes;
 assert(dev.pages[0]);
 uint32_t id;
 assert(!gpu_open(&dev,&id));
 _Alignas(8) struct tvk_hdr h={TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_STATUS,sizeof(h),0};
 struct gpu_status snapshot;
 assert(!gpu_request(&dev,id,&h,sizeof(h),&snapshot,sizeof(snapshot)));
 assert(snapshot.lost && snapshot.reason==reason && snapshot.reg[0]==0x200);
 h.op=TVK_OP_CYCLE;
 assert(gpu_request(&dev,id,&h,sizeof(h),NULL,0)==TVK_E_DEVICE);
 assert(!gpu_close(&dev,id));
 assert(hw.writes==writes && dev.pages[0]);
}

static void test_sizes_and_close(void) {
 boot(1);
 uint32_t id;
 assert(!gpu_open(&dev,&id));
 _Alignas(8) struct tvk_hdr h={TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_CYCLE,sizeof(h),0};
 assert(gpu_request(&dev,id,&h,sizeof(h),NULL,0)==TVK_E_PERM);
 assert(!gpu_close(&dev,id) && !hw.writes);
 boot(2);
 assert(!replay(2));
 assert(replay(3)!=0 && !dev.s.up);
 boot(3);
 hw.inject=UNSAFE;
 assert(replay(3)!=0 && !hw.writes && !dev.s.lost);
 hw.inject=NONE;
 assert(!gpu_open(&dev,&id));
 struct tvk_buffer_create_req q={
   .hdr={TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_BUFFER_CREATE,sizeof(q),0},
   .size=4096,.align=4096,.domain=TVK_DOMAIN_GART
 };
 struct tvk_buffer_reply r;
 for (unsigned n=0;n<sizeof(q);n++)
   assert(gpu_request(&dev,id,&q,n,&r,sizeof(r))==TVK_E_INVALID);
 assert(gpu_request(&dev,id,&q,sizeof(q),&r,sizeof(r)-1)==TVK_E_INVALID);
 q.size=UINT64_MAX;
 assert(gpu_request(&dev,id,&q,sizeof(q),&r,sizeof(r))!=TVK_OK);
 assert(!hw.writes);
 q.size=4096;
 assert(!gpu_request(&dev,id,&q,sizeof(q),&r,sizeof(r)));
 uint32_t other;
 assert(!gpu_open(&dev,&other));
 struct tvk_wait_req wait={
   .hdr={TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_WAIT,sizeof(wait),0},
   .handle=r.handle,.timeout_ns=TVK_MAX_WAIT_NS+1
 };
 assert(gpu_request(&dev,other,&wait,sizeof(wait),NULL,0)==TVK_E_INVALID);
 assert(!gpu_close(&dev,other));
 _Alignas(8) struct tvk_handle_req close_bo={
   {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_BUFFER_CLOSE,sizeof(close_bo),0},r.handle,0
 };
 assert(!gpu_request(&dev,id,&close_bo,sizeof(close_bo),NULL,0));
 assert(gpu_request(&dev,id,&close_bo,sizeof(close_bo),NULL,0)!=TVK_OK);
 assert(!gpu_close(&dev,id));
 assert(gpu_close(&dev,id)!=TVK_OK);
 expect_no_clients();
}

static void test_shader_fault(int enabled, int expire) {
 boot(3);
 dev.recover=enabled!=0;
 uint32_t id;
 assert(!gpu_open(&dev,&id));
 #define H(op,type) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(struct type),0}
 struct tvk_buffer_create_req b={.hdr=H(BUFFER_CREATE,tvk_buffer_create_req),
   .size=4096,.align=4096,.domain=TVK_DOMAIN_GART};
 struct tvk_buffer_reply bo;
 assert(!gpu_request(&dev,id,&b,sizeof b,&bo,sizeof bo));
 hw.owner[0]=id;
 struct tvk_channel_create_req c={.hdr=H(CHANNEL_CREATE,tvk_channel_create_req),
   .object_count=1,.objects={{77,TVK_CLASS_M2MF}}};
 struct tvk_channel_reply cr;
 assert(!gpu_request(&dev,id,&c,sizeof c,&cr,sizeof cr));
 struct tvk_submit_req s={.hdr=H(SUBMIT,tvk_submit_req),.channel=cr.channel,
   .buffer_count=1,.push_count=1,.buffers={{bo.handle,3}},.pushes={{0,0,0,8}}};
 struct tvk_submit_reply sr;
 struct tvk_wait_req w={.hdr=H(WAIT,tvk_wait_req),.handle=bo.handle,.flags=TVK_WAIT_WRITE};
 #undef H
 *phys(CLIENT)=1<<18;
 *phys(CLIENT+4)=77;
 for (unsigned i=0;i<4;i++) {
   if (expire && !i) {
     uint64_t ref=dev.ref;
     assert(gpu_channel_stop(&dev,ref) && !gpu_down(&dev));
     dev.s.up=0;
     assert(!gpu_preflight(&dev) && !gpu_restart(&dev,ref));
     dev.rebind=1;
     assert(gpu_request(&dev,id,&s,sizeof s,&sr,sizeof sr)==TVK_E_REBIND);
     assert(!hw.scheduled && !dev.pending && !sr.sequence);
     assert(!gpu_request(&dev,id,&s,sizeof s,&sr,sizeof sr));
     assert(!gpu_sync(&dev) && hw.sub[0]==TVK_CLASS_M2MF);
   }
   if (expire && i==3) hw.ns+=60000000000ull;
   assert(!gpu_request(&dev,id,&s,sizeof s,&sr,sizeof sr));
   hw.scheduled=0;
   R(0x400108)=128; R(0x400100)=0x200000; R(0x40831c)=4096;
   if (enabled==2) R(0x400108)|=1; /* unrelated GR trap mixed in */
   if (enabled==3) hw.inject=DOWN; /* MC refuses the reset */
   if (enabled!=1 || (i==3 && !expire)) {
     assert(gpu_sync(&dev)<0 && dev.s.lost && dev.pending && dev.resets==i);
     return;
   }
   assert(!gpu_sync(&dev) && dev.resets==i+1 && !dev.s.lost && !dev.pending);
   assert(gpu_request(&dev,id,&w,sizeof w,NULL,0)==TVK_E_BATCH);
   w.flags=0;
   assert(gpu_request(&dev,id,&w,sizeof w,NULL,0)==TVK_E_BATCH);
   assert(!gpu_request(&dev,id,&s,sizeof s,&sr,sizeof sr));
   assert(!gpu_sync(&dev) && hw.sub[0]==TVK_CLASS_M2MF);
   assert(!gpu_request(&dev,id,&w,sizeof w,NULL,0));
 }
 assert(!gpu_close(&dev,id));
}

void faults(const int *alloc,const int *calls) {
 test_shader_fault(2,0); test_shader_fault(3,0); test_shader_fault(0,0); test_shader_fault(1,0); test_shader_fault(1,1);
 puts("passed shader recovery, both WAIT modes, next PUT, sliding limit and opt-out");
 test_sizes_and_close();
 puts("passed boot levels, unsafe display, bad sizes, double close");
 loss(STALL,GET); loss(MISS,0x4068000); loss(MMU,FAULT);
 loss(CORRUPT,FAULT); loss(HANG_TLB,0x100c80);
 loss(UNOWNED,FAULT); loss(READONLY,FAULT);
 boot(3);
 hw.inject=DOWN;
 assert(replay(5)!=0 && dev.s.lost && dev.s.reason==0x200);
 puts("passed stalled GET, missing fence, MMU, substituted PTE, TLB timeout, unowned and read-only copy targets, teardown failure");
 boot(3); R(0x406800)=0x80000004; /* as the test Mac came up after the panic of 2026-12-30 */
 assert(!replay(5) && !dev.s.lost);
 boot(3); R(0x400108)=2; R(0x406800)=0x80000002; /* an M2MF fault that outlived the restart of 2026-12-31 */
 assert(!replay(5) && !dev.s.lost);
 boot(3); R(0x406800)=0x80000014;
 assert(replay(5)!=0 && dev.s.lost && dev.s.reason==0x106);
 puts("passed start after a crash and refusal of an unknown residue");
 boot(3);
 int failures=0,deaths=0;
 for (int test=1;test<=7;test++) {
   for (int i=1;i<=alloc[test];i++) {
     allocations=0; fail_at=i;
     assert(replay(test)!=0 && allocations>=i);
     expect_no_clients(); failures++;
   }
   fail_at=0;
   for (int i=1;i<=calls[test];i++) {
     events=0; die_at=i;
     unsigned kills=hw.kills;
     assert(replay(test)!=0 && events>=i && hw.kills>kills);
     expect_no_clients(); deaths++;
   }
   die_at=0;
   assert(!replay(test)); expect_no_clients();
 }
 printf("passed %d allocation failures and %d client deaths across tests 1-7\n",failures,deaths);
}

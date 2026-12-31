/* Deterministic virtual clock and MMIO effects. A PUT only queues work.
 * The next GET read consumes it, including when close must drain first. */
#include "fake.h"
struct chip hw;
struct gpu dev;

static uint32_t read_reg(void *p,uint32_t a) {
 assert(p==&hw && !(a&3) && a<sizeof(hw.regs));
 if (a==GET && hw.scheduled && hw.inject!=STALL) {
   hw.scheduled=0;
   if (hw.inject==MMU) R(FAULT)|=1u<<31;
   else execute();
 }
#ifdef TVK_SHARE_TEST
 extern unsigned reads;
 ++reads;
#endif
 if (a==0x100c94) return hw.record[R(FAULT)>>24&7];
 return R(a);
}

static void write_reg(void *p,uint32_t a,uint32_t v) {
 assert(p==&hw && !(a&3) && a<sizeof(hw.regs));
#ifdef TVK_SHARE_TEST
 extern unsigned regWrites,fifoResets;
 ++regWrites;
 extern unsigned deathAt,deathQueued;
 if (regWrites==deathAt) deathQueued=1; /* close waits on the outer device lock */
 if (a==0x200 && !(v&256)) ++fifoResets;
#endif
 trace('W',a,v);
 hw.writes++;
 if (a>=0x2600 && a<0x2800) {
   assert(hw.reset==2);
   if (a!=SLOT) assert(v==0);
   if (hw.slots<128) {
     assert(!v && !R(0x2500));
     assert(R(a)!=0); /* seeded with noise */
     ++hw.slots;
   }
   if (v>>31) {
     assert(!hw.bind && hw.slots==128 && R(a)==(v&0x7fffffff));
     hw.bind=1;
     hw.gr_pc=0;
     memset(hw.state,0,sizeof(hw.state));
     memset(hw.sub,0,sizeof(hw.sub));
     R(GET)=R(PUT)=0;
   } else if (a==SLOT) {
#ifdef TVK_SHARE_TEST
     if (!R(0x2500) && !v) hw.scheduled=0; /* reset cancels pending PUT */
#endif
     assert(!hw.scheduled);
     hw.bind=0;
   }
 }
 switch (a) {
 case 0x200:
   if (hw.inject==DOWN && (R(a)&0x201000)==0x201000 && !(v&0x201000)) return;
   assert(!((R(a)^v)&~0x201100u));
   if (!(v&0x201000)) R(0x400100)=R(0x400108)=R(0x40831c)=0;
   if (!(v&256)) {
     hw.reset=1; hw.slots=0;
     for (unsigned i=0;i<128;i++) R(0x2600+4*i)=0x345+i;
     R(0x2520)=0x7f007f;
     R(0x32ec)=R(0x32f4)=R(GET)=R(PUT)=0;
   } else if (hw.reset==1) hw.reset=2;
   break;
 case 0x2500:
   if (v&1) assert(hw.reset==2 && hw.slots==128);
   break;
 case 0x32ec:
   assert(v<=1 && R(0x32f4)==0x4062);
   if (v) assert(hw.bind && *phys(R(0x32f4)<<12)==1);
   break;
 case 0x100c90: /* bit 31 stays until a 1 is written to it */
   v=(v&0x7fffffff)|(v>>31 ? 0 : R(a)&0x80000000); break;
 case 0x1100: case 0x2100: case 0x400100: case 0x400108:
   R(a)&=~v; return;
 case 0x400324: hw.uploads=v; break;
 case 0x400328: ++hw.uploads; break;
 case 0x100c80:
#ifdef TVK_SHARE_TEST
   extern unsigned invalidations;
   assert(v==1);
   ++invalidations;
#endif
   v=hw.inject==HANG_TLB ? 1 : 0; break;
 case 0x70000: v=0; break;
 case PUT:
   assert(hw.bind && R(0x32ec)==1 && !hw.scheduled && hw.uploads==152);
   assert(R(0x2500)&1);
   hw.scheduled=1; break;
 default: if (a>=0x400000 && v==0xc0000000) v=0;
 }
 R(a)=v;
}

static uint32_t load_word(void *p,uint32_t a) {
 assert(p==&hw);
 return *phys(a);
}
static void store_word(void *p,uint32_t a,uint32_t v) {
 assert(p==&hw);
 trace('M',a,v); hw.writes++;
 *phys(a)=v;
}
static void zero_bytes(void *p,uint32_t a,uint32_t n) {
 assert(p==&hw && n && !(n&3) && a<LIMIT && n<=LIMIT-a);
 trace('Z',a,n); hw.writes++;
 memset(phys(a),0,n);
}
static uint64_t now(void *p) { assert(p==&hw); return hw.ns; }
static void delay(void *p,uint32_t us) { assert(p==&hw); hw.ns+=1000ull*us; }
static int safe(void *p) { assert(p==&hw); return hw.inject==UNSAFE; }

void boot(unsigned level) {
 assert(!hw.trace);
 memset(&hw,0,sizeof(hw)); memset(&dev,0,sizeof(dev));
 memset(hw.ram,0xcd,sizeof(hw.ram));
 hw.ns=1000000;
 R(0)=0x0af000a2;
 R(0x200)=0xc0912111;
 R(0x100e10)=0xaf000;
 R(0x100e14)=0x10000;
 R(0x1540)=0xf7030003;
 R(0x2500)=2; R(0x2520)=0x7f007f;
 R(0x1100)=8; R(0x400108)=3; R(0x406800)=0x80000006;
 R(0x400500)=0x10000000;
 for (unsigned i=1;i<128;i++) R(0x2600+4*i)=0xfda42+i;
 R(0x2600)=0x800fda42;
 const struct gpu_io io={&hw,read_reg,write_reg,load_word,store_word,zero_bytes,now,delay,safe};
 assert(gpu_init(&dev,&io,level)==0);
 assert(!hw.writes);
}

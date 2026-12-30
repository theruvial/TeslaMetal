/* Native integration with the Mac raw workloads and no Mac SDK. */
#include "fake.h"
#include "raw.h"
void faults(const int *,const int *);
/* A single live SYS allocation suffices for the raw sequence. Deliberate
 * holes exercise high PTE bits, with no shadow transfers for these pages. */
static struct gpu_system run;
static uint64_t bus[256];
static struct gpu_system *wire(void *ctx,uint32_t n) {
 assert(ctx==&hw && !hw.wired && n<=sizeof(hw.sys));
 hw.wired=n;
 memset(hw.sys,0,n);
 for (unsigned i=0;i<n/4096;i++) bus[i]=0x201000000ull+3ull*i*4096;
 run.dma=bus;
 return &run;
}
static int unwire(struct gpu_system *s) {
 assert(s==&run && hw.wired && !hw.scheduled && !dev.s.lost);
 for (unsigned i=0;i<hw.wired/4096;i++)
   assert(!*phys(0x4180000+8*i) && !*phys(0x4180004+8*i));
 memset(hw.sys,0xdd,hw.wired);
 hw.wired=0;
 return 0;
}
int main(int argc,char **argv) {
 setbuf(stdout,NULL);
 extern void test_large_draws_preserve_fifo_order(void);
 test_large_draws_preserve_fifo_order();
 int alloc[8],calls[8]; boot(3);
 if (argc==2) { hw.trace=fopen(argv[1],"wb"); assert(hw.trace); }
 for (int i=1;i<=7;i++) {
   allocations=events=0; trace('G',i,0);
   int rc=raw_run(i,i,".",fake_kill);
   if (rc) { printf("failed raw %d rc %d lost %u reason %x\n",i,rc,dev.s.lost,dev.s.reason); return 1; }
   alloc[i]=allocations; calls[i]=events; expect_no_clients();
   printf("passed raw %d\n",i);
 }
 if (hw.trace) { assert(!fclose(hw.trace)); hw.trace=NULL; }
 assert(hw.draws==1 && hw.clears==1 && hw.copies==3 && hw.kills==1);
 faults(alloc,calls);
 boot(3);
 assert(!raw_system(".",0) && raw_system(".",1));
 hw.enabled=1;
 gpu_enable_system(&dev,1,wire,unwire);
 int rc=raw_system(".",1);
 if(rc) { printf("SYS failed %d lost %u reason %x\n",rc,dev.s.lost,dev.s.reason); return 1; }
 expect_no_clients();
 assert(!hw.wired && hw.copies==6);
 puts("passed raw 8-12 over scattered SYS pages");
 for (int i=0;i<3;i++) {
   hw.inject=(enum injection)(BEFORE_SYS+i);
   assert(raw_run(9+i,9+i,"faults",NULL)!=0 && !hw.wired);
   expect_no_clients();
 }
 hw.inject=NONE;
 assert(!raw_run(1,7,"enabled",fake_kill));
 expect_no_clients();
 puts("rejected guard and readback mutations, passed raw 1-7 with full PT");
 return 0;
}

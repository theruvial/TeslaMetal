/* Executable subset of NV50. Fail closed on any method outside the
 * captured 8697 workload and pitched M2MF. No core translation helpers. */
#include "fake.h"
#include "cl5039.h"
#include "cl826f.h"
#include "nv50_3d.xml.h"
#include <setjmp.h>
static jmp_buf fault;
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"decoder rejected line %d: %s\n",__LINE__,#x); longjmp(fault,1); } } while (0)
#define S(m) hw.state[(m)/4]
#define MEM(a) (*phys(a))

/* MCP77 512 MiB directory index, 128 MiB short table, 4 KiB leaves.
 * Validate the entire translation before using any guest pointer. */
/* Decode the expected bank independently from the driver offset. */
#ifdef TVK_SHARE_TEST
#define BANK ((dev.s.active & 0xffffu) > 1 ? ((dev.s.active & 0xffffu) - 1) * 0x200000u : 0u)
#else
#define BANK 0u
#endif
enum use { USER, WRITE, RING, SUFFIX, RELEASE };
static uint32_t *word(uint64_t va,enum use use) {
 if (va>=0x10000000) {
   REQUIRE(hw.enabled && (use==USER || use==WRITE) && !(va&3) && va-0x10000000<hw.wired);
   REQUIRE(MEM(hw.inst+0x200)==(0x4100003+BANK));
   unsigned leaf=(0x4100000+BANK)+8*(unsigned)(va>>12);
   uint64_t entry=MEM(leaf)|((uint64_t)MEM(leaf+4)<<32);
   REQUIRE((entry&4095)==0x21 && entry>=0x201000000ull);
   uint64_t offset=(entry&~4095ull)-0x201000000ull;
   REQUIRE(!(offset%12288) && offset/12288<hw.wired/4096);
   return hw.sys+offset/12+(va&4095)/4;
 }
 REQUIRE(!(va&3) && va<LIMIT);
 uint32_t page=(uint32_t)va&~4095u;
 if (use==RING) REQUIRE(page==(0x4064000+BANK) || page==(0x4065000+BANK));
 else if (use==SUFFIX) REQUIRE(page==(0x4066000+BANK));
 else if (use==RELEASE) REQUIRE(va==(0x4068000+BANK));
 else REQUIRE(page>=CLIENT && hw.owner[(page-CLIENT)/4096]==dev.s.active && dev.s.active);
 unsigned dir=hw.inst+0x200+8*(unsigned)(va>>29);
 uint32_t pde=MEM(dir);
 REQUIRE(pde==(hw.enabled?(0x4100003+BANK):0x4021023) && !MEM(dir+4));
 unsigned leaf=(pde&~4095u)+8*(page>>12);
 uint32_t pte=MEM(leaf);
 REQUIRE(!MEM(leaf+4) && (pte&~8u)==((page+0xaf000000)|0x31u));
 if (use==WRITE || use==RELEASE) REQUIRE(!(pte&8));
 if (use==RING || use==SUFFIX) REQUIRE(pte&8);
 return phys((pte&~4095u)-0xaf000000+(va&4095));
}

static unsigned object(unsigned key) {
 unsigned ht=MEM(hw.fc+0x80);
 REQUIRE(ht==0x1c000600 && key);
 unsigned slot=0;
 for (unsigned h=key;h;h>>=12) slot^=h&4095;
 for (unsigned i=0;i<4096;i++) {
   unsigned addr=hw.inst+16*(ht&65535)+8*((slot+i)%4096);
   REQUIRE(MEM(addr));
   if (MEM(addr)!=key) continue;
   unsigned ctx=MEM(addr+4);
   REQUIRE((ctx&65535)>=0xe00 && (ctx&65535)<0xe0e);
   unsigned a=hw.inst+16*(ctx&65535);
   if (ctx>>16==16) return MEM(a);
   REQUIRE(!(ctx>>16));
   if (MEM(a)==0x19003d) {
     REQUIRE(MEM(a+8)==(0x406e000+BANK) && MEM(a+4)==(0x406e01f+BANK));
     return 2;
   }
   REQUIRE(MEM(a)==0x7fc0003d && MEM(a+4)==(hw.enabled?0x10100000:LIMIT)-1 && !MEM(a+8));
   return 1;
 }
 REQUIRE(0); return 0;
}
static void copy_method(unsigned m,unsigned v) {
 switch (m) {
 case NV5039_SET_CONTEXT_DMA_NOTIFY: REQUIRE(object(v)==2); break;
 case NV5039_SET_CONTEXT_DMA_BUFFER_IN:
 case NV5039_SET_CONTEXT_DMA_BUFFER_OUT: REQUIRE(object(v)==1); break;
 case NV5039_SET_SRC_MEMORY_LAYOUT:
 case NV5039_SET_DST_MEMORY_LAYOUT: REQUIRE(v==1); break;
 case NV5039_OFFSET_IN_UPPER: case NV5039_OFFSET_OUT_UPPER:
 case NV5039_NO_OPERATION: REQUIRE(!v); break;
 case NV5039_OFFSET_IN: case NV5039_OFFSET_OUT: break;
 case NV5039_PITCH_IN: case NV5039_PITCH_OUT:
 case NV5039_LINE_LENGTH_IN: case NV5039_LINE_COUNT: REQUIRE(v && v<=4096); break;
 case NV5039_FORMAT: REQUIRE(v==0x101); break;
 case NV5039_BUFFER_NOTIFY:
   REQUIRE(!v && S(NV5039_FORMAT)==0x101 && S(NV5039_SET_SRC_MEMORY_LAYOUT)==1 &&
           S(NV5039_SET_DST_MEMORY_LAYOUT)==1 && S(NV5039_SET_CONTEXT_DMA_NOTIFY) &&
           S(NV5039_SET_CONTEXT_DMA_BUFFER_IN) && S(NV5039_SET_CONTEXT_DMA_BUFFER_OUT));
   REQUIRE(!(S(NV5039_LINE_LENGTH_IN)&3));
   for (uint64_t y=0;y<S(NV5039_LINE_COUNT);y++)
     for (unsigned x=0;x<S(NV5039_LINE_LENGTH_IN);x+=4) {
       unsigned value=*word(S(NV5039_OFFSET_IN)+y*S(NV5039_PITCH_IN)+x,USER);
       *word(S(NV5039_OFFSET_OUT)+y*S(NV5039_PITCH_OUT)+x,WRITE)=value;
     }
   // An independent mutation after the copy must fail the raw comparator.
   if (hw.inject==BEFORE_SYS) hw.sys[1023]^=1;
   if (hw.inject==AFTER_SYS) hw.sys[hw.wired/4-1024]^=1;
   if (hw.inject==STALE_SYS) hw.sys[1024]^=1;
   hw.copies++; break;
 default: REQUIRE(0);
 }
 S(m)=v;
}

static float number(uint32_t u) { float f; memcpy(&f,&u,4); return f; }
static void render(int draw) {
 unsigned stride=S(NV50_3D_RT_HORIZ(0))&NV50_3D_RT_HORIZ_WIDTH__MASK;
 uint64_t target=S(NV50_3D_RT_ADDRESS_LOW(0));
 float vx[3]={0},vy[3]={0};
 unsigned color=0;
 if (draw) {
   /* Recognize only the measured passthrough VP and constant FP. */
   static const unsigned code[][8]={
     {0x10000001,0x0423c788,0x10000205,0x0423c788,0x10000409,0x0423c788,0x1000060d,0x0423c789},
     {0x10008001,0x03f80003,0x10008005,3,0x10008009,3,0x1000000d,0x0403c781}
   };
   for (unsigned i=0;i<2;i++) for (unsigned j=0;j<8;j++)
     REQUIRE(*word(S(i?NV50_3D_FP_ADDRESS_LOW:NV50_3D_VP_ADDRESS_LOW)+4*j,USER)==code[i][j]);
   color=0xffff0000;
   for (unsigned i=0;i<3;i++) {
     unsigned a=S(NV50_3D_VERTEX_ARRAY_START_LOW(0))+16*i;
     REQUIRE(*word(a+12,USER)==0x3f800000);
     vx[i]=number(*word(a,USER))*number(S(NV50_3D_VIEWPORT_SCALE_X(0)))+number(S(NV50_3D_VIEWPORT_TRANSLATE_X(0)));
     vy[i]=number(*word(a+4,USER))*number(S(NV50_3D_VIEWPORT_SCALE_Y(0)))+number(S(NV50_3D_VIEWPORT_TRANSLATE_Y(0)));
   }
   hw.draws++;
 } else {
   unsigned shifts[]={16,8,0,24};
   for (int i=0;i<4;i++) if (S(NV50_3D_CLEAR_COLOR(i))) color|=255u<<shifts[i];
   hw.clears++;
 }
 for (unsigned y=0;y<S(NV50_3D_RT_VERT(0));y++)
   for (unsigned x=0;x<stride/4;x++) {
     int inside=1;
     if (draw) for (int i=0;i<3;i++) {
       int j=(i+1)%3;
       if ((vx[j]-vx[i])*(y+.5f-vy[i])<(vy[j]-vy[i])*(x+.5f-vx[i])) inside=0;
     }
     if (inside) *word(target+y*stride+4*x,WRITE)=color;
   }
}
static void graphics(unsigned m,unsigned v) {
 static const struct { unsigned m,v; } golden[]={
 #include "gr.inc"
 };
 REQUIRE(hw.gr_pc<ARRAY_N(golden) && golden[hw.gr_pc].m==m);
 unsigned want=golden[hw.gr_pc++].v;
 if (!m) REQUIRE(object(v)==0x8697);
 else if (want>=CLIENT && want<LIMIT) {
   /* Relocations change between the read-back experiment and this VM. */
   word(v&~3u,USER);
   REQUIRE((v&65535)==(want&65535));
 } else REQUIRE(v==want);
 if (m>=0x180 && m<=0x1dc) REQUIRE(object(v)==(m==0x180?2:1));
 S(m)=v;
 if (m==NV50_3D_CLEAR_BUFFERS) render(0);
 if (m==NV50_3D_VERTEX_END_GL) render(1);
}

static unsigned fetch(unsigned pc,enum use use) {
 unsigned v=*word(pc,use);
 trace('P',pc,v); return v;
}
static void stream(unsigned start,unsigned bytes,enum use use) {
 unsigned end=start+bytes;
 REQUIRE(bytes && !(bytes&3) && end>start && end<=LIMIT);
 static const unsigned release[]={NV826F_SET_CONTEXT_DMA_SEMAPHORE,NV826F_SEMAPHOREA,
   NV826F_SEMAPHOREB,NV826F_SEMAPHOREC,NV826F_SEMAPHORED};
 unsigned index=0,payload=0;
 for (unsigned pc=start;pc<end;) {
   unsigned h=fetch(pc,use); pc+=4;
   if (!h) { REQUIRE(start!=(0x4066080+BANK)); continue; }
   unsigned sub=(h>>13)&7, n=h>>18,m=h&8191;
   REQUIRE(!(h&0xe0030003) && n && n<=(end-pc)/4 && m+n*4<=8192);
   for (unsigned i=0;i<n;i++,m+=4,pc+=4) {
     unsigned v=fetch(pc,use);
     if (use==SUFFIX && start==(0x4066000+BANK)) {
       if (!m) hw.sub[sub]=object(v); /* engines attached again after a switch */
       else if (hw.sub[sub]==0x5039) copy_method(m,v);
       else REQUIRE(hw.sub[sub]==0x8697);
     } else if (use==SUFFIX) {
       REQUIRE(!sub && index<ARRAY_N(release) && m==release[index++]);
       switch (m) {
       case NV826F_SET_CONTEXT_DMA_SEMAPHORE: REQUIRE(object(v)==1); break;
       case NV826F_SEMAPHOREA: REQUIRE(!v); break;
       case NV826F_SEMAPHOREB: REQUIRE(v==(0x4068000+BANK)); break;
       case NV826F_SEMAPHOREC: REQUIRE(v); payload=v; break;
       case NV826F_SEMAPHORED:
         REQUIRE(v==NV826F_SEMAPHORED_OPERATION_RELEASE);
         if (hw.inject!=MISS) *word((0x4068000+BANK),RELEASE)=payload;
       }
     } else {
       if (!m) hw.sub[sub]=object(v);
       if (hw.sub[sub]==0x8697) graphics(m,v);
       else { REQUIRE(hw.sub[sub]==0x5039); if (m) copy_method(m,v); }
     }
   }
 }
 if (start==(0x4066080+BANK)) REQUIRE(index==ARRAY_N(release));
}
void execute(void) {
 if (setjmp(fault)) { R(FAULT)|=1u<<31; hw.denied++; return; }
 hw.fc=R(SLOT)<<8;
 REQUIRE(hw.fc==(0x4014200+BANK));
 hw.inst=MEM(hw.fc+0x98)<<12;
 REQUIRE(hw.inst==(0x4010000+BANK) && MEM(hw.fc+0x48)==0xe00);
 REQUIRE(MEM(hw.inst+0xe000)==0x7fc00002 && MEM(hw.inst+0xe004)==LIMIT-1);
 unsigned base=MEM(hw.fc+0x50),cfg=MEM(hw.fc+0x54);
 REQUIRE(cfg==(10u<<16) && base==(0x4064000+BANK) && R(PUT)<1024 && R(GET)<1024);
 unsigned mask=(1u<<(cfg>>16))-1;
 while (R(GET)!=R(PUT)) {
   unsigned addr=base+8*R(GET), start=*word(addr,RING), hi=*word(addr+4,RING);
   REQUIRE(!(hi&0x800003ff));
   if (hw.inject==CORRUPT && start>=CLIENT) MEM(0x4021000+8*(start>>12))=0xaf010031;
   if (start>=CLIENT && (hw.inject==UNOWNED || hw.inject==READONLY)) {
     /* Perturb raw 5 before fetch, without bypassing the packet parser. */
     uint32_t *push=word(start,USER);
     REQUIRE(hi==96*256 && (push[13]&8191)==NV5039_OFFSET_IN);
     if (hw.inject==UNOWNED) {
       push[15]=LIMIT-4096;
       MEM(0x4021000+8*(push[15]>>12))=(0xaf000000+push[15])|0x31;
     } else {
       REQUIRE(push[15]>=CLIENT && push[15]<LIMIT);
       MEM(0x4021000+8*(push[15]>>12))|=8;
     }
   }
   unsigned next=(R(GET)+1)&mask;
   if (next==R(PUT)) REQUIRE(start==(0x4066080+BANK) && hi==28*256);
   else if (start<CLIENT+BANK) REQUIRE(start==(0x4066000+BANK) && hi==128*256 && !R(GET));
   /* Long index packets span descriptors. Compare every fetched word
    * with the unfragmented stream, retaining real suffix/fence handling. */
   extern const uint32_t *expected_stream, *expected_end;
   if (expected_stream && start>=CLIENT) {
     for (unsigned i=0;i<(hi>>8);i+=4) {
       REQUIRE(expected_stream<expected_end);
       REQUIRE(fetch(start+i,USER)==*expected_stream++);
     }
   } else stream(start,hi>>8,start<CLIENT+BANK?SUFFIX:USER);
   R(GET)=next; hw.decoded++;
 }
}

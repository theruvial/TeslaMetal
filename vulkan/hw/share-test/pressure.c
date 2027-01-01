/* Two programs fill the full 184 MiB arena and the wired window at once, at
 * the test Mac's own sizes, with pictures moving out and back (2026-12-30).
 * Every page carries a tag that says whose it is. Tags are read back through
 * an independent walk of each program's page table. No real MMIO or wiring. */
#include "fake.h"
#include <stdlib.h>
enum { M=1<<20, PAGE=4096, ARENA=64*M+184*M, BANK=3*M, TABLE=65*M,
       DMA_PAGES=(128+384+64)*M/PAGE, LIVE=300, OWNED=GPU_MOVE_END/PAGE };
#define DMA_BASE 0x200000000ull
#define HEADER(q,op) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(q),0}
#define CHECK(c) do {if(!(c)){fprintf(stderr,"failed: %s, line %d step %u lost %x\n",#c,__LINE__,step,dev.s.reason);exit(1);}}while(0)
#define CALL(role,q,r) gpu_shared_request(&dev,dev.share.owner[role].id,&(q),sizeof(q),&(r),sizeof(r))
static unsigned step,rng=1,serial,pins;
/* What the shared chip simulator asks a sharing test for. */
unsigned waits,reads,regWrites,fifoResets,invalidations,deathAt,deathQueued;
static uint32_t upper[(ARENA-LIMIT)/4];
static uint32_t dmaWord[DMA_PAGES],freeDma[DMA_PAGES],dmaFree;
static uint8_t dmaUsed[DMA_PAGES];
struct item { struct tvk_buffer_reply r; uint32_t tag; };
static struct item live[GPU_OWNERS][LIVE],ring[GPU_OWNERS];
static unsigned count[GPU_OWNERS],line[GPU_OWNERS],places=2;
static struct tvk_submit_req batch;

static uint32_t *ram(uint32_t a) {
    CHECK(a>=BASE && a<ARENA && !(a&3));
    return a<LIMIT ? phys(a) : upper+(a-LIMIT)/4;
}
static uint32_t load(void *c,uint32_t a) { (void)c; return *ram(a); }
static void store(void *c,uint32_t a,uint32_t v) { (void)c; *ram(a)=v; }
static void clear(void *c,uint32_t a,uint32_t n) { (void)c; for (;n;n-=4,a+=4) *ram(a)=0; }
static unsigned pick(unsigned n) { rng=rng*1664525u+1013904223u; return (rng>>8)%n; }

static struct gpu_system *wire(void *c,uint32_t n) {
    (void)c;
    if (dmaFree<n/PAGE) return NULL;
    struct gpu_system *s=calloc(1,sizeof *s+8*(n/PAGE));
    CHECK(s);
    s->dma=(uint64_t *)(s+1); s->size=n;
    for (unsigned i=0;i<n/PAGE;i++) {
        unsigned k=freeDma[--dmaFree];
        CHECK(!dmaUsed[k]);
        dmaUsed[k]=1; dmaWord[k]=0;
        s->dma[i]=DMA_BASE+(uint64_t)PAGE*k;
    }
    ++pins;
    return s;
}
static uint32_t *dma(uint64_t a) {
    CHECK(a>=DMA_BASE && a<DMA_BASE+(uint64_t)PAGE*DMA_PAGES);
    unsigned k=(unsigned)((a-DMA_BASE)/PAGE);
    CHECK(dmaUsed[k]);
    return dmaWord+k;
}
static int unwire(struct gpu_system *s) {
    CHECK(pins && !dev.pending);
    for (unsigned i=0;i<s->size/PAGE;i++) {
        unsigned k=(unsigned)(dma(s->dma[i])-dmaWord);
        dmaUsed[k]=0; freeDma[dmaFree++]=k;
    }
    --pins; free(s);
    return 0;
}
static int copy(void *c,uint32_t a,struct gpu_system *s,uint32_t off,int out) {
    (void)c;
    CHECK(a>=70*M && off<s->size && !dev.pending);
    uint32_t *w=dma(s->dma[off/PAGE]);
    if (out) *w=*ram(a); else *ram(a)=*w;
    return 0;
}
static unsigned now_role(void) {
    for (unsigned i=0;i<places;i++) if (dev.s.active==dev.share.owner[i].id) return i;
    CHECK(0); return 0;
}
/* The word at an address as that program's own page table sees it. */
static uint32_t *see(unsigned role,uint64_t va) {
    uint32_t e=TABLE+role*BANK+(uint32_t)(va/PAGE)*8;
    uint32_t low=*ram(e),high=*ram(e+4);
    if (!(low&1)) return NULL;
    uint64_t a=((uint64_t)(high&255)<<32)|(low&~4095u);
    return a>=DMA_BASE ? dma(a) : ram((uint32_t)(a-GPU_PHYS));
}
void execute(void) {
    unsigned off=now_role()*BANK, slot=(R(PUT)-1)&1023;
    uint32_t suffix=*ram(GPU_IB+off+slot*8);
    CHECK(suffix>=GPU_PUSH+off && suffix<GPU_PUSH+off+2*PAGE && *ram(suffix+16)==GPU_SEM+off);
    *ram(GPU_SEM+off)=*ram(suffix+20);
    R(GET)=R(PUT);
}

static void verify(unsigned role,const struct item *i) {
    for (uint64_t p=0;p<i->r.size;p+=PAGE) {
        uint32_t *w=see(role,i->r.gpu_va+p);
        CHECK(w && *w==i->tag);
    }
}
static int create(unsigned role,uint32_t size,uint32_t kind,uint32_t flags) {
    struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=size,.align=kind?65536:4096,
        .domain=flags?TVK_DOMAIN_GART:TVK_DOMAIN_VRAM,.kind=kind,.flags=flags};
    struct item *i=&live[role][count[role]];
    if (count[role]==LIVE) return TVK_E_QUOTA;
    int rc=CALL(role,q,i->r);
    CHECK(!dev.s.lost && (!rc || rc==TVK_E_QUOTA || rc==TVK_E_NOMEM));
    if (rc) return rc;
    i->tag=(role+1)<<28|++serial;
    for (uint64_t p=0;p<i->r.size;p+=PAGE) {
        uint32_t *w=see(role,i->r.gpu_va+p);
        CHECK(w && !*w); /* mapped, and nothing left from an earlier owner */
        *w=i->tag;
    }
    count[role]++;
    return 0;
}
static void destroy(unsigned role,unsigned n) {
    struct item *i=&live[role][n];
    uint64_t va=i->r.gpu_va;
    struct tvk_handle_req q={.hdr=HEADER(q,BUFFER_CLOSE),.handle=i->r.handle};
    CHECK(!gpu_shared_request(&dev,dev.share.owner[role].id,&q,sizeof q,NULL,0));
    CHECK(!see(role,va));
    *i=live[role][--count[role]];
}
static void submit_at(unsigned role,unsigned start) {
    memset(&batch,0,sizeof batch);
    batch.hdr=(struct tvk_hdr)HEADER(batch,SUBMIT);
    batch.channel=line[role]; batch.push_count=1;
    batch.buffers[0]=(struct tvk_submit_buffer){ring[role].r.handle,1};
    batch.pushes[0].length=64;
    unsigned n=1;
    for (unsigned i=start;i<count[role] && n<9;i++,n++)
        batch.buffers[n]=(struct tvk_submit_buffer){live[role][i].r.handle,3};
    batch.buffer_count=n;
    struct tvk_submit_reply r;
    int rc=CALL(role,batch,r);
    CHECK(!rc && dev.pending);
    for (unsigned i=0;i+1<n;i++) verify(role,&live[role][start+i]);
}
static void submit(unsigned role) { submit_at(role,pick(count[role]+1)); }
static void join(unsigned role) {
    CHECK(!gpu_enroll(&dev,role));
    CHECK(!create(role,PAGE,0,0));
    ring[role]=live[role][0]; count[role]=0;
    struct tvk_channel_create_req q={.hdr=HEADER(q,CHANNEL_CREATE),.object_count=1,.objects={{0xbeef5097,TVK_CLASS_3D}}};
    struct tvk_channel_reply r;
    int rc=CALL(role,q,r);
    if (rc) fprintf(stderr,"channel rc %d\n",rc);
    CHECK(!rc);
    line[role]=r.channel;
}
/* No page belongs to both tables, whatever moved where. */
static void apart(void) {
    static uint8_t seen[(ARENA-BASE)/PAGE],bus[DMA_PAGES];
    memset(seen,0,sizeof seen); memset(bus,0,sizeof bus);
    for (unsigned role=0;role<places;role++) {
        for (unsigned p=(64+3*places)*M/PAGE;p<OWNED;p++) {
            uint32_t *w=see(role,(uint64_t)p*PAGE);
            if (!w) continue;
            uint8_t *mark;
            if (w>=dmaWord && w<dmaWord+DMA_PAGES) mark=bus+(w-dmaWord);
            else mark=seen+(w>=upper && w<upper+ARRAY_N(upper) ? (LIMIT-BASE)/PAGE+(w-upper)/1024 : (w-hw.ram)/1024);
            CHECK(!*mark || *mark==role+1);
            *mark=(uint8_t)(role+1);
        }
        verify(role,&ring[role]);
        for (unsigned i=0;i<count[role];i++) verify(role,&live[role][i]);
    }
}
static uint64_t fill(unsigned role,unsigned kind,uint32_t flags) {
    uint64_t bytes=0;
    uint32_t size=2*M;
    while (size>=65536) {
        if (create(role,size,kind,flags)) size/=2;
        else bytes+=size;
    }
    return bytes;
}
static void empty(void) { for (unsigned r=0;r<places;r++) while (count[r]) destroy(r,count[r]-1); }
/* The same with a player of our own beside the app (2027-01-01). */
static void with_a_player(unsigned steps) {
    join(0); join(1);
    /* An app alone fills all it may, as Patina can. A player that comes now still gets enough for 720p. */
    uint64_t app=fill(1,0,0);
    join(2);
    uint64_t player=fill(2,0,0),desk=fill(0,0,0);
    printf("linear, app first: app %llu MiB, player %llu MiB, then desktop %llu MiB\n",app/M,player/M,desk/M);
    CHECK(app>=100*M && player>=15*M && player<=40*M && desk>=15*M);
    apart(); empty();
    /* With the player there first the app leaves it room for 1080p. */
    app=fill(1,0,0); player=fill(2,0,0);
    printf("player there first: app %llu MiB, player %llu MiB, %llu left\n",app/M,player/M,(unsigned long long)gpu_arena_free(&dev)/M);
    CHECK(app>=56*M && player>=36*M && player<=40*M && gpu_arena_free(&dev)>=27*M);
    apart(); empty();
    /* Both together never touch the desktop's half of the wired pages. */
    app=fill(1,0,TVK_BUF_SYSTEM); player=fill(2,0,TVK_BUF_SYSTEM); desk=fill(0,0,TVK_BUF_SYSTEM);
    printf("wired: app %llu MiB, player %llu MiB, desktop %llu MiB\n",app/M,player/M,desk/M);
    CHECK(app>=60*M && player>=7*M && app+player<=72*M && desk>=55*M);
    apart(); empty();
    player=fill(2,0,TVK_BUF_SYSTEM); app=fill(1,0,TVK_BUF_SYSTEM);
    CHECK(player>=31*M && player<=32*M && app>=31*M && app+player<=64*M);
    apart(); empty();
    unsigned batches=0,deaths=0;
    for (step=1;step<=steps;step++) {
        unsigned role=pick(3),what=pick(100);
        if (what<45) {
            uint32_t size=PAGE<<pick(11),kind=pick(3)?0x70:0;
            if (kind && size<65536) size=65536;
            create(role,size,kind,!kind && pick(2)?TVK_BUF_SYSTEM:0);
        } else if (what<60) { if (count[role]) destroy(role,pick(count[role])); }
        else if (what<99) { submit(role); ++batches; }
        else if (!pick(4)) {
            role=1+pick(2); submit(role); ++batches;
            CHECK(!gpu_depart(&dev,role));
            count[role]=0; join(role); ++deaths;
        }
        CHECK(!dev.s.lost);
        if (!(step%100)) apart();
    }
    apart();
    printf("%u steps, %u batches, %u deaths, moves out %llu back %llu\n",steps,batches,deaths,
           (unsigned long long)dev.core.moves_out,(unsigned long long)dev.core.moves_back);
    CHECK(deaths && dev.core.moves_out);
    CHECK(!gpu_depart(&dev,1) && !gpu_depart(&dev,2) && !gpu_depart(&dev,0) && !pins && dmaFree==DMA_PAGES);
    puts("passed three programs under memory pressure");
}
int main(int argc,char **argv) {
    unsigned steps=argc>1?(unsigned)atoi(argv[1]):6000;
    if (argc>2) places=3;
    boot(3);
    struct gpu_io io=dev.io;
    io.load=load; io.store=store; io.zero=clear;
    memset(upper,0xcd,sizeof upper);
    CHECK(!gpu_init_limit(&dev,&io,3,ARENA));
    for (dmaFree=0;dmaFree<DMA_PAGES;dmaFree++) freeDma[dmaFree]=dmaFree;
    dev.recover=1; dev.scatter_mode=1;
    dev.core.spill_images=dev.core.move_images=1;
    dev.core.move_limit=384ull*M;
    gpu_enable_system(&dev,128,wire,unwire);
    dev.move_copy=copy;
    dev.share.owners=places;
    CHECK(!gpu_show_enable(&dev) && !gpu_share_enable(&dev,1) && dev.limit==ARENA);
    if (places==3) { with_a_player(steps); return 0; }
    join(0); join(1);
    /* The app takes all it can first. The desktop must still get its share. */
    uint64_t app=fill(1,0,0);
    uint64_t desk=fill(0,0,0);
    printf("linear, app first: app %llu MiB, then desktop %llu MiB\n",app/M,desk/M);
    CHECK(app>=110*M && app<=127*M && desk>=50*M);
    apart();
    for (unsigned r=0;r<2;r++) while (count[r]) destroy(r,count[r]-1);
    /* The app borrows what the desktop leaves, but never the last fifth. */
    for (desk=0;desk<70*M;desk+=M) CHECK(!create(0,M,0,0));
    app=fill(1,0,0);
    uint64_t left=gpu_arena_free(&dev);
    printf("desktop holds %llu MiB: app %llu MiB, %llu left\n",desk/M,app/M,left/M);
    CHECK(app>=68*M && left>=27*M);
    for (;desk<96*M;desk+=M) CHECK(!create(0,M,0,0));
    apart();
    for (unsigned r=0;r<2;r++) while (count[r]) destroy(r,count[r]-1);
    app=fill(1,0,TVK_BUF_SYSTEM); desk=fill(0,0,TVK_BUF_SYSTEM);
    printf("wired, app first: app %llu MiB, then desktop %llu MiB\n",app/M,desk/M);
    CHECK(app<=64*M && desk>=60*M);
    apart();
    for (unsigned r=0;r<2;r++) while (count[r]) destroy(r,count[r]-1);
    app=fill(1,0x70,0); submit(1);
    desk=fill(0,0x70,0);
    printf("pictures, app first: app %llu MiB, then desktop %llu MiB\n",app/M,desk/M);
    CHECK(desk>=110*M);
    apart();
    for (unsigned r=0;r<2;r++) while (count[r]) destroy(r,count[r]-1);
    /* An app that has drawn with its pictures gets room for more: the old
     * ones move out. The early limit refused it at 59 MiB (2026-12-31). */
    uint64_t moved=dev.core.moves_out;
    for (app=0;count[1]<250 && !create(1,2*M,0x70,0);app+=2*M) { submit_at(1,count[1]-1); CHECK(!gpu_sync(&dev)); }
    uint64_t in_arena=0;
    for (unsigned i=0;i<dev.core.object_count;i++) {
        const struct tvk_object *o=&dev.objects[i];
        if (o->used && !o->moved && !(o->flags&TVK_BUF_SYSTEM) && o->client+1==(dev.share.owner[GPU_APP].id&65535)) in_arena+=o->size;
    }
    moved=dev.core.moves_out-moved;
    printf("drawn pictures: app %llu MiB, %llu of them in the arena, %llu moved out\n",app/M,in_arena/M,moved);
    CHECK(app>=290*M && app<=(119+192+64)*M && in_arena<=119*M && moved);
    /* Full or not, small buffers still come: Apple's OpenGL ends the program over one refused 4 KiB (2026-12-31). */
    for (unsigned i=0;i<20;i++) CHECK(!create(1,i&1?PAGE:256*1024,0,0));
    desk=fill(0,0x70,0);
    CHECK(desk>=110*M);
    apart();
    for (unsigned r=0;r<2;r++) while (count[r]) destroy(r,count[r]-1);
    /* The arena full of drawn pictures, with room left to move them. The driver's own command memory asks for the
     * other domain but lives in the same arena, so it may push old pictures out as well. It could not (2026-12-31). */
    for (app=0;app<160*M;app+=2*M) { CHECK(!create(1,2*M,0x70,0)); submit_at(1,count[1]-1); CHECK(!gpu_sync(&dev)); }
    for (unsigned i=0;i<16;i++) {
        struct tvk_buffer_create_req q={.hdr=HEADER(q,BUFFER_CREATE),.size=M,.align=4096,.domain=TVK_DOMAIN_GART};
        struct item *t=&live[1][count[1]];
        CHECK(count[1]<LIVE && !CALL(1,q,t->r));
        t->tag=2u<<28|++serial;
        for (uint64_t p=0;p<M;p+=PAGE) { uint32_t *w=see(1,t->r.gpu_va+p); CHECK(w && !*w); *w=t->tag; }
        count[1]++;
    }
    apart();
    unsigned refused[2]={0},batches=0,deaths=0;
    for (step=1;step<=steps;step++) {
        unsigned role=pick(2),what=pick(100);
        if (what<45) {
            uint32_t size=PAGE<<pick(11),kind=pick(3)?0x70:0;
            if (kind && size<65536) size=65536;
            refused[role]+=!!create(role,size,kind,!kind && pick(2)?TVK_BUF_SYSTEM:0);
        } else if (what<60) {
            if (count[role]) destroy(role,pick(count[role]));
        } else if (what<99) { submit(role); ++batches; }
        else if (!pick(4)) {
            /* The app dies in the middle, with a batch still running. */
            submit(1); ++batches;
            CHECK(!gpu_depart(&dev,GPU_APP));
            count[1]=0; join(1); ++deaths;
        }
        CHECK(!dev.s.lost);
        if (!(step%100)) apart();
    }
    apart();
    printf("%u steps, %u batches, %u app deaths, refused desktop %u app %u, moves out %llu back %llu\n",
           steps,batches,deaths,refused[0],refused[1],
           (unsigned long long)dev.core.moves_out,(unsigned long long)dev.core.moves_back);
    CHECK(dev.core.moves_out && dev.core.moves_back && deaths);
    CHECK(!gpu_depart(&dev,1) && !gpu_depart(&dev,0));
    CHECK(!pins && dmaFree==DMA_PAGES);
    puts("passed two programs under memory pressure");
}

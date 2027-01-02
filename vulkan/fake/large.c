/* Test submission size separately from the fake's fixed triangle rasterizer. */
#include "fake.h"
#include "nv50_3d.xml.h"
#include "types.inc"
#define S3D 3
#define TVK_CB_AUX_DRAW_OFFSET 0x700
#define TVK_CB_AUX 127
#define TVK_DEVICE_BO_COUNT 1
#define tvk_device_bos(d,b) ((b)[0].bo = &(struct tvk_bo){0})
#define simple_mtx_lock(m) ((void)0)
#define simple_mtx_unlock(m) ((void)0)
#define list_for_each_entry(t,m,l,f) for (t *m=NULL;m;m=NULL)
#define align(x,n) (((x)+(n)-1)&~((n)-1))
#define util_next_power_of_two(x) (1u << (32-__builtin_clz((unsigned)(x)-1)))
#define util_dynarray_num_elements(a,t) ((a)->n)
#define util_dynarray_begin(a) ((a)->data)
#define util_dynarray_append(a,v) ((a)->data[(a)->n++]=(v))
#define util_dynarray_top_ptr(a,t) (&(a)->data[(a)->n-1])
struct tvk_cmd_buffer {
   int vk, batch_failed;
   bool global_write, usa_global;
   unsigned serialized_end;
   struct { unsigned size; } indirect, stat_cells;
   struct { uint32_t data[800000], n, size; } cmds;
   struct { struct tvk_cmd_ib data[2048]; unsigned n, size; } ibs;
   struct { struct tvk_submit_bo data[2]; unsigned n; } refs;
};
struct tvk_device_memory { struct tvk_bo bo; };
struct tvk_device {
   int vk;
   tvk_dev_t fd;
   struct tvk_channel chan;
   struct tvk_bo ring, big, *running, code, txc;
   uint32_t ring_used, bda_count, txc_dirty;
   bool run_global, run_global_write, restoring, published;
};
typedef int VkResult;
#define VK_SUCCESS 0
static int tvk_restore_state(struct tvk_device *d) { (void)d; abort(); }
static uint32_t *tvk_cmd_space(struct tvk_cmd_buffer *c,unsigned n) {
   c->cmds.n+=n;
   c->cmds.size=4*c->cmds.n;
   assert(c->cmds.n<=ARRAY_N(c->cmds.data));
   return c->cmds.data+c->cmds.n-n;
}
#include "../driver/tvk_borrow.h"
#include "../driver/tvk_inside.h"
/* The locks are empty here, so tvk_bo_borrow and tvk_bo_return do not use their device. */
#pragma clang diagnostic ignored "-Wunused-parameter"
#include "submit.inc"
/* As in checks/sync.c, model the Mesa loss sink. No external waits or signals. */
#define VK_TIMEOUT 2
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t,f)))
#define vk_queue_set_lost(q, ...) (*((q)->base.device)=1, -4)
#define vk_sync_wait_many(...) VK_SUCCESS
#define vk_sync_signal(...) VK_SUCCESS
#define tvk_tls_aplicar(d) 0
#define tvk_debug_volcar(d,c) ((void)0)
struct vk_queue { struct { int *device; } base; };
struct vk_queue_submit {unsigned command_buffer_count, signal_count; int **command_buffers;};
static int range_result;
static int tvk_run_cmd(struct tvk_device *d, struct tvk_cmd_buffer *c) {
   unsigned ib=0;
   return range_result=tvk_run_range(d,c,c,0,c->cmds.n,&ib,c->ibs.n);
}
#include "callback.inc"
static int open_gpu(const void *candidate,void *context) {
   assert(!tvk_io_open(((const struct tvk_candidate *)candidate)->service,context));
   return 1;
}
const uint32_t *expected_stream, *expected_end;
#define TVK_SUBC_3D S3D
#define NV50_GRAPH_SERIALIZE 0x110
#define PUBLIC
typedef struct tvk_cmd_buffer *VkCommandBuffer;
#define VK_FROM_HANDLE(t,v,h) struct t *v=(h)
#define util_dynarray_foreach(a,t,r) for(t *r=(a)->data;r<(a)->data+(a)->n;r++)
#include "close.inc"

static void test_empty_work_skips_the_chip_and_writes_keep_the_wait(
   struct tvk_device *d, struct tvk_cmd_buffer *c, struct tvk_bo *target)
{
   int *commands[]={&c->vk};
   struct vk_queue q={.base.device=&d->vk};
   struct vk_queue_submit work={.command_buffer_count=1,.command_buffers=commands};
   unsigned before=dev.s.submitted;
   tvk_MetalClose1(c);
   assert(!c->cmds.n && !tvk_queue_submit(&q,&work) && dev.s.submitted==before);

   c->refs.n=1;
   c->refs.data[0]=(struct tvk_submit_bo){target,false};
   tvk_cmd_1(c,S3D,NV50_3D_RT_ADDRESS_LOW(0),target->offset);
   tvk_MetalClose1(c);
   assert(c->cmds.n==4 && (c->cmds.data[2]&8191)==NV50_3D_TEX_CACHE_CTL);
   c->refs.data[0].write=true;
   tvk_MetalClose1(c);
   assert(c->cmds.n==8 && (c->cmds.data[4]&8191)==NV50_GRAPH_SERIALIZE);
   tvk_cmd_serialize(c);
   tvk_MetalClose1(c);
   assert(c->cmds.n==12 && (c->cmds.data[10]&8191)==NV50_3D_TEX_CACHE_CTL);
   c->refs.data[0].write=false;
   c->global_write=true;
   tvk_MetalClose1(c);
   assert(c->cmds.n==16 && (c->cmds.data[12]&8191)==NV50_GRAPH_SERIALIZE);
   c->global_write=false;
   tvk_cmd_serialize(c);
   c->indirect.size=1;
   tvk_MetalClose1(c);
   assert(c->cmds.n==22 && (c->cmds.data[18]&8191)==NV50_GRAPH_SERIALIZE);
   c->indirect.size=0;
   c->refs.data[0].write=true;
   expected_stream=c->cmds.data;
   expected_end=expected_stream+c->cmds.n;
   assert(!tvk_queue_submit(&q,&work) && !c->batch_failed && expected_stream==expected_end);
   assert(dev.s.submitted==before+1 && dev.s.completed==dev.s.submitted);
   expected_stream=NULL;
   memset(c,0,sizeof(*c));
}
void test_large_draws_preserve_fifo_order(void) {
   static uint32_t reference[810000];
   static struct tvk_cmd_buffer c;
   struct tvk_device d={0};
   struct tvk_bo target,index;
   boot(3);
   assert(tvk_platform_enumerate(open_gpu,&d.fd)==1);
   assert(!tvk_channel_new(d.fd,&d.chan));
   assert(!tvk_channel_object_new(&d.chan,0xbeef5097,TVK_CLASS_3D));
   assert(!tvk_ring_new(&d,&d.ring,TVK_RING_SIZE));
   assert(!tvk_bo_new(d.fd,1280*800*4,4096,TVK_DOMAIN_VRAM,0,0,&target));
   assert(!tvk_bo_new(d.fd,16384,4096,TVK_DOMAIN_VRAM,0,0,&index));
   assert(!tvk_bo_map(d.fd,&index));
   /* Every index differs from every other, so a draw that reads from a wrong offset does not match the reference. */
   for(unsigned i=0;i<4096;i++) ((unsigned *)index.map)[i]=i;
   test_empty_work_skips_the_chip_and_writes_keep_the_wait(&d,&c,&target);
   c.refs.n=2;
   c.refs.data[0]=(struct tvk_submit_bo){&target,true};
   unsigned failures=0;
   const unsigned sizes[]={120,255,256,289,578,1156};
   for(unsigned mode=0;mode<3;mode++) for(unsigned s=0;s<ARRAY_N(sizes);s++) {
      unsigned draws=sizes[s], passes=s<1?7:21*(draws<289?1:draws/289);
      c.refs.data[1]=(struct tvk_submit_bo){&index,mode==2};
      c.cmds.n=c.ibs.n=0;
      for(unsigned p=0;p<passes;p++) {
         tvk_cmd_1(&c,S3D,NV50_3D_RT_ADDRESS_LOW(0),target.offset);
         for(unsigned i=p*draws/passes;i<(p+1)*draws/passes;i++) {
            /* Model state traffic with NOPs. Load/store keeps the same target. */
            memset(tvk_cmd_space(&c,320),0,320*4);
            struct tvk_draw draw={.indexed=mode!=0,.prim=5,.instances=1,.count=3,
               .isz=4,.ib_offset=i*12,.ib_bo=&index,.draw_id=i};
            tvk_emit_draw_view(&c,&draw,0);
         }
      }
      unsigned at=0,n=0;
      for(unsigned i=0;i<c.cmds.n;i++) {
         reference[n++]=c.cmds.data[i];
         if(at<c.ibs.n && i+1==c.ibs.data[at].at) {
            memcpy(reference+n,(unsigned *)index.map+3*at++,12);
            n+=3;
         }
      }
      expected_stream=reference;
      expected_end=reference+n;
      unsigned before=dev.s.submitted;
      int *commands[]={&c.vk};
      struct vk_queue q={.base.device=&d.vk};
      struct vk_queue_submit work={.command_buffer_count=1,.command_buffers=commands};
      int rc=tvk_queue_submit(&q,&work);
      printf("range %d queue %d user_lost %d failed %d ",range_result,rc,d.vk,c.batch_failed);
      if (d.vk) failures++;
      d.vk=0; /* Independent cases, even after a regression. */
      printf("mode %u passes %u draws %u pushes %u rc %d batches %u lost %u\n",
             mode,passes,draws,2*c.ibs.n+1,rc,(unsigned)dev.s.submitted-before,dev.s.lost);
      if(rc || c.batch_failed || expected_stream!=expected_end || dev.s.lost || dev.s.completed!=dev.s.submitted) failures++;
      expected_stream=NULL;
   }
   assert(!failures);
   tvk_channel_free(&d.chan);
   assert(d.ring.size==TVK_RING_SIZE && d.big.size>TVK_RING_SIZE);
   tvk_bo_free(d.fd,&d.ring);
   tvk_bo_free(d.fd,&d.big);
   tvk_bo_free(d.fd,&index);
   tvk_bo_free(d.fd,&target);
   tvk_platform_close(d.fd);
   expect_no_clients();
}

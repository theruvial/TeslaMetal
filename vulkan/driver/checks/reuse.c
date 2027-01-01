/* Run the production draw encoder with CPU-only objects. No shader compiler or chip. */
#include "../tvk_private.h"
#define tvk_cond_pausa(...) ((void)0) /* no conditional rendering here; a blit or resolve pauses it since 2027-01-01 */
#define tvk_resolve(...) abort()
#define tvk_zs_guardar(...) (abort(),0)
#define tvk_zs_restaurar(...) abort()
#define vk_cmd_set_vertex_binding_strides(...) abort()
/* One thread and no device here. test_device_locks.py checks the locking itself. */
#define simple_mtx_lock(m) ((void)(m))
#define simple_mtx_unlock(m) ((void)(m))
void tvk_report(const char *format,...){abort();}
#define tvk_cmd_upload(...) (abort(),0)
#define tvk_cmd_m2mf_copy(...) abort()
VkResult __vk_errorf(const void *o,VkResult e,const char *f,int n,const char *fmt,...){abort();return e;}
void *util_dynarray_grow_bytes_slow(struct util_dynarray *a,unsigned n){abort();return NULL;}
#include "../tvk_cmd_draw.c"
#include "vk_query_pool.h"
#define tvk_push_set_free(d,p) abort()
#include "boundaries.inc"
int ffs(int n){return __builtin_ffs(n);}
FILE *stderr;
#define CHECK(x) do { if (!(x)) { printf("failed line %d\n",__LINE__); exit(1); } } while (0)
static unsigned refs;
uint32_t *tvk_cmd_space(struct tvk_cmd_buffer *c,uint32_t n) {
   unsigned at=c->cmds.size;
   c->cmds.size+=4*n;
   CHECK(c->cmds.size<=c->cmds.capacity);
   return (uint32_t *)((char *)c->cmds.data+at);
}
void tvk_cmd_ref_bo(struct tvk_cmd_buffer *c,struct tvk_bo *b,bool w){refs++;}
const struct tvk_shader *tvk_const_index_select(struct tvk_cmd_buffer *c,const struct tvk_shader *s,const struct tvk_desc_state *d){return s;}
void tvk_watch_draw(const struct tvk_shader *s,int i){}
void tvk_report(const char *format,...){abort();} /* nothing here links more components than the chip takes */
struct tvk_shader *tvk_fs_vacio(struct tvk_device *d){abort();return 0;}
uint16_t tvk_sampler_tsc_borde(struct tvk_device *d,uint16_t s,uint16_t b){return s;}
uint16_t tvk_memory_ssbo_tic(struct tvk_device *d,struct tvk_device_memory *m){abort();return 0;}
uint16_t tvk_global_tic(struct tvk_device *d){abort();return 0;}
uint16_t tvk_borde_gather(uint16_t k,unsigned c){return k;}
uint16_t tvk_view_gather_tic(struct tvk_device *d,struct tvk_image_view *v,unsigned c){abort();return 0;}
uint16_t tvk_view_unnorm_tic(struct tvk_device *d,struct tvk_image_view *v){abort();return 0;}
const struct tvk_descriptor *tvk_cmd_slot_desc(const struct tvk_desc_state *ds,const struct tvk_slot *slot,uint64_t *addr){
   const struct tvk_descriptor *d=tvk_slot_image_desc(ds,slot);
   *addr=d->addr;
   return d;
}
const struct tvk_format *tvk_format(VkFormat f){
   static const struct tvk_format fmt={.vtx=NV50_3D_VERTEX_ARRAY_ATTRIB_TYPE_FLOAT|NV50_3D_VERTEX_ARRAY_ATTRIB_FORMAT_32_32_32_32};
   return &fmt;
}
static struct tvk_device dev;
static struct tvk_cmd_buffer streams[2];
static unsigned side;
#define cmd streams[side]
static struct tvk_shader vs,fs;
static struct tvk_bo bo;
static uint32_t words[2][2000000];
static struct tvk_cmd_ib indices[2][5000];
static struct tvk_descriptor_set_layout layout;
static struct tvk_descriptor_set *set;
static void setup(void){
   memset(&cmd,0,sizeof(cmd));
   cmd.vk.base.device=&dev.vk;
   cmd.cmds.data=words[side];cmd.cmds.capacity=sizeof(words[side]);
   cmd.ibs.data=indices[side];cmd.ibs.capacity=sizeof(indices[side]);
   cmd.gfx.vs=&vs;cmd.gfx.fs=&fs;
   vs.gfx.out[0].mask=15;vs.gfx.out_nr=2;
   vs.gfx.out[1]=(struct tvk_varying){.sn=5,.mask=15,.hw=4};
   fs.gfx.in_nr=1;fs.gfx.in[0]=vs.gfx.out[1];
   vs.gfx.max_out=8;fs.gfx.max_out=4;
   struct vk_dynamic_graphics_state *d=&cmd.vk.dynamic_graphics_state;
   d->vi=&cmd.dyn_vi;cmd.dyn_vi.attributes_valid=3;
   cmd.dyn_vi.attributes[1].offset=16;d->vi_binding_strides[0]=32;
   cmd.gfx.vb[0].bo=&bo;cmd.gfx.vb[0].addr=0x10000;cmd.gfx.vb[0].size=4096;
   bo.size=4096;cmd.gfx.ib.bo=&bo;cmd.gfx.ib.size=2;
   d->ia.primitive_topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
   d->vp.viewport_count=d->vp.scissor_count=1;
   d->vp.viewports[0]=(VkViewport){0,800,1280,-800,0,1};
   d->vp.scissors[0].extent=(VkExtent2D){1280,800};
   d->cb.color_write_enables=1;d->cb.attachment_count=1;d->cb.attachments[0].write_mask=15;
   d->ms.sample_mask=65535;
   cmd.gfx.rp.active=true;
   if(!set)set=calloc(1,sizeof(*set)+4*sizeof(set->desc[0]));
   layout.desc_count=4;set->layout=&layout;cmd.gfx.d.sets[0]=set;
   set->desc[0]=(struct tvk_descriptor){.bo=&bo,.tic=4,.tsc=3};
   fs.tex_count=fs.smp_count=1;
}
/* Indirect method ports change indexed state, not just the last raw value. */
struct model {
   uint32_t reg[2048], tic[3][16], tsc[3][16], cb[4][16], def[128][3];
   uint32_t push[3][48], aux[1024], address, draws, flushes;
};
static struct model state[2], snapshots[4];
static unsigned seen;
static void method(struct model *m,unsigned a,uint32_t v){
   CHECK(a<8192 && !(a&3));
   for(unsigned i=0;i<3;i++){
      if(a==NV50_3D_BIND_TIC(i)){m->tic[i][(v>>1)&15]=v;return;}
      if(a==NV50_3D_BIND_TSC(i)){m->tsc[i][(v>>4)&15]=v;return;}
   }
   if(a==NV50_3D_SET_PROGRAM_CB){m->cb[(v>>4)&3][(v>>8)&15]=v;return;}
   if(a==NV50_3D_CB_DEF_SET){
      memcpy(m->def[(v>>16)&127],m->reg+NV50_3D_CB_DEF_ADDRESS_HIGH/4,8);
      m->def[(v>>16)&127][2]=v;
      return;
   }
   if(a==NV50_3D_CB_ADDR){m->address=v;return;}
   if(a==NV50_3D_CB_DATA(0)){
      unsigned bank=m->address&127,at=m->address>>8;
      if(bank==127){CHECK(at<1024);m->aux[at]=v;}
      else {CHECK(bank>=123&&bank<=125&&at<48);m->push[bank-123][at]=v;}
      m->address+=256;
      return;
   }
   if(a==NV50_3D_TSC_FLUSH||a==NV50_3D_TIC_FLUSH||a==NV50_3D_CODE_CB_FLUSH)m->flushes++;
   m->reg[a/4]=v;
   if(a==NV50_3D_VERTEX_BEGIN_GL){
      m->draws++;
      CHECK(seen<4);
      if(!side)snapshots[seen]=*m;
      else CHECK(!memcmp(m,&snapshots[seen],sizeof(*m)));
      seen++;
   }
}
static void replay(unsigned i,unsigned end,unsigned ib){
   uint32_t *p=words[side];
   seen=0;
   while(i<end){
      unsigned h=p[i++],a=h&8191,n=(h>>18)&2047;
      CHECK(((h>>13)&7)==S3D);
      if((h&0x30000)==0x30000){
         CHECK(i<end && ib<cmd.ibs.size/sizeof(struct tvk_cmd_ib));
         struct tvk_cmd_ib *b=&indices[side][ib++];
         CHECK(b->at==i+1 && b->bytes==4*p[i]);
         method(&state[side],a,p[i++]);continue;
      }
      CHECK(n && i+n<=end);
      for(unsigned j=0;j<n;j++)method(&state[side],a+((h&0x40000000)?0:j*4),p[i++]);
   }
   CHECK(ib==cmd.ibs.size/sizeof(struct tvk_cmd_ib));
}
static const unsigned blend[][2]={
#include "blend.inc"
};
static struct tvk_cmd_indirect barriers[2][256];
static void test_draw_state_matches_at_every_begin(unsigned mode,unsigned count){
   unsigned seed=1234567;
   memset(state,0,sizeof(state));
   memset(&fs,0,sizeof(fs));
   for(side=0;side<2;side++){
      setup();
      cmd.reuse.enabled=side;
      cmd.indirect.data=barriers[side];
      cmd.indirect.capacity=sizeof(barriers[side]);
   }
   for(unsigned i=0;i<count;i++){
      seed=1664525u*seed+1013904223u;
      unsigned sizes[2],references[2],instances[2];
      for(side=0;side<2;side++){
         struct vk_dynamic_graphics_state *d=&cmd.vk.dynamic_graphics_state;
         unsigned ib=cmd.ibs.size/sizeof(struct tvk_cmd_ib);
         unsigned at=cmd.cmds.size/4;
         refs=0;
         bool indexed=mode==2;
         bool reset=i==0 || (mode==2 && i%255==0);
         d->cb.attachments[0].blend_enable=true;
         if(mode==1){
            unsigned j=i<4?i:i-4;
            if(i<=4 || !(j%38)){tvk_cmd_serialize(&cmd);reset=true;}
            if(i>=4)d->vp.scissors[0]=(VkRect2D){{j%19*64,j/19*128},{48,96}};
            set->desc[0].tic=4+(j&1);
         }
         if(mode==3){
            d->cb.attachments[0].src_color_blend_factor=blend[i][0];
            d->cb.attachments[0].dst_color_blend_factor=blend[i][1];
         }
         if(mode==5){
            static struct tvk_query_pool pool={.stride=16};
            static struct tvk_device_memory memory;
            static struct tvk_buffer indirect={.mem=&memory};
            static const struct tvk_format fmt={.flags=TVK_FMT_STENCIL};
            static struct tvk_image image={.fmt=&fmt};
            static struct tvk_image_view zs={.vk.image=&image.vk};
            static struct tvk_meta_save saved[2];
            cmd.gfx.rp.zs=&zs;
            d->ds.depth.test_enable=true;
            d->ds.depth.write_enable=(seed>>16)&1;
            d->ds.depth.compare_op=seed%8;
            d->ds.stencil.test_enable=(seed>>21)&1;
            switch(i%12){
            case 2: tvk_meta_begin(&cmd,&saved[side]);reset=true;break;
            case 3: tvk_meta_end(&cmd,&saved[side]);reset=true;break;
            case 6:
               tvk_CmdDrawIndirect(tvk_cmd_buffer_to_handle(&cmd),tvk_buffer_to_handle(&indirect),0,1,16);
               reset=true;break;
            case 9:
               /* Simulate a 3D copy overwriting a cached register. */
               tvk_cmd_1(&cmd,S3D,NV50_3D_FP_START_ID,0xdead);
               reset=true;break;
            }
            tvk_CmdWriteTimestamp2(tvk_cmd_buffer_to_handle(&cmd),VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                                   tvk_query_pool_to_handle(&pool),i);
         }
         if(mode==4){
            indexed=(seed>>20)&1;
            switch((seed>>16)%14){
            case 0: fs.code_base=i*256;break;
            case 1: d->vp.viewports[0].width=1+(seed%1280);break;
            case 2: d->vp.scissors[0].extent.width=1+(seed%1280);break;
            case 3: d->rs.cull_mode=seed&3;break;
            case 4: d->cb.blend_constants[2]=(float)i;break;
            case 5: cmd.gfx.vb[0].addr=0x10000+i*32;break;
            case 6: d->ia.primitive_restart_enable=!d->ia.primitive_restart_enable;break;
            case 7: memcpy(cmd.gfx.d.push,&seed,4);break;
            case 8: set->desc[0].tic=1+seed%127;set->desc[0].tsc=1+seed%61;break;
            case 9: fs.ubo_count=1;set->desc[0].addr=0x40000+i*256;set->desc[0].range=256;break;
            case 10: tvk_cmd_serialize(&cmd);reset=true;break;
            case 11:
               if(i%4==0){
                  util_dynarray_append(&cmd.indirect,((struct tvk_cmd_indirect){.ib_at=ib}));
                  reset=true;
               }
               break;
            case 12: cmd.gfx.rp.view_mask=i%2?3:0;break;
            case 13: d->ms.sample_mask=seed&15;break;
            }
         }
         if(indexed)tvk_CmdDrawIndexed(tvk_cmd_buffer_to_handle(&cmd),36,1,0,i%5,0);
         else tvk_CmdDraw(tvk_cmd_buffer_to_handle(&cmd),3,1,0,i%3);
         sizes[side]=cmd.cmds.size/4-at;
         references[side]=refs;
         replay(at,cmd.cmds.size/4,ib);
         instances[side]=seen;
         if(side&&reset)CHECK(sizes[0]==sizes[1]);
      }
      CHECK(instances[0]&&instances[0]==instances[1]);
      CHECK(references[0]==references[1]);
      CHECK(!memcmp(state,state+1,sizeof(state[0])));
   }
   printf("mode %u draws %u words %u -> %u\n",mode,count,streams[0].cmds.size/4,streams[1].cmds.size/4);
   CHECK(streams[1].cmds.size<streams[0].cmds.size);
}
int main(void){
   test_draw_state_matches_at_every_begin(0,300);
   test_draw_state_matches_at_every_begin(1,118);
   test_draw_state_matches_at_every_begin(2,1156);
   test_draw_state_matches_at_every_begin(3,30);
   test_draw_state_matches_at_every_begin(4,3000);
   test_draw_state_matches_at_every_begin(5,600);
   return 0;
}

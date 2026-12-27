/* Replace only framework calls. Keep CPU shadows separate from GPU-visible
 * storage so the real backend must submit and wait to observe results. */
#include "fake.h"
#undef calloc
static const uint8_t pci[]={0xde,0x10,0xa0,8,0,0,2,0,0};
static int remaining;
static uint32_t port;
static struct mapping {
 uint32_t type;
 struct tvk_mapping m;
 void *data;
} maps[1024];

int fail_at,allocations,die_at,events;
static int fail(void) { return ++allocations==fail_at; }
void *tvk_test_calloc(size_t n,size_t bytes) { return fail()?NULL:calloc(n,bytes); }
uint32_t mach_task_self(void) { return 7; }
uint64_t clock_gettime_nsec_np(int c) { assert(c==CLOCK_MONOTONIC); return hw.ns; }
CFMutableDictionaryRef IOServiceMatching(const char *s) {
 assert(!strcmp(s,"TVKGPU")); return fail()?NULL:&remaining;
}
int IOServiceGetMatchingServices(uint32_t p,void *m,uint32_t *it) {
 assert(p==kIOMainPortDefault && m==&remaining); *it=1; remaining=1; return 0;
}
uint32_t IOIteratorNext(uint32_t it) { assert(it==1); return remaining-- ? 2:0; }
int IOObjectRelease(uint32_t obj) { assert(obj==1 || obj==2); return 0; }
int IORegistryEntryGetRegistryEntryID(uint32_t s,uint64_t *id) { assert(s==2); *id=99; return 0; }
CFTypeRef IORegistryEntryCreateCFProperty(uint32_t s,const char *name,void *a,uint32_t opts) {
 assert(s==2 && !strcmp(name,"TVKPCI") && !a && !opts); return fail()?NULL:pci;
}
unsigned CFGetTypeID(CFTypeRef p) { assert(p==pci); return 1; }
unsigned CFDataGetTypeID(void) { return 1; }
long CFDataGetLength(CFTypeRef p) { assert(p==pci); return sizeof(pci); }
const uint8_t *CFDataGetBytePtr(CFTypeRef p) { assert(p==pci); return pci; }
void CFRelease(CFTypeRef p) { assert(p==pci); }

static void drop(struct mapping *b) {
 assert(!tvk_unmapped(&dev.core,b->m.ref));
 if (b->data != hw.sys) free(b->data);
 memset(b,0,sizeof(*b));
}
int IOServiceClose(uint32_t p) {
 if (!port || p!=port) return kIOReturnNoDevice;
 for (unsigned i=0;i<ARRAY_N(maps);i++) if (maps[i].data) drop(&maps[i]);
 int rc=gpu_close(&dev,p);
 assert(!rc || dev.s.lost);
 memset(hw.owner,0,sizeof(hw.owner));
 memset(hw.handle,0,sizeof(hw.handle));
 port=0;
 return 0;
}
int fake_kill(tvk_dev_t p) {
 assert(hw.scheduled && dev.pending);
 hw.kills++;
 return IOServiceClose((uint32_t)p);
}
static int boundary(void) {
 if (++events!=die_at) return 0;
 hw.kills++;
 assert(!IOServiceClose(port));
 return kIOReturnNoDevice;
}
int IOServiceOpen(uint32_t s,uint32_t t,uint32_t type,uint32_t *p) {
 assert(s==2 && t==7 && !type && !port);
 if (fail() || gpu_open(&dev,&port)) return kIOReturnNoMemory;
 int rc=boundary();
 if (!rc) *p=port;
 return rc;
}
int IOConnectMapMemory64(uint32_t p,uint32_t type,uint32_t t,uint64_t *addr,uint64_t *size,uint32_t opts) {
 assert(t==7 && opts==kIOMapAnywhere);
 if (p!=port || !port) return kIOReturnNoDevice;
 for (unsigned i=0;i<ARRAY_N(maps);i++) if (!maps[i].data) {
   struct mapping *b=&maps[i];
   if (tvk_mapping_take(&dev.core,p,type,&b->m)) return kIOReturnNotPermitted;
   b->type=type;
   if (b->m.cookie==0x10000000) {
     assert(hw.enabled && hw.wired==b->m.size);
     b->data=hw.sys;
     *addr=(uintptr_t)b->data; *size=b->m.size;
     return boundary();
   }
   b->data=tvk_test_calloc(1,b->m.size);
   if (!b->data) { drop(b); return kIOReturnNoMemory; }
   assert(b->m.cookie>=CLIENT && b->m.cookie<LIMIT && b->m.size<=LIMIT-b->m.cookie);
   memcpy(b->data,phys((uint32_t)b->m.cookie),b->m.size);
   *addr=(uintptr_t)b->data; *size=b->m.size;
   return boundary();
 }
 return kIOReturnNoMemory;
}
int IOConnectUnmapMemory64(uint32_t p,uint32_t type,uint32_t t,uint64_t addr) {
 assert(t==7);
 if (p!=port || !port) return kIOReturnNoDevice;
 for (unsigned i=0;i<ARRAY_N(maps);i++) if (maps[i].type==type && (uintptr_t)maps[i].data==addr) {
   drop(&maps[i]); return boundary();
 }
 return kIOReturnNotPermitted;
}
static void transfer(int submit) {
 for (unsigned i=0;i<ARRAY_N(maps);i++) if (maps[i].data) {
   struct mapping *b=&maps[i];
   uint32_t a=(uint32_t)b->m.cookie;
   if (b->data==hw.sys) continue;
   if (!submit) memcpy(b->data,phys(a),b->m.size);
   else {
     memcpy(phys(a),b->data,b->m.size);
     trace('A',a,(uint32_t)b->m.size);
     if (hw.trace) for (unsigned j=0;j<b->m.size;j+=4)
       if (*phys(a+j)) trace('D',a+j,*phys(a+j));
   }
 }
}
int IOConnectCallMethod(uint32_t p,uint32_t sel,const uint64_t *args,uint32_t count,
 const void *in,size_t n,uint64_t *status,uint32_t *sc,void *out,size_t *m) {
 if (p!=port || !port) return kIOReturnNoDevice;
 if (sel==1 || sel==2) {
   assert(args && count==1 && *args<=UINT32_MAX && !in && !n && !out && !m);
   if (sel==1) {
     assert(status && sc && *sc==2);
     return IOConnectMapMemory64(p,(uint32_t)*args,mach_task_self(),status,status+1,kIOMapAnywhere);
   }
   assert(!status && !sc);
   for (unsigned i=0;i<ARRAY_N(maps);i++)
     if (maps[i].data && maps[i].type==*args)
       return IOConnectUnmapMemory64(p,maps[i].type,mach_task_self(),(uintptr_t)maps[i].data);
   return kIOReturnNotPermitted;
 }
 assert(!sel && !args && !count && *sc==1);
 _Alignas(8) unsigned char copy[sizeof(struct tvk_submit_req)];
 assert(n<=sizeof(copy) && n>=sizeof(struct tvk_hdr));
 memcpy(copy,in,n);
 unsigned op=((struct tvk_hdr*)copy)->op;
 if ((op==TVK_OP_BUFFER_CREATE || op==TVK_OP_CHANNEL_CREATE) && fail()) {
   *status=TVK_E_NOMEM; return 0;
 }
 if (op==TVK_OP_WAIT && dev.pending) {
   hw.ns+=1000000;
   gpu_poll(&dev);
   if (!dev.pending && !dev.s.lost) transfer(0);
 }
 if (op==TVK_OP_SUBMIT) transfer(1);
 *status=gpu_request(&dev,p,copy,n,out,*m);
 if (!*status && op==TVK_OP_BUFFER_CREATE) {
   struct tvk_buffer_reply *r=out;
   if (r->flags & TVK_BUF_SYSTEM) {
     assert(hw.enabled && r->gpu_va==0x10000000 && r->size==hw.wired);
     return boundary();
   }
   assert(r->gpu_va>=(hw.enabled?0x4200000:CLIENT) && r->gpu_va<LIMIT && r->size<=LIMIT-r->gpu_va);
   for (unsigned j=0;j<r->size;j+=4096) {
     unsigned i=(unsigned)(r->gpu_va-CLIENT+j)/4096;
     assert(!hw.owner[i]); hw.owner[i]=p; hw.handle[i]=r->handle;
   }
 }
 if (!*status && op==TVK_OP_BUFFER_CLOSE)
   for (unsigned i=0;i<ARRAY_N(hw.owner);i++)
     if (hw.handle[i]==((struct tvk_handle_req*)copy)->handle) hw.owner[i]=hw.handle[i]=0;
 return boundary();
}
void expect_no_clients(void) {
 assert(!port && !hw.bind && !hw.scheduled && !dev.s.active && !dev.s.lost);
 for (unsigned i=0;i<ARRAY_N(maps);i++) assert(!maps[i].data && !dev.objects[i].used);
 for (unsigned i=0;i<ARRAY_N(dev.pages);i++) assert(!dev.pages[i]);
}

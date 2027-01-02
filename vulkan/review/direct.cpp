// Direct pages are safe only if another owner cannot inherit a live alias.
// Simulate alias survival after both explicit unmap and abrupt client death.
#define TVK_OFFLINE
#include "TVKGPU.cpp"
// Observe the published bytes and register transactions, without calling
// driver allocation or translation helpers. Exercise the full dispatcher.
static gpu *device;
static unsigned watched, pages, idle, flushSeen, invalidateSeen, detached;
static bool stuck, busyAfter, lostFence, detachedEarly;
static uint64_t leaf64(unsigned va) {
    auto dir=arenaWords[0x10200/4];
    if(dir!=0x4100003 || va>=0x20000000) return ~0ull;
    auto slot=((dir&~4095u)-0x4000000)/4+2*(va>>12);
    return arenaWords[slot] | (uint64_t(arenaWords[slot+1])<<32);
}
static bool unmapped() {
    for(unsigned i=0;i<pages;i++) if(leaf64(watched+i*4096)) return false;
    return true;
}
static void observeDetach() {
    ++detached;
    if(!unmapped() || !flushSeen || idle!=15 || !invalidateSeen ||
       regs[0x100c80/4] || device->s.lost || device->pending) detachedEarly=true;
}
extern "C" int bind_real(void *,uint32_t,uint64_t,const tvk_engine_object *,uint32_t,uint64_t *);
extern "C" int stop_real(void *,uint64_t);
// This fixture boots with display disabled and never queues a display packet.
int gpu_show(gpu*,uint64_t,uint32_t,uint32_t){__builtin_trap();}
int gpu_context(gpu*) {return 0;}
int gpu_preflight(gpu*) {return 0;}
int gpu_up(gpu *g) {
    // Model an idle GR and automatic completion of the TLB invalidate.
    regs[0x400500/4] = 0x10001;
    device=g;
    g->io.rd = [](void*,uint32_t a) {
        if(flushSeen && !regs[a/4]) {
            if(a==0x400380)idle|=1;
            if(a==0x400384)idle|=2;
            if(a==0x400388)idle|=4;
            if(a==0x400700)idle|=8;
        }
        return regs[a/4];
    };
    g->io.wr = [](void*,uint32_t a,uint32_t v) {
        if(watched && a==0x70000 && v==1 && unmapped())++flushSeen;
        if(a==0x100c80 && v==1 && flushSeen && !stuck) {
            ++invalidateSeen;
            idle=0; // Demand another idle observation after the invalidate.
            if(busyAfter)regs[0x400700/4]=1;
        }
        regs[a/4] = a==0x100c80 && !stuck ? 0 : v;
    };
    return 0;
}
int gpu_restart(gpu *,uint64_t) {return -1;}
int gpu_down(gpu*) {return 0;}
int gpu_channel_create(void *ctx,uint32_t,uint64_t ref,const tvk_engine_object*,uint32_t,uint64_t *cookie) {
    *cookie=static_cast<gpu*>(ctx)->ref=ref;
    return 0;
}
int gpu_channel_stop(void*,uint64_t) {return 1;}
int gpu_submit(void *ctx,uint64_t,uint64_t seq,const tvk_resolved_buffer*,uint32_t,const tvk_resolved_push*,uint32_t) {
    static_cast<gpu*>(ctx)->pending=seq;
    return 0;
}
int gpu_sync(gpu *g) {
    if(lostFence && g->pending) return gpu_fault(g,1);
    auto seq=g->pending;
    g->pending=0;
    return seq ? tvk_completed(&g->core,g->ref,seq) : 0;
}
int gpu_poll(gpu *g) {return gpu_sync(g);}
int gpu_drain(gpu*) {return 0;}
int gpu_look(gpu*) {return 0;} // one channel here
int gpu_trouble(gpu*) {return 0;}
int gpu_video_stop(gpu*) {return 0;}
int gpu_fifo_clean(gpu*) {return 0;}
int gpu_video_start(gpu*,const gpu_video_fw[3]) {return -1;} // no video engines here
int gpu_fault(gpu *g,uint32_t) {g->s.lost=1; return -1;}

#define CHECK(c) do{if(!(c))return __LINE__;}while(0)
#define HEAD(op,T) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(T),0}
static IOUserClient *client;
static int request(void *q, void *reply=nullptr, unsigned bytes=0) {
    IOExternalMethodArguments a={};
    uint64_t status=~0ull;
    Descriptor d={q,static_cast<tvk_hdr*>(q)->size};
    if(d.n>4096) a.structureInputDescriptor=&d;
    else { a.structureInput=q; a.structureInputSize=d.n; }
    a.structureOutput=reply;
    a.structureOutputSize=bytes;
    a.scalarOutputCount=1;
    a.scalarOutput=&status;
    if(client->externalMethod(0,&a,nullptr,nullptr,nullptr)) return -1;
    return int(status);
}
static int allocate(tvk_buffer_reply &bo, unsigned bytes, unsigned kind=0) {
    tvk_buffer_create_req create={HEAD(BUFFER_CREATE,tvk_buffer_create_req),bytes,4096,2,kind};
    return request(&create,&bo,sizeof(bo));
}
static int mapping(tvk_buffer_reply bo, uint64_t *result, unsigned access=3) {
    IOExternalMethodArguments a={};
    uint64_t key=bo.handle;
    a.scalarInput=&key;
    a.scalarInputCount=1;
    if(result) {
        tvk_map_req req={HEAD(BUFFER_MAP,tvk_map_req),bo.handle,access};
        tvk_map_reply grant={};
        int rc=request(&req,&grant,sizeof(grant));
        if(rc) return rc;
        key=grant.map_type;
        a.scalarOutput=result;
        a.scalarOutputCount=2;
    }
    return client->externalMethod(result ? 1 : 2,&a,nullptr,nullptr,nullptr);
}
static uint32_t pte(uint64_t address) {
    // The installed 256 KiB page table starts at offset 0x21000.
    return arenaWords[0x21000/4 + 2*(address/4096)];
}
// Use raw arena canaries, independent of the driver's accounting.
static int selective(TVKGPU *s) {
    CHECK(!s->newUserClient(task,nullptr,0,&client));
    tvk_channel_create_req create={HEAD(CHANNEL_CREATE,tvk_channel_create_req)};
    tvk_channel_reply channel={};
    CHECK(!request(&create,&channel,sizeof(channel)));
    tvk_buffer_reply bo[4]={};
    uint32_t *host[4]={},*chip[4]={};
    for(unsigned i=0;i<4;i++) {
        uint64_t result[2]={};
        CHECK(!allocate(bo[i],4096) && !mapping(bo[i],result,i==3 ? 1 : 3));
        host[i]=reinterpret_cast<uint32_t*>(result[0]);
        chip[i]=arenaWords+(bo[i].gpu_va-0x4000000)/4;
        CHECK(host[i]!=chip[i] && !host[i][0] && !chip[i][0]);
    }
    static tvk_submit_req batch={HEAD(SUBMIT,tvk_submit_req)};
    tvk_submit_reply reply={};
    batch.channel=channel.channel;
    batch.buffer_count=3;
    batch.buffers[0]={bo[0].handle,TVK_ACCESS_READ};
    batch.buffers[1]={bo[1].handle,TVK_ACCESS_WRITE};
    batch.buffers[2]={bo[3].handle,TVK_ACCESS_WRITE};
    batch.push_count=1;
    batch.pushes[0]={0,0,0,4};
    host[0][0]=0x1234;
    host[1][0]=0xabcd;
    host[2][0]=0x5555;
    batch.pushes[0].length=4097;
    CHECK(request(&batch,&reply,sizeof(reply))==TVK_E_INVALID);
    CHECK(!chip[0][0] && !chip[1][0] && !chip[2][0]);
    tvk_hdr status=HEAD(STATUS,tvk_hdr);
    gpu_status_ext stats={};
    static_assert(sizeof(gpu_status)==304,"1.0.0 status wire length");
    CHECK(!request(&status,&stats,sizeof(stats)) && !stats.batches);
    // A diagnostic client may request clocks while another client draws.
    // Intercept MMIO calls, independently checking exactly which were read.
    {
        auto io=device->io;
        static unsigned reads,writes,accessed[17];
        device->io.rd=[](void *,uint32_t reg) {
            if(reads<17) accessed[reads]=reg;
            ++reads;
            return reg^0x57a52908u;
        };
        device->io.wr=[](void *,uint32_t,uint32_t) { ++writes; };
        static_assert(sizeof(gpu_status_ext)==392 && sizeof(gpu_status_clocks)==528,"STATUS ABI");
        gpu_status_clocks clocks={};
        CHECK(!request(&status,&clocks,sizeof(gpu_status)));
        CHECK(!request(&status,&clocks,sizeof(gpu_status_ext)));
        CHECK(request(&status,&clocks,512)==TVK_E_INVALID); // 520 is the thermal reply
        CHECK(request(&status,&clocks,529)==-1);
        status.reserved=1;
        CHECK(request(&status,&clocks,528)==TVK_E_INVALID);
        status.reserved=0;
        CHECK(!reads && !writes);
        CHECK(!request(&status,&clocks,528) && reads==17 && !writes);
        CHECK(clocks.ext.base.boot0==0x0af000a2 && clocks.ext.base.active==stats.base.active);
        for(unsigned i=0;i<17;i++) {
            CHECK(clocks.reg[i]==accessed[i]);
            CHECK(clocks.value[i]==(accessed[i]^0x57a52908u));
            for(unsigned j=0;j<i;j++) CHECK(accessed[j]!=accessed[i]);
            switch(accessed[i]) {
              case 0x4200: case 0x4204: case 0x4220: case 0x4224:
              case 0x4000: case 0x4004: case 0x471c:
              case 0xe820: case 0xe824: case 0xe8a0: case 0xe8a4: break;
              default: {
                  unsigned offset=accessed[i]-0x4120;
                  CHECK(!(offset&3) && (offset/4==0 || offset/4==1 || offset/4==2 ||
                       offset/4==16 || offset/4==17 || offset/4==18));
              }
            }
        }
        device->io=io;
    }
    batch.pushes[0].length=4;
    CHECK(!request(&batch,&reply,sizeof(reply)));
    CHECK(!request(&status,&stats,sizeof(stats)) && !stats.batches);
    CHECK(chip[0][0]==0x1234 && chip[1][0]==0xabcd && !chip[2][0]);
    // GPU updates low byte while the CPU updates the neighbouring byte.
    chip[1][0]=0xab00;
    host[1][0]=0x11cd;
    chip[3][1023]=0x76543210;
    // Unlisted and GPU-read-only objects must not be merged, even if
    // raw memory happens to differ from the host shadow.
    chip[0][3]=chip[2][3]=42;
    tvk_wait_req wait={HEAD(WAIT,tvk_wait_req),bo[1].handle,0,0};
    CHECK(!request(&wait));
    CHECK(host[1][0]==0x1100 && host[3][1023]==0x76543210);
    CHECK(!host[0][3] && !host[2][3]);
    CHECK(!request(&status,&stats,sizeof(stats)) && stats.batches==1);
    CHECK(stats.last.scanned_bytes==8192 && stats.last.upload_bytes==8 &&
          stats.last.merge_bytes==8192);
    gpu_status legacy={};
    CHECK(!request(&status,&legacy,sizeof(legacy)) && legacy.active==stats.base.active);
    CHECK(request(&status,&stats,sizeof(stats)-8)==TVK_E_INVALID);
    batch.buffers[1]={bo[2].handle,TVK_ACCESS_READ};
    batch.buffer_count=2;
    batch.buffers[2]={};
    CHECK(!request(&batch,&reply,sizeof(reply)));
    CHECK(chip[2][0]==0x5555 && chip[1][0]==0xab00);
    wait.handle=bo[0].handle;
    wait.flags=TVK_WAIT_WRITE;
    CHECK(!request(&wait));
    CHECK(!request(&status,&stats,sizeof(stats)) && stats.batches==2);
    CHECK(stats.last.scanned_bytes==8192 && stats.last.upload_bytes==4 &&
          !stats.last.merge_bytes);
    CHECK(!request(&batch,&reply,sizeof(reply)));
    CHECK(!request(&wait));
    CHECK(!request(&status,&stats,sizeof(stats)) && stats.batches==3);
    CHECK(!stats.last.upload_bytes && !stats.last.merge_bytes);
    CHECK(stats.last.upload_ns==73 && stats.last.merge_ns==73);
    CHECK(stats.total.upload_ns==219 && stats.total.merge_ns==219);
    CHECK(stats.total.upload_bytes==12 && stats.total.merge_bytes==8192 &&
          stats.total.scanned_bytes==3*8192);
    CHECK(!client->clientClose());
    client->release();
    return 0;
}
// Scenario 4 has no system capability. Scenarios 9-13 check
// normal teardown, failed fences, failed shootdowns and late bad DMA.
// 14-16 cover post-ack busy, loss during creation and aggregate quota.
static int systemTrial(TVKGPU *s, int scenario) {
    CHECK(!s->newUserClient(task,nullptr,0,&client));
    tvk_hdr query=HEAD(SYSTEM,tvk_hdr);
    tvk_system_reply cap={};
    int rc=request(&query,&cap,sizeof(cap));
    CHECK(!dmaLive);
    tvk_buffer_create_req create={HEAD(BUFFER_CREATE,tvk_buffer_create_req),16384,65536,4,0,0,2};
    tvk_buffer_reply bo={};
    if(scenario<9 || scenario>=17) {
        CHECK((rc || !cap.bytes) && request(&create,&bo,sizeof(bo)));
        CHECK(scenario!=8 || dmaChecks);
        CHECK(!allocate(bo,4096) && bo.gpu_va==0x4100000);
        CHECK(!client->clientDied());
        client->release();
        return 0;
    }
    CHECK(!rc && cap.bytes==(uint64_t(sysArg)<<20));
    if(scenario==13) {
        dmaBadOffset=12288;
        for(int i=1;i<=12;i++) {
            if(i==7) continue;
            dmaMode=i;
            CHECK(request(&create,&bo,sizeof(bo)) && !dmaLive);
            CHECK(!leaf64(0x10000000) && !leaf64(0x10003000));
        }
        // The very last complete page below 2^40 is representable.
        dmaMode=7;
        create.flags=3;
        CHECK(!request(&create,&bo,sizeof(bo)));
        CHECK(leaf64(bo.gpu_va+12288)==0xfffffff029ull);
        CHECK(!client->clientDied() && !dmaLive);
        client->release();
        return 0;
    }
    if(scenario==15) {
        stuck=true;
        CHECK(request(&create,&bo,sizeof(bo))==TVK_E_DEVICE && dmaLive==1);
        CHECK(!client->clientDied());
        client->release();
        CHECK(device->s.lost && dmaLive==1 && s->refs>1);
        return 0;
    }
    if(scenario==16) {
        create.size=1024*1024-4096;
        CHECK(!request(&create,&bo,sizeof(bo)));
        create.align=4096;
        create.size=4097;
        CHECK(request(&create,&bo,sizeof(bo))==TVK_E_QUOTA);
        create.size=4096;
        CHECK(!request(&create,&bo,sizeof(bo)) && bo.gpu_va==0x100ff000 && dmaLive==2);
        CHECK(request(&create,&bo,sizeof(bo))==TVK_E_QUOTA);
        CHECK(!client->clientDied() && !dmaLive);
        client->release();
        return 0;
    }
    tvk_channel_create_req channel={HEAD(CHANNEL_CREATE,tvk_channel_create_req)};
    tvk_channel_reply reply={};
    CHECK(!request(&channel,&reply,sizeof(reply)));
    tvk_buffer_reply push={};
    CHECK(!allocate(push,4096) && push.gpu_va>=0x4200000);
    create.size=cap.bytes+1;
    CHECK(request(&create,&bo,sizeof(bo)));
    create.size=16384;
    uint64_t expected=nextAddress;
    CHECK(!request(&create,&bo,sizeof(bo)) && dmaLive==1);
    CHECK(bo.flags==6 && bo.gpu_va==0x10000000);
    for(unsigned i=0;i<4;i++)CHECK(leaf64(bo.gpu_va+i*4096)==expected+i*8192+0x21);
    CHECK(!leaf64(bo.gpu_va-4096) && !leaf64(bo.gpu_va+16384));
    uint64_t map[2]={};
    CHECK(!mapping(bo,map) && map[1]==16384 && !(bufferFlags&kIOMapInhibitCache));
    auto cpu=reinterpret_cast<uint32_t*>(map[0]);
    for(unsigned i=0;i<4096;i++)CHECK(!cpu[i]);
    cpu[123]=0xdeadbeef;
    static tvk_submit_req batch={HEAD(SUBMIT,tvk_submit_req)};
    tvk_submit_reply submitted={};
    batch.channel=reply.channel;
    batch.buffer_count=2;
    batch.buffers[0]={bo.handle,3};
    batch.buffers[1]={push.handle,1};
    batch.push_count=1;
    batch.pushes[0]={0,0,0,4};
    CHECK(request(&batch,&submitted,sizeof(submitted)) && !device->pending);
    batch.pushes[0].buffer_index=1;
    CHECK(!request(&batch,&submitted,sizeof(submitted)) && device->pending);
    watched=unsigned(bo.gpu_va);
    pages=4;
    beforeDetach=observeDetach;
    lostFence=scenario==10;
    stuck=scenario==11;
    busyAfter=scenario==14;
    if(scenario==12) {
        // A closed handle still has a client mapping and an outstanding
        // write. Neither handle close nor completion can free the pages.
        tvk_handle_req close={HEAD(BUFFER_CLOSE,tvk_handle_req),bo.handle};
        CHECK(!request(&close) && dmaLive==1 && !detached);
        CHECK(!mapping(bo,nullptr) && !dmaLive && detached==1 && !detachedEarly);
        beforeDetach=nullptr;
        CHECK(!request(&create,&bo,sizeof(bo)) && bo.gpu_va==watched);
        CHECK(!mapping(bo,map) && !reinterpret_cast<uint32_t*>(map[0])[123]);
    }
    CHECK(!client->clientDied());
    client->release();
    if(lostFence||stuck||busyAfter) {
        CHECK(device->s.lost && dmaLive==1 && !detached);
        CHECK(s->refs>1);
    } else {
        CHECK(!device->s.lost && !dmaLive && detached==1 && !detachedEarly && unmapped());
    }
    return 0;
}
// Imports (1.3.0). The caller's pages are only numbers here, so the checks are on
// the page table bytes, the wiring count and the order of the two teardown steps.
static int import(tvk_buffer_reply &bo, uint64_t address, uint64_t size) {
    tvk_import_req q={HEAD(IMPORT,tvk_import_req),address,size};
    return request(&q,&bo,sizeof(bo));
}
static int release(tvk_buffer_reply bo) {
    tvk_handle_req q={HEAD(BUFFER_CLOSE,tvk_handle_req),bo.handle};
    return request(&q);
}
// 20-23 leave the capability off. 24 refusals and one life. 25 limits. 26-31 end
// with a submission pending: death, lost fence, stuck TLB, busy GR, sleep, close.
static int importTrial(TVKGPU *s, int scenario) {
    CHECK(!s->newUserClient(task,nullptr,0,&client));
    tvk_buffer_reply bo={};
    constexpr uint64_t len=4*4096;
    if(scenario<=23) {
        CHECK(import(bo,userBase,len)==TVK_E_PERM);
        CHECK(!userWrapped && !pinned && !dmaLive && !bo.handle);
        CHECK(!allocate(bo,4096) && bo.gpu_va==(scenario==22?0x4100000u:0x4200000u));
        CHECK(!client->clientDied());
        client->release();
        return 0;
    }
    if(scenario==24) {
        // A connection used by another task is refused before anything is read.
        task=&boot;
        CHECK(import(bo,userBase,len)<0);
        task=&uid;
        CHECK(import(bo,userBase+1,len)==TVK_E_INVALID);
        CHECK(import(bo,userBase,len+1)==TVK_E_INVALID);
        CHECK(import(bo,userBase,0)==TVK_E_INVALID);
        CHECK(import(bo,0,len)==TVK_E_INVALID);
        CHECK(import(bo,1ull<<47,len)==TVK_E_INVALID);
        CHECK(import(bo,(1ull<<47)-4096,8192)==TVK_E_INVALID);
        CHECK(import(bo,~0ull-4095,8192)==TVK_E_INVALID);
        CHECK(import(bo,userBase,(8u<<20)+4096)==TVK_E_QUOTA);
        CHECK(!userWrapped && !pinned);
        // A hole before the range, one inside it, and a read-only mapping.
        CHECK(import(bo,userBase-4096,len)==TVK_E_NOMEM && !pinned);
        CHECK(import(bo,userBase+userSize-4096,len)==TVK_E_NOMEM && !pinned);
        userReadOnly=1;
        CHECK(import(bo,userBase,len)==TVK_E_NOMEM && !pinned);
        userReadOnly=0;
        dmaBadOffset=8192;
        const int bad[]={1,2,3,4,5,6,7,8,9,10,11,12,13,15};
        for(int mode:bad) {
            dmaMode=mode;
            CHECK(import(bo,userBase,len)==TVK_E_NOMEM && !pinned && !dmaLive);
            CHECK(!leaf64(0x10000000) && !leaf64(0x10002000));
        }
        // The 1.3.1 page rule allows ordinary RAM the old rule refused:
        // the last page below the legacy hole (mode 14) and the first page
        // above stolen memory (mode 16). Both imports must succeed and be
        // released again; on the old rule both were refused.
        dmaMode=14;
        CHECK(!import(bo,userBase,len) && pinned==1 && dmaLive==1);
        CHECK(leaf64(bo.gpu_va+8192)==0x9f021ull);
        CHECK(!release(bo) && !pinned && !dmaLive);
        dmaMode=16;
        CHECK(!import(bo,userBase,len) && pinned==1 && dmaLive==1);
        CHECK(leaf64(bo.gpu_va+8192)==0xbf000021ull);
        CHECK(!release(bo) && !pinned && !dmaLive);
        dmaMode=0;
        registryCase=1;
        CHECK(import(bo,userBase,len)==TVK_E_NOMEM && !pinned);
        registryCase=0;
        pciCommand=2;
        CHECK(import(bo,userBase,len)==TVK_E_NOMEM && !pinned);
        pciCommand=6;
    }
    if(scenario==25) {
        enum { MOST=TVK_IMPORT_MAX_BUFFERS }; // the limit is the core's; it was 8, and 32 MiB in all, when this was written
        static tvk_buffer_reply small[MOST+1];
        for(int i=0;i<MOST;i++) CHECK(!import(small[i],userBase+i*4096,4096) && pinned==i+1);
        CHECK(import(small[MOST],userBase,4096)==TVK_E_NOMEM && pinned==MOST);
        CHECK(!release(small[3]) && pinned==MOST-1);
        CHECK(!import(small[MOST],userBase,4096) && pinned==MOST);
        CHECK(!client->clientDied() && !pinned && !dmaLive);
        client->release();
        CHECK(!s->newUserClient(task,nullptr,0,&client));
        enum { LARGE=TVK_IMPORT_MAX_TOTAL/TVK_IMPORT_MAX_BYTES };
        tvk_buffer_reply big[LARGE]={},one={};
        for(int i=0;i<LARGE;i++) CHECK(!import(big[i],userBase+(uint64_t(i)<<23),8u<<20) && pinned==i+1);
        CHECK(import(one,userBase,4096)!=TVK_OK && pinned==LARGE);
        CHECK(!client->clientClose() && !pinned && !dmaLive);
        client->release();
        return 0;
    }
    watched=0x10000000;
    pages=4;
    beforeComplete=observeDetach;
    CHECK(!import(bo,userBase+8192,len) && pinned==1 && dmaLive==1);
    CHECK(bo.gpu_va==watched && bo.size==len && bo.domain==TVK_DOMAIN_GART);
    CHECK(bo.flags==(TVK_BUF_SYSTEM|TVK_BUF_IMPORT|TVK_BUF_SCATTER));
    for(unsigned i=0;i<4;i++) CHECK(leaf64(bo.gpu_va+i*4096)==userPhys+(8192+i*4096)*2+0x21);
    CHECK(!leaf64(bo.gpu_va-4096) && !leaf64(bo.gpu_va+len));
    uint64_t map[2]={};
    CHECK(mapping(bo,map)==TVK_E_PERM);
    tvk_channel_create_req channel={HEAD(CHANNEL_CREATE,tvk_channel_create_req)};
    tvk_channel_reply reply={};
    CHECK(!request(&channel,&reply,sizeof(reply)));
    tvk_buffer_reply push={};
    CHECK(!allocate(push,4096));
    static tvk_submit_req batch={HEAD(SUBMIT,tvk_submit_req)};
    tvk_submit_reply submitted={};
    batch.channel=reply.channel;
    batch.buffer_count=2;
    batch.buffers[0]={bo.handle,3};
    batch.buffers[1]={push.handle,1};
    batch.push_count=1;
    batch.pushes[0]={0,0,0,4};
    // Never fetch commands from caller memory.
    CHECK(request(&batch,&submitted,sizeof(submitted)) && !device->pending);
    batch.pushes[0].buffer_index=1;
    CHECK(!request(&batch,&submitted,sizeof(submitted)) && device->pending && pinned==1 && !detached);
    if(scenario==32) {
        // The bus keeps the pages: they stay wired, and nothing more may be wired.
        detachFails=true;
        release(bo);
        CHECK(pinned==1 && dmaLive==1);
        detachFails=false;
        beforeComplete=nullptr;
        tvk_buffer_reply more={};
        CHECK(import(more,userBase,4096)==TVK_E_NOMEM && pinned==1 && dmaLive==1);
        // Programs that ask now hear that there is none, not a size they can't get.
        tvk_hdr ask=HEAD(SYSTEM,tvk_hdr);
        tvk_system_reply none={};
        CHECK(!request(&ask,&none,sizeof(none)) && !none.bytes);
        return 0;
    }
    if(scenario==24) {
        // Release waits for the submission, and the same range can be wired again.
        CHECK(!release(bo) && !pinned && !dmaLive && detached==1 && !detachedEarly);
        beforeComplete=nullptr;
        CHECK(!import(bo,userBase+8192,len) && pinned==1 && bo.gpu_va==watched);
        tvk_buffer_reply twice={};
        CHECK(!import(twice,userBase+8192,len) && pinned==2 && twice.gpu_va==watched+len);
        CHECK(!client->clientDied() && !pinned && !dmaLive);
        client->release();
        return 0;
    }
    lostFence=scenario==27;
    stuck=scenario==28;
    busyAfter=scenario==29;
    if(scenario==30) {
        sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
        CHECK(!pinned && !dmaLive && detached==1 && !detachedEarly && unmapped());
    }
    if(scenario==31) CHECK(!release(bo) && !pinned);
    CHECK(!client->clientDied());
    client->release();
    if(lostFence||stuck||busyAfter) {
        // Still wired, so the chip can never write a page that has been reused.
        CHECK(device->s.lost && pinned==1 && dmaLive==1 && !detached && s->refs>1);
    } else {
        CHECK(!device->s.lost && !pinned && !dmaLive && detached==1 && !detachedEarly && unmapped());
    }
    return 0;
}
extern "C" __declspec(dllexport) int trial(int scenario) {
    boot=3; mbArg=scenario==3?16:32; consoleArg=scenario==1; directArg=scenario!=0;
    if(scenario>=4) {
        sysArg=scenario==4?0:scenario==5?-1:scenario==6?257:scenario==9?256:1;
        if(scenario==7)pciCommand=2;
        if(scenario==8)dmaMode=1;
        if(scenario>=17)registryCase=scenario-16;
    }
    if(scenario>=20) {
        sysArg=scenario==22?0:64;
        importArg=scenario==20?0:scenario==21?3:1;
        consoleArg=scenario==23;
        pciCommand=6;
        registryCase=0;
    }
    if(scenario>=33) {
        mbArg=scenario==33?64:96;
        sysArg=scenario==33?0:1;
        if(scenario==35) dmaMode=1;
        scatterArg=2;
    }
    regs[0]=0x0af000a2;
    regs[0x100e10/4]=GPU_PHYS>>12;
    regs[0x100e14/4]=0x10000;
    regs[0x610010/4]=1;
    regs[0x610a3c/4]=regs[0x610a38/4]=0x636f7265;
    regs[0x610acc/4]=regs[0x610ac8/4]=0xcf00;
    regs[0x610b1c/4]=regs[0x610b18/4]=0x03200500;
    regs[0x610b24/4]=regs[0x610b20/4]=0x8003;
    regs[0x610a88/4]=regs[0x610a84/4]=0x100;
    auto pci=new IOPCIDevice;
    auto s=new TVKGPU;
    // Asked for system memory and can't have it (bad size, no bus mastering, bad DMA answers, an IOMMU or an unreadable
    // registry): no start since 1.3.25, never a quiet one with less. All that was taken is given back.
    if((scenario>=5 && scenario<=8) || (scenario>=17 && scenario<=19) || scenario==35) {
        CHECK(s->probe(pci,nullptr) && !s->start(pci) && !dmaLive);
        CHECK((scenario!=8 && scenario!=35) || dmaChecks);
        s->release();
        // The arena is free again: with a sound request the next start works.
        sysArg=0; dmaMode=0; pciCommand=6; registryCase=0; mbArg=32;
        auto next=new TVKGPU;
        CHECK(next->start(pci));
        return 0;
    }
    CHECK(s->probe(pci,nullptr) && s->start(pci));
    // The second service must fail even before the first client maps.
    auto competitor=new TVKGPU;
    CHECK(!competitor->start(pci));
    competitor->release();
    if(scenario>=33) {
        CHECK(!s->newUserClient(task,nullptr,1,&client));
        tvk_get_info_req query=HEAD(GET_INFO,tvk_get_info_req);
        tvk_info_reply info={};
        CHECK(!request(&query,&info,sizeof(info)));
        unsigned pool=scenario==33?63:scenario==34?94:31;
        CHECK(info.vram_size==(pool<<20) && info.gart_size==info.vram_size);
        tvk_buffer_reply direct={},prefix={},high={},pad={},tiled={},wired={};
        uint64_t result[2]={};
        CHECK(!allocate(direct,16u<<20) && direct.gpu_va==0x5000000);
        if(scenario!=35) {
            CHECK(!allocate(prefix,(scenario==33?15u:14u)<<20));
            if(scenario==34) CHECK(!allocate(pad,33u<<20));
            CHECK(!allocate(high,4096) && high.gpu_va==(scenario==33?0x6000000:0x8100000));
            CHECK(!mapping(high,result));
            CHECK(result[0]!=uintptr_t(arenaWords+(high.gpu_va-0x4000000)/4));
            CHECK(!mapping(high,nullptr));
            if(scenario==34) {
                CHECK(leaf64(high.gpu_va)==0xb7100031ull);
                CHECK(!allocate(tiled,65536,0x70) && tiled.gpu_va==0xa000000);
                tvk_buffer_create_req create={HEAD(BUFFER_CREATE,tvk_buffer_create_req),4096,4096,4,0,0,2};
                CHECK(!request(&create,&wired,sizeof(wired)) && wired.gpu_va==0x10000000);
                CHECK(leaf64(tiled.gpu_va) && leaf64(wired.gpu_va) && !leaf64(0xffff000));
            }
        }
        // Bind the real channel against idle register stand-ins.
        regs[0x200/4]=0x201100;
        regs[0x1540/4]=0xf7030003;
        regs[0x2520/4]=0x3f;
        uint64_t ref=0;
        CHECK(!bind_real(device,device->s.active,1,nullptr,0,&ref));
        unsigned end=scenario==33?0x8000000:scenario==34?0xa000000:0x6000000;
        CHECK(arenaWords[0x1e004/4]==end-1);
        CHECK(arenaWords[0x1e024/4]==(scenario==34?0x10100000:end)-1);
        CHECK(stop_real(device,ref));
        CHECK(!mapping(direct,result) && result[0]==uintptr_t(arenaWords+0x400000));
        CHECK(!client->clientClose());
        client->release();
        return 0;
    }
    if(scenario>=20)return importTrial(s,scenario);
    if(scenario>=4)return systemTrial(s,scenario);
    uid=501;
    consoleOK=1;
    CHECK(s->newUserClient(task,nullptr,1,&client));
    if(scenario==1) {
        CHECK(!s->newUserClient(task,nullptr,0,&client));
        tvk_get_info_req info={HEAD(GET_INFO,tvk_get_info_req)};
        tvk_info_reply reply={};
        CHECK(!request(&info,&reply,sizeof(reply)));
        consoleOK=0;
        CHECK(request(&info,&reply,sizeof(reply))<0);
        CHECK(!client->clientClose());
        client->release();
    } else CHECK(s->newUserClient(task,nullptr,0,&client));
    uid=0;
    if(scenario==3) return selective(s);
    if(scenario<2) {
        CHECK(s->newUserClient(task,nullptr,1,&client));
        s->stop(pci);
        s->release();
        auto retry=new TVKGPU;
        CHECK(retry->start(pci));
        return 0;
    }
    tvk_buffer_reply bo[2]={};
    uint64_t results[2][2]={};
    constexpr unsigned bytes=3*4096;
    for(int i=0;i<2;i++) {
        CHECK(!s->newUserClient(task,nullptr,1,&client));
        tvk_get_info_req info={HEAD(GET_INFO,tvk_get_info_req)};
        tvk_info_reply diag={};
        CHECK(!request(&info,&diag,sizeof(diag)) && diag.vram_size==31u<<20);
        tvk_buffer_reply tiled={};
        CHECK(!allocate(tiled,4096,0x40));
        CHECK(mapping(tiled,results[i]));
        CHECK(!allocate(bo[i],bytes));
        auto va=bo[i].gpu_va;
        CHECK(va>=0x5000000 && va+bytes<=0x6000000);
        CHECK(!mapping(bo[i],results[i],i ? 1 : 3) && results[i][1]==bytes);
        CHECK((directFlags & kIOMapInhibitCache) && (directFlags & kIOMapUnique));
        CHECK(bool(directFlags & kIOMapReadOnly)==bool(i));
        CHECK(results[i][0]==uintptr_t(arenaWords+(va-0x4000000)/4));
        for(unsigned j=0;j<bytes;j+=4096) CHECK((pte(va+j)&~4095u)==0xaf000000+va+j);
        if(i==0) {
            reinterpret_cast<volatile uint32_t*>(results[i][0])[0]=0x76543210;
            CHECK(!mapping(bo[i],nullptr));
            tvk_handle_req close={HEAD(BUFFER_CLOSE,tvk_handle_req),bo[i].handle};
            CHECK(!request(&close));
            CHECK(!client->clientClose());
        } else CHECK(!client->clientDied());
        client->release();
        for(unsigned j=0;j<bytes;j+=4096) CHECK(!pte(va+j));
    }
    CHECK(bo[1].gpu_va>=bo[0].gpu_va+bytes || bo[1].gpu_va+bytes<=bo[0].gpu_va);
    CHECK(!s->newUserClient(task,nullptr,0,&client));
    tvk_buffer_reply next={};
    CHECK(allocate(next,31u<<20));
    CHECK(!allocate(next,15u<<20));
    CHECK(reinterpret_cast<volatile uint32_t*>(results[0][0])[0]==0x76543210);
    for(int i=0;i<2;i++) {
        auto alias=reinterpret_cast<volatile uint32_t*>(results[i][0]);
        for(unsigned j=0;j<bytes;j+=4096) {
            if(i==0) alias[j/4]=0xdeadbeef;
            CHECK(!pte(bo[i].gpu_va+j));
        }
    }
    for(unsigned j=0;j<next.size;j+=4) CHECK(!arenaWords[(next.gpu_va-0x4000000+j)/4]);
    CHECK(!client->clientClose());
    client->release();
    CHECK(s->refs>1);
    s->stop(pci);
    auto replacement=new TVKGPU;
    CHECK(!replacement->start(pci));
    return 0;
}

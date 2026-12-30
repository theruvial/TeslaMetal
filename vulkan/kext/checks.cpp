// Simulate the chip behind the real device, TVK1 core and external methods.
#define TVK_OFFLINE
#include "TVKGPU.cpp"
static_assert(uint64_t(scanout::Physical)==GPU_PHYS,"physical enum must be unsigned");
static unsigned up,down,releases;
static gpu *device;
int gpu_preflight(gpu*){return 0;}
int gpu_vm(gpu*){return 0;}
int gpu_up(gpu*g){device=g;up++;return 0;}
static unsigned resumed;
int gpu_restart(gpu *g,uint64_t ref){
    ++resumed;
    g->s.up=1; g->ref=ref; g->s.bound=ref!=0;
    return 0;
}
int gpu_down(gpu*){down++;return 0;}
int gpu_alloc(void*,uint32_t,uint64_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t*c,uint64_t*v){
    *c=*v=GPU_USER;return 0;
}
void gpu_release(void*,uint64_t){++releases;}
int gpu_import(void*,uint32_t,uint64_t,uint64_t,uint64_t*,uint64_t*){return -1;}
int gpu_channel_create(void*,uint32_t,uint64_t ref,const tvk_engine_object*,uint32_t,uint64_t *cookie){
    *cookie=device->ref=ref; return 0;
}
int gpu_channel_stop(void*,uint64_t){return 1;}
int gpu_submit(void*,uint64_t,uint64_t seq,const tvk_resolved_buffer*,uint32_t,const tvk_resolved_push*,uint32_t){
    device->pending=seq; return 0;
}
int gpu_sync(gpu*g){
    auto seq=g->pending; g->pending=0;
    return seq ? tvk_completed(&g->core,g->ref,seq) : 0;
}
int gpu_poll(gpu*g){return gpu_sync(g);}
int gpu_fault(gpu*g,uint32_t){g->s.lost=1;return -1;}

#define CHECK(c) do{if(!(c))return __LINE__;}while(0)
#define HEADER(op,T) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(T),0}
static tvk_submit_req submit={HEADER(SUBMIT,tvk_submit_req)};
extern "C" __declspec(dllexport) int check(){
    // Clean halves must not overwrite a newer device value. Dirty pairs
    // count both words, and a second scan sees only subsequent edits.
    alignas(8) uint32_t hostWords[6]={7,2,3,8,9,10};
    alignas(8) uint32_t baseline[6]={1,2,3,4,5,6};
    uint32_t target[6]={1,22,33,4,5,6};
    CHECK(uploadPairs(hostWords,baseline,target,24)==16);
    CHECK(target[0]==7 && target[1]==22 && target[2]==33 && target[3]==8);
    CHECK(target[4]==9 && target[5]==10);
    CHECK(!uploadPairs(hostWords,baseline,target,24));
    hostWords[5]=0;
    CHECK(uploadPairs(hostWords,baseline,target,24)==4 && !target[5]);
    uint64_t source[2]={0,0},copy[2]={};
    uint32_t first=0;
    auto original=scanout::wideSample(source,16,copy,nullptr);
    source[1]=1ull<<56;
    CHECK(scanout::wideSample(source,16,copy,&first)!=original && first==GPU_BASE+15);
    source[0]=1;
    first=0;
    CHECK(scanout::wideSample(source,16,copy,&first)!=original && first==GPU_BASE);
    IOPCIDevice pci;
    regs[0]=0x0af000a2;
    regs[0x100e10/4]=GPU_PHYS>>12;
    regs[0x100e14/4]=0x10000;
    regs[0x610010/4]=1;
    regs[0x610a3c/4]=regs[0x610a38/4]=0x636f7265;
    regs[0x610acc/4]=regs[0x610ac8/4]=0xcf00;
    regs[0x610b1c/4]=regs[0x610b18/4]=0x03200500;
    regs[0x610b24/4]=regs[0x610b20/4]=0x8003;
    regs[0x610a88/4]=regs[0x610a84/4]=0x100;
    auto s=new TVKGPU;
    CHECK(!s->probe(&pci,nullptr));
    boot=3; off=1;
    CHECK(!s->probe(&pci,nullptr));
    off=0;
    CHECK(s->probe(&pci,nullptr) && s->start(&pci) && !up);
    IOUserClient *c=nullptr;
    uid=1;
    CHECK(s->newUserClient(task,nullptr,0,&c)==kIOReturnNotPrivileged);
    uid=0;
    CHECK(!s->newUserClient(task,nullptr,0,&c) && !up);
    IOExternalMethodArguments a={};
    uint64_t out[2]={};
    auto call=[&](unsigned sel=0){return c->externalMethod(sel,&a,nullptr,nullptr,nullptr);};
    tvk_buffer_create_req create={HEADER(BUFFER_CREATE,tvk_buffer_create_req),4096,4096,2};
    tvk_buffer_reply bo={};
    a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    task=&boot;
    CHECK(call()==kIOReturnNotPrivileged);
    task=&uid;
    regs[0x610a84/4]=1;
    CHECK(!call() && out[0]==TVK_E_DEVICE && !up);
    regs[0x610a84/4]=0x100;
    // An unmeasured block height stays refused. The one seen after a start with the lid
    // closed (0x8000) covers the same memory as 0x8003, so it may start the chip.
    regs[0x610b24/4]=regs[0x610b20/4]=0x8001;
    CHECK(!call() && out[0]==TVK_E_DEVICE && !up);
    regs[0x610b24/4]=regs[0x610b20/4]=0x8000;
    CHECK(!call() && !out[0] && up==1 && bo.handle);
    tvk_map_req map={HEADER(BUFFER_MAP,tvk_map_req),bo.handle,3};
    tvk_map_reply grant={};
    auto permit=[&](){
        a={}; a.structureInput=&map; a.structureInputSize=sizeof(map);
        a.structureOutput=&grant; a.structureOutputSize=sizeof(grant);
        a.scalarOutput=out; a.scalarOutputCount=1;
        return !call() && !out[0];
    };
    uint64_t key=bo.handle;
    auto mapping=[&](){
        a={}; a.scalarInput=&key; a.scalarInputCount=1;
        a.scalarOutput=out; a.scalarOutputCount=2;
        return call(1);
    };
    CHECK(device->scatter_mode==1 && device->log_arena);
    CHECK(mapping() && permit());
    // Even a mistaken linear grant must never turn a scattered VA into a shadow.
    device->objects[0].cookie=GPU_SCATTER;
    CHECK(mapping()==kIOReturnBadArgument);
    device->objects[0].cookie=GPU_USER;
    CHECK(permit());
    failMapping=1;
    CHECK(mapping() && permit());
    failMapping=0;
    CHECK(!mapping() && out[1]==4096);
    auto data=(uint32_t*)out[0];
    CHECK(mapping() && !data[0]);
    data[0]=0x1234;
    Descriptor desc={&submit,sizeof(submit)};
    a={}; a.structureInputDescriptor=&desc; a.scalarOutputCount=1; a.scalarOutput=out;
    tvk_submit_reply reply;
    a.structureInput=&create;
    a.structureOutput=&reply; a.structureOutputSize=sizeof(reply);
    desc.shortRead=1;
    CHECK(call()==kIOReturnBadArgument && desc.reads==1 && desc.done==1);
    desc.shortRead=0;
    CHECK(!call() && out[0]!=0 && desc.reads==2 && desc.done==2);
    auto vram=arenaWords+(GPU_USER-GPU_BASE)/4;
    CHECK(!*vram); // Malformed submit must not publish CPU edits.
    tvk_channel_create_req ch={HEADER(CHANNEL_CREATE,tvk_channel_create_req)};
    tvk_channel_reply cr={};
    auto saved=a;
    a={}; a.structureInput=&ch; a.structureInputSize=sizeof(ch);
    a.structureOutput=&cr; a.structureOutputSize=sizeof(cr);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0]);
    a=saved;
    submit.channel=cr.channel;
    submit.buffer_count=submit.push_count=1;
    submit.buffers[0]={bo.handle,3};
    submit.pushes[0]={0,0,0,4};
    CHECK(!call() && !out[0] && *vram==0x1234 && device->pending==1);
    *vram=0x1256;
    *data=0x9934;
    tvk_wait_req wait={HEADER(WAIT,tvk_wait_req),bo.handle,0,0};
    a={};a.scalarOutputCount=1;a.scalarOutput=out;
    a.structureInput=&wait;a.structureInputSize=sizeof(wait);
    CHECK(!call() && !out[0] && *data==0x9956);
    IOUserClient *other=nullptr;
    CHECK(!s->newUserClient(task,nullptr,0,&other));
    wait.timeout_ns=UINT64_MAX;
    CHECK(!other->externalMethod(0,&a,nullptr,nullptr,nullptr) && out[0]==TVK_E_INVALID && !sleeps);
    other->release();
    a={};a.scalarInputCount=1;a.scalarInput=&key;
    CHECK(!call(2) && *vram==0x9956 && call(2));
    CHECK(permit() && !mapping());
    CHECK(!c->clientDied() && !c->clientClose() && unmaps==2 && releases==1 && down==1);
    c->release();
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    CHECK(s->newUserClient(task,nullptr,0,&c));
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    recoveryArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci) && panelAction && !s->newUserClient(task,nullptr,0,&c));
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0] && device->recover);
    auto client=device->s.active;
    panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
    CHECK(!device->s.up && client);
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
    CHECK(!device->s.up && !resumed);
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(device->s.up && resumed==1 && device->s.active==client);
    panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
    panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
    CHECK(device->s.up && resumed==2 && !device->s.lost);
    CHECK(!c->clientClose());
    c->release();
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    recoveryArg=0;
    // Unsupported widths must keep the old upper bound. A changing
    // last word in the extension must abort before *any* arena writes.
    struct Case { int mb,sys,width; };
    const Case cases[]={{33,0,16},{-1,0,16},{16,0,16},{32,0,32},{64,0,64},
                        {128,0,32},{128,256,128},{184,0,32},{184,256,184},{96,0,32},{96,257,32},{96,1,96},{64,1,64},{160,0,16}};
    for (auto test : cases) {
        wideReads=wideWrites=0;
        scatterArg=test.width>16?2:0;
        mbArg=test.mb;
        sysArg=test.sys;
        s=new TVKGPU;
        CHECK(s->probe(&pci,nullptr) && s->start(&pci));
        CHECK(!s->newUserClient(task,nullptr,0,&c));
        tvk_hdr query=HEADER(GET_INFO,tvk_hdr);
        tvk_info_reply info={};
        a={}; a.structureInput=&query; a.structureInputSize=sizeof(query);
        a.structureOutput=&info; a.structureOutputSize=sizeof(info);
        a.scalarOutputCount=1; a.scalarOutput=out;
        CHECK(!call() && !out[0]);
        CHECK(info.vram_size==(test.width-1-(sysArg==1 || sysArg==256))*1048576u && info.gart_size==info.vram_size);
        query=tvk_hdr HEADER(CYCLE,tvk_hdr);
        a.structureOutput=nullptr; a.structureOutputSize=0;
        arenaWords[0]=0x12345678;
        int count=test.width<<18;
        arenaWords[count-1]=42;
        auto started=up;
        if(test.width>16) {
            failSnapshot=true;
            CHECK(!call() && out[0]==TVK_E_DEVICE && up==started && !wideWrites);
            failSnapshot=false;
            for(int edge=0;edge<2;++edge) {
                mutateTail=edge?count:1;
                CHECK(!call() && out[0]==TVK_E_DEVICE && up==started && !wideWrites);
                CHECK(arenaWords[0]==0x12345679 && arenaWords[count-1]==42u+edge);
            }
            mutateTail=0;
            CHECK(wideReads==3);
        }
        CHECK(!call() && !out[0] && !arenaWords[0]);
        CHECK(device->limit==GPU_BASE+count*4u);
        if (test.width>96) CHECK(device->core.system_limit==(128u<<20));
        CHECK(arenaWords[count-1]==(test.width>16?43u:0u));
        CHECK(device->scatter_mode==(unsigned)scatterArg);
        auto aperture=static_cast<Apertures *>(s);
        writeMem(aperture,device->limit-4,101);
        CHECK(arenaWords[count-1]==101);
        writeMem(aperture,device->limit,102);
        CHECK(readMem(aperture,device->limit)==~0u);
        CHECK(wideWrites==(test.width>16) && wideReads==(test.width>16?4:0));
        CHECK(!c->clientClose());
        c->release();
        s->stop(&pci);s->release();
        CHECK(!opens && !tasks && !allocated);
    }
    sysArg=0;
    // Neither an invalid switch nor the direct request authorizes a console
    // client. Recheck the privilege on an existing connection after logout.
    consoleArg=2; consoleOK=1; directArg=1; mbArg=32;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    uid=501;
    CHECK(s->newUserClient(task,nullptr,0,&c)==kIOReturnNotPrivileged);
    CHECK(s->newUserClient(task,nullptr,1,&c)==kIOReturnNotPrivileged);
    s->stop(&pci);s->release();
    consoleArg=1; consoleOK=0;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    CHECK(s->newUserClient(task,nullptr,0,&c)==kIOReturnNotPrivileged);
    consoleOK=1;
    CHECK(s->newUserClient(task,nullptr,1,&c)==kIOReturnNotPrivileged);
    CHECK(!s->newUserClient(task,nullptr,0,&c));
    a={}; CHECK(call()==kIOReturnBadArgument);
    consoleOK=0;
    CHECK(call()==kIOReturnNotPrivileged);
    CHECK(!c->clientClose());
    c->release();
    uid=0;
    CHECK(s->newUserClient(task,nullptr,1,&c)==kIOReturnNotPrivileged);
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    mbArg=consoleArg=directArg=0;
    // tvkdesktop=1 lets uid 88 (WindowServer) open type 0 clients only,
    // with no console right and no type 1. The parser mock separates
    // tvkdesktop from tvkdirect by k[4]; each arg alone must not enable
    // the other's path.
    // tvkimport=1 keeps import for root. 2 adds WindowServer, with tvkdesktop only.
    for (importArg=1; importArg<=2; ++importArg) {
    desktopArg=1; mbArg=32; consoleOK=0; sysArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    uid=88;
    IOUserClient *ws=nullptr;
    CHECK(!s->newUserClient(task,nullptr,0,&ws));
    a={};
    CHECK(ws->externalMethod(0,&a,nullptr,nullptr,nullptr)==kIOReturnBadArgument);
    CHECK(s->newUserClient(task,nullptr,1,&c)==kIOReturnNotPrivileged);
    // Refused before the chip is started, unless tvkimport=2.
    tvk_import_req take={HEADER(IMPORT,tvk_import_req),0x100000,4096};
    tvk_buffer_reply taken={};
    uint64_t code[1]={};
    auto started=up;
    a={};a.scalarOutput=code;a.scalarOutputCount=1;
    a.structureInput=&take;a.structureInputSize=sizeof(take);
    a.structureOutput=&taken;a.structureOutputSize=sizeof(taken);
    CHECK(!ws->externalMethod(0,&a,nullptr,nullptr,nullptr));
    CHECK((code[0]==TVK_E_PERM)==(importArg==1) && (importArg==2 || up==started));
    CHECK(!ws->clientClose());
    ws->release();
    uid=0;
    CHECK(s->newUserClient(task,nullptr,1,&c)==kIOReturnNotPrivileged);
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    }
    desktopArg=sysArg=importArg=0; directArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    uid=88;
    CHECK(s->newUserClient(task,nullptr,0,&c)==kIOReturnNotPrivileged);
    uid=0;
    CHECK(!s->newUserClient(task,nullptr,1,&c));
    CHECK(!c->clientClose());
    c->release();
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    // tvkconsole=1 alone must not admit WindowServer either, only people.
    desktopArg=directArg=0; consoleArg=consoleOK=1;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    uid=88;
    CHECK(s->newUserClient(task,nullptr,0,&c)==kIOReturnNotPrivileged);
    uid=501;
    CHECK(!s->newUserClient(task,nullptr,0,&c));
    CHECK(!c->clientClose());
    c->release();
    uid=0;
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    desktopArg=directArg=mbArg=consoleArg=consoleOK=0;
    // Apple's display code may hold the exclusive claim. Start without it, never close it.
    denyOpen=1;
    s=new TVKGPU;
    CHECK(s->probe(&pci,nullptr) && s->start(&pci));
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    // Last case deliberately pins the fake arena after a changed PTE.
    recoveryArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0]);
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    arenaWords[(GPU_PT-GPU_BASE)/4]^=1;
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(device->s.lost && !device->s.up && resumed==2);
    return 0;
}

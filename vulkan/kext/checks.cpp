// Simulate the chip behind the real device, TVK1 core and external methods.
#define TVK_OFFLINE
#include "TVKGPU.cpp"
static_assert(uint64_t(scanout::Physical)==GPU_PHYS,"physical enum must be unsigned");
static unsigned up,down,releases;
static gpu *device;
static unsigned shows;
int gpu_show_enable(gpu *g) {
    g->show_slots=GPU_SHOW_SLOTS;
    return 0;
}
int gpu_show(gpu *g,uint64_t va,uint32_t mode,uint32_t slot) {
    if (g->pending || va!=GPU_USER+0x200000 || mode!=0x40 || slot!=2)
        __builtin_trap();
    ++shows;
    return 0;
}
int gpu_preflight(gpu*){return 0;}
int gpu_build_directory(gpu*){return 0;}
int gpu_fifo_clean(gpu*){return 0;}
static int tlbFails;
int gpu_tlb(gpu*){return tlbFails;}
static TVKGPU *turnOf;
static unsigned spins;
static bool logout;
// The desktop is queued ahead, and a signal ends every sleep that allows it.
static int signalled(int how) {
    if (++spins>1000) __builtin_trap();
    if (how==THREAD_ABORTSAFE) return THREAD_INTERRUPTED;
    turnOf->queued[GPU_DESKTOP]=0;
    if (logout) consoleOK=0;
    return THREAD_AWAKENED;
}
// Each sleep is one millisecond. The second one keeps the desktop drawing.
static int oneLater(int) {
    if (++spins>1000) __builtin_trap();
    clockExtra+=1000000;
    return THREAD_AWAKENED;
}
static int oneLaterDesktopBusy(int how) {
    oneLater(how);
    turnOf->quiet=mach_absolute_time();
    return THREAD_AWAKENED;
}
int gpu_vm(gpu*){return 0;}
int gpu_up(gpu*g){device=g;up++;return 0;}
static unsigned resumed;
int gpu_restart(gpu *g,uint64_t ref){
    ++resumed;
    g->s.up=1; g->ref=ref; g->s.bound=ref!=0;
    return 0;
}
int gpu_down(gpu*g){down++;g->video_mc=0;return 0;} // as the real one, which stops the video engines
int gpu_alloc(void*,uint32_t,uint64_t,uint32_t,uint32_t,uint32_t kind,uint32_t,uint64_t*c,uint64_t*v){
    *c=*v=kind ? GPU_USER+0x200000 : GPU_USER;return 0;
}
void gpu_release(void *ctx,uint64_t va){
    if (va==GPU_SYS) {
        auto g=static_cast<gpu *>(ctx);
        g->unwire(g->system);
        g->system=nullptr;
    }
    ++releases;
}
int gpu_relocate(void*,uint32_t,uint64_t,int,uint64_t*,uint64_t*){return -1;}
static uint64_t arenaFree;
uint64_t gpu_arena_free(const struct gpu*){return arenaFree;}
int gpu_import(void *ctx,uint32_t,uint64_t a,uint64_t n,uint64_t*c,uint64_t*v){
    auto g=static_cast<gpu *>(ctx);
    if(!showArg || !g->wire_user || g->system || !(g->system=g->wire_user(g->io.ctx,a,n)))return -1;
    g->system->imported=1;
    *c=*v=g->system->va=GPU_SYS;
    return 0;
}
int gpu_channel_create(void*,uint32_t,uint64_t ref,const tvk_engine_object *o,uint32_t n,uint64_t *cookie){
    const bool engines=n && o[0].oclass!=TVK_CLASS_3D, video=device->share.side && gpu_role(device)==GPU_PLAYER && engines;
    const unsigned other=gpu_beside(device);
    if (other<GPU_OWNERS && engines && device->share.owner[other].objects[0].oclass!=TVK_CLASS_3D) gpu_retire_beside(device);
    device->s.bound=1; device->chid=video?2:1;
    device->binding_count=n; for (uint32_t i=0;i<n;i++) device->bindings[i]=o[i]; // as the real one, for making it again
    *cookie=device->ref=ref; return 0;
}
int gpu_channel_stop(void*,uint64_t){device->s.bound=0;return 1;}
int gpu_submit(void*,uint64_t,uint64_t seq,const tvk_resolved_buffer*,uint32_t,const tvk_resolved_push*,uint32_t){
    device->pending=device->s.submitted=seq; return 0;
}
static unsigned working; // the owners (bits) whose job is still at work when the kext looks
int gpu_drain(gpu*){return 0;}
int gpu_sync(gpu*g){
    auto seq=g->pending; g->pending=0;
    return seq ? tvk_completed(&g->core,g->ref,seq) : 0;
}
static bool trouble; // the player's job has raised a fault
int gpu_trouble(gpu*g){return trouble && gpu_busy(g);}
int gpu_look(gpu*){return 0;} // the kext looks first
int gpu_poll(gpu*g){
    if (trouble && !g->looked) { // both jobs are lost, and only the player's place
        auto &player=g->share.owner[GPU_PLAYER];
        const auto mine=g->pending, its=player.pending;
        trouble=false; ++g->resets; player.failed=1; g->pending=player.pending=0;
        if (mine) tvk_failed(&g->core,g->ref,mine);
        if (its) tvk_failed(&g->core,player.ref,its);
        return 0;
    }
    return working>>gpu_role(g)&1 ? 0 : gpu_sync(g);
}
int gpu_fault(gpu*g,uint32_t){g->s.lost=1;return -1;}
static int videoStarts, videoStops;
static uint32_t videoSeen[3];
static int videoAnswer;
int gpu_video_start(struct gpu*g,const struct gpu_video_fw fw[3]){
    ++videoStarts;
    for(int i=0;i<3;i++) videoSeen[i]=fw[i].image[0]^fw[i].bytes;
    if(!videoAnswer) g->video_mc=1;
    return videoAnswer;
}
int gpu_video_stop(struct gpu*g){++videoStops;g->video_mc=0;return 0;}
static uint32_t videoBlob[(66048+50688+16128)/4];
// The firmware loader, as root: the three images, or nothing to switch the engines off.
static IOReturn loadVideo(IOUserClient *c,uint64_t *out,bool on){
    videoBlob[0]=1; videoBlob[66048/4]=2; videoBlob[(66048+50688)/4]=3;
    Descriptor d={videoBlob,sizeof videoBlob,0,0,0};
    IOExternalMethodArguments a={};
    a.scalarOutput=out; a.scalarOutputCount=1; if(on) a.structureInputDescriptor=&d;
    const int had=videoArg; videoArg=1;
    auto rc=c->externalMethod(3,&a,nullptr,nullptr,nullptr);
    videoArg=had;
    return rc;
}

#define CHECK(c) do{if(!(c))return __LINE__;}while(0)
#define HEADER(op,T) {TVK_MAGIC,TVK_ABI_VERSION,TVK_OP_##op,sizeof(T),0}
static tvk_submit_req submit={HEADER(SUBMIT,tvk_submit_req)};
// Sleep as macOS does it (2026-12-31): the message comes early, the power change when the machine really goes down.
static void goSleep(TVKGPU *s){
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    s->setPowerState(0,nullptr);
}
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
    {   // Video firmware: off without tvkvideo=1, exact size only, and nothing runs on a bad copy.
        static uint32_t blob[(66048+50688+16128)/4];
        blob[0]=1; blob[66048/4]=2; blob[(66048+50688)/4]=3;
        Descriptor d={blob,sizeof blob,0,0,0};
        auto load=[&](){a={}; a.scalarOutput=out; a.scalarOutputCount=1; a.structureInputDescriptor=&d;
                        return c->externalMethod(3,&a,nullptr,nullptr,nullptr);};
        CHECK(load()==kIOReturnNotPrivileged && !videoStarts);
        videoArg=1;
        d.n-=4; CHECK(load()==kIOReturnBadArgument && !videoStarts); d.n+=4;
        d.shortRead=4; CHECK(load()==kIOReturnBadArgument && !videoStarts); d.shortRead=0;
        out[0]=9; CHECK(!load() && videoStarts==1 && out[0]==GPU_VIDEO_OK);
        CHECK(videoSeen[0]==(1u^66048) && videoSeen[1]==(2u^50688) && videoSeen[2]==(3u^16128));
        a={}; a.scalarOutput=out; a.scalarOutputCount=1; out[0]=9;
        CHECK(!c->externalMethod(3,&a,nullptr,nullptr,nullptr) && videoStops==1 && !out[0]);
        videoArg=0; a={};
    }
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
    goSleep(s);
    CHECK(s->newUserClient(task,nullptr,0,&c));
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    auto &divider=regs[0x20064/4], &temp=regs[0x20400/4], &critical=regs[0x20480/4];
    divider=0x40400002;
    regs[0x20008/4]=0xc0083880;
    regs[0x1540/4]=0xf7030003;
    regs[0x200/4]=0xc0912111;
    temp=60; critical=105;
    recoveryArg=fullArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci) && panelAction && !s->newUserClient(task,nullptr,0,&c));
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0] && device->recover);
    CHECK(!thermalWrites && divider==0x40400002); // a start never writes, not even with tvkfull=1
    auto client=device->s.active;
    panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
    CHECK(!device->s.up && client);
    // The message alone must not stop the chip: on the test Mac WindowServer drew for 90 more seconds and lost its device.
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    CHECK(!device->s.up && !s->sleeping);
    s->setPowerState(0,nullptr);
    CHECK(s->sleeping);
    panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
    CHECK(!device->s.up && !resumed);
    // macOS announces a sleep once. After two hours it wakes for a moment in the dark and sleeps again without a word:
    // the chip lost its power unparked and the screen stayed black (2026-12-31).
    s->setPowerState(1,nullptr);
    CHECK(!s->sleeping);
    s->setPowerState(0,nullptr);
    CHECK(s->sleeping && !device->s.up);
    const int dark=resumed;
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(device->s.up && resumed==dark+1 && device->s.active==client);
    s->setPowerState(0,nullptr); // awake for good: a lower state alone is no sleep
    CHECK(!s->sleeping && device->s.up);
    panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
    panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
    CHECK(device->s.up && resumed==dark+2 && !device->s.lost);
    {   // A colour change still queued at the wake is waited for, not taken for a strange display (2027-01-02).
        panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
        regs[0x610a24/4]=regs[0x610a28/4]^1; colourPending=3;
        panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
        CHECK(device->s.up && !device->s.lost && !colourPending);
    }
    {   // A sleep switches the video engines off, and a program had to load them again by hand (2027-01-01).
        CHECK(!device->video_mc);
        CHECK(!loadVideo(c,out,true) && !out[0] && device->video_mc);
        for (uint32_t &word : videoBlob) word=0; // the driver has its own copy
        int starts=videoStarts;
        goSleep(s);
        CHECK(!device->video_mc && videoStarts==starts);
        s->setPowerState(1,nullptr);
        CHECK(device->s.up && device->video_mc && videoStarts==starts+1);
        CHECK(videoSeen[0]==(1u^66048) && videoSeen[1]==(2u^50688) && videoSeen[2]==(3u^16128));
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        CHECK(videoStarts==starts+1);
        // The display's own sleep parks the chip too.
        panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
        CHECK(!device->video_mc);
        panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
        CHECK(device->video_mc && videoStarts==starts+2);
        // Engines that do not come back cost the desktop nothing, and the next wake tries again.
        videoAnswer=GPU_VIDEO_ENGINE;
        panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
        panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
        CHECK(device->s.up && !device->s.lost && !device->video_mc && videoStarts==starts+3);
        videoAnswer=0;
        panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
        panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
        CHECK(device->video_mc && videoStarts==starts+4);
        // Switched off on purpose stays off.
        CHECK(!loadVideo(c,out,false) && !device->video_mc);
        panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0);
        panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0);
        CHECK(device->s.up && !device->video_mc && videoStarts==starts+4);
        CHECK(!loadVideo(c,out,true) && device->video_mc); // still held at the end, where a leak would show
    }
    CHECK(!c->clientClose());
    c->release();
    {   // The last client leaving stops the chip and with it the video engines. The next client's first request starts
        // the chip, and the engines come back with it instead of waiting for a sleep.
        const int starts=videoStarts;
        CHECK(!device->s.up && !device->video_mc);
        CHECK(!s->newUserClient(task,nullptr,0,&c));
        a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
        a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
        a.scalarOutputCount=1; a.scalarOutput=out;
        CHECK(!call() && !out[0] && device->s.up && device->video_mc && videoStarts==starts+1);
        CHECK(!call() && !out[0] && videoStarts==starts+1); // once, not on every request
        CHECK(!c->clientClose());
        c->release();
    }
    s->stop(&pci);s->release();
    CHECK(!opens && !tasks && !allocated);
    CHECK(!thermalWrites);
    auto control=[&](unsigned action, unsigned rc, unsigned field){
        tvk_full_req q={HEADER(FULL,tvk_full_req),action,0};
        tvk_full_reply r={};
        a={}; a.structureInput=&q; a.structureInputSize=sizeof(q);
        a.structureOutput=&r; a.structureOutputSize=sizeof(r);
        a.scalarOutput=out; a.scalarOutputCount=1;
        return !call() && out[0]==rc && r.field==field && (divider&~7u)==0x40400000;
    };
    auto begin=[&]{
        s=new TVKGPU;
        const int before=thermalWrites;
        return s->start(&pci) && !s->newUserClient(task,nullptr,0,&c) && thermalWrites==before;
    };
    auto end=[&]{
        c->release(); s->stop(&pci); s->release();
        return divider==0x40400002 && !opens && !tasks && !allocated;
    };
    consoleArg=consoleOK=1;
    for(int mode=0;mode<=4;mode+=2){ // not asked for, or a value nobody defined
        fullArg=mode;
        CHECK(begin() && control(TVK_FULL_HALF,TVK_E_PERM,0) && end() && !thermalWrites);
    }
    fullArg=1;
    for(boot=1;boot<=2;++boot) CHECK(begin() && control(TVK_FULL_HALF,TVK_E_PERM,0) && end() && !thermalWrites);
    boot=3;
    divider=0x40400000; // not the state this was made for
    CHECK(begin() && control(TVK_FULL_HALF,TVK_E_PERM,0) && !thermalWrites);
    divider=0x40400002;
    CHECK(end());
    // Root only, and one step at a time.
    CHECK(begin());
    uid=1;
    CHECK(control(TVK_FULL_HALF,TVK_E_PERM,0));
    uid=0;
    CHECK(control(TVK_FULL_STATE,0,2) && control(TVK_FULL_NONE,TVK_E_INVALID,2) && !thermalWrites);
    CHECK(control(TVK_FULL_HALF,0,1) && control(TVK_FULL_NONE,0,0) && control(TVK_FULL_HALF,TVK_E_INVALID,0));
    CHECK(control(TVK_FULL_BACK,0,2) && thermalWrites==3);
    // Sleep puts it back and waking does not release it.
    CHECK(control(TVK_FULL_HALF,0,1));
    goSleep(s);
    CHECK(divider==0x40400002);
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(control(TVK_FULL_STATE,0,2));
    // It comes back by itself, later if it is asked for again.
    CHECK(control(TVK_FULL_HALF,0,1));
    for(int i=0;i<119;++i) thermalTimer->fire();
    CHECK(control(TVK_FULL_HALF,0,1));
    for(int i=0;i<119;++i) thermalTimer->fire();
    CHECK(control(TVK_FULL_STATE,0,1));
    thermalTimer->fire();
    CHECK(control(TVK_FULL_STATE,0,2));
    // Busy engine or running work: not now.
    regs[0x2500/4]=1;
    CHECK(control(TVK_FULL_HALF,TVK_E_BUSY,2));
    regs[0x2500/4]=0;
    // Refused before the first write: too warm, no believable reading, thresholds that protect nothing, a limiter at work.
    struct Bad { uint32_t reg,value,good; };
    const Bad bads[]={{0x20400,80,60},{0x20400,0,60},{0x20400,~0u,60},{0x20480,0,105},{0x20480,255,105},{0x20480,69,105},
                      {0x20008,0x40083880,0xc0083880},{0x20048,0x2a00,0x2200},{0x20048,0x2300,0x2200}};
    regs[0x20048/4]=0x2200;
    for(auto &b:bads){
        const int before=thermalWrites;
        regs[b.reg/4]=b.value;
        CHECK(control(TVK_FULL_HALF,TVK_E_DEVICE,2) && thermalWrites==before);
        regs[b.reg/4]=b.good;
    }
    // Stopping puts it back.
    CHECK(control(TVK_FULL_HALF,0,1) && end());
    // Each of the same faults while released puts it back, and it stays back until the next start.
    for(auto &b:bads){
        CHECK(begin() && control(TVK_FULL_HALF,0,1));
        regs[b.reg/4]=b.reg==0x20400 && b.value==80 ? 85 : b.value;
        thermalTimer->fire();
        CHECK(divider==0x40400002);
        regs[b.reg/4]=b.good;
        CHECK(control(TVK_FULL_HALF,TVK_E_DEVICE,2) && end());
    }
    // tvkfull=3: lifted by itself, in two steps, once she is cool and between submits.
    fullArg=3;
    auto look=[&](int times){ for(int i=0;i<times;++i){ clockExtra+=1000000000ull; deviceTimer->fire(); } };
    temp=84; // as right after a start
    CHECK(begin());
    look(20);
    CHECK(control(TVK_FULL_STATE,0,2));
    temp=79;
    look(2);
    CHECK(control(TVK_FULL_STATE,0,2));
    look(1);
    CHECK(control(TVK_FULL_STATE,0,1));
    look(1);
    CHECK(control(TVK_FULL_STATE,0,0));
    // Without a second passing nothing more is looked at, and there is no dead-man timer.
    for(int i=0;i<300;++i) thermalTimer->fire();
    CHECK(control(TVK_FULL_STATE,0,0));
    // Plain heat puts it back until she has cooled down.
    temp=85;
    thermalTimer->fire();
    look(20);
    CHECK(control(TVK_FULL_STATE,0,2));
    temp=70;
    look(4);
    CHECK(control(TVK_FULL_STATE,0,0));
    // Sleep puts it back, waking lifts it again only after new cool looks.
    goSleep(s);
    look(20);
    CHECK(divider==0x40400002);
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(divider==0x40400002);
    look(4);
    CHECK(control(TVK_FULL_STATE,0,0) && end());
    // Anything but plain heat holds until the next start.
    for(auto &b:bads){
        if(b.reg==0x20400 && b.value==80) continue;
        CHECK(begin());
        look(4);
        CHECK(control(TVK_FULL_STATE,0,0));
        regs[b.reg/4]=b.value;
        thermalTimer->fire();
        regs[b.reg/4]=b.good;
        look(20);
        CHECK(control(TVK_FULL_STATE,0,2) && end());
    }
    // tvkidle: the slower speed after two seconds without work, full speed again with the next job.
    auto job=[&]{
        static tvk_submit_req q={HEADER(SUBMIT,tvk_submit_req)};
        static tvk_submit_reply r;
        Descriptor d={&q,sizeof(q)};
        a={}; a.structureInputDescriptor=&d;
        a.structureOutput=&r; a.structureOutputSize=sizeof(r);
        a.scalarOutputCount=1; a.scalarOutput=out;
        call(); // the core refuses it, having nothing to run. The speed is raised before that.
    };
    auto quiet=[&](unsigned seconds){ clockExtra+=seconds*1000000000ull; thermalTimer->fire(); };
    temp=60;
    // A job starts the fake chip and nothing switches it off again, so each start gets a cold one.
    static decltype(regs) cold;
    for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i) cold[i]=regs[i];
    auto reset=[&]{ for(unsigned i=0;i<sizeof(regs)/sizeof(regs[0]);++i) regs[i]=cold[i]; };
    auto fresh=[&]{ reset(); return begin(); };
    idleArg=0; // off: a long pause changes nothing
    CHECK(fresh()); job(); look(4); quiet(30);
    CHECK(control(TVK_FULL_STATE,0,0) && end());
    idleArg=3; // a value nobody defined is off
    CHECK(fresh()); job(); look(4); quiet(30);
    CHECK(control(TVK_FULL_STATE,0,0) && end());
    for(idleArg=1;idleArg<=2;++idleArg){
        const unsigned low=idleArg;
        CHECK(fresh()); job(); look(4);
        CHECK(control(TVK_FULL_STATE,0,0));
        job(); quiet(1);
        CHECK(control(TVK_FULL_STATE,0,0));
        quiet(2);
        CHECK(control(TVK_FULL_STATE,0,low));
        const int writes=thermalWrites;
        quiet(5); quiet(5);
        CHECK(thermalWrites==writes && control(TVK_FULL_STATE,0,low));
        look(9); // the once-a-second lift leaves an idle chip alone
        CHECK(control(TVK_FULL_STATE,0,low));
        job(); // at once, not after three cool looks
        CHECK(control(TVK_FULL_STATE,0,0));
        s->g->pending=1; quiet(9); // a long job is not a pause
        CHECK(control(TVK_FULL_STATE,0,0));
        s->g->pending=0; quiet(9);
        CHECK(control(TVK_FULL_STATE,0,low));
        temp=84; job(); // too warm to lift: the old limit decides
        CHECK(control(TVK_FULL_STATE,0,low));
        temp=60; job();
        CHECK(control(TVK_FULL_STATE,0,0));
        temp=85; thermalTimer->fire(); // the guard still wins
        CHECK(control(TVK_FULL_STATE,0,2));
        job();
        CHECK(control(TVK_FULL_STATE,0,2));
        temp=60; look(4); quiet(9);
        CHECK(control(TVK_FULL_STATE,0,low));
        goSleep(s);
        CHECK(divider==0x40400002);
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        CHECK(divider==0x40400002);
        look(4);
        CHECK(control(TVK_FULL_STATE,0,0) && end());
    }
    idleArg=2; fullArg=1; // only together with the lift at start
    CHECK(fresh() && control(TVK_FULL_HALF,0,1)); quiet(9); job();
    CHECK(control(TVK_FULL_STATE,0,1) && end());
    idleArg=0;
    regs[0x20048/4]=0;
    consoleArg=consoleOK=fullArg=recoveryArg=0;
    // Width 0: without the memory asked for there is no start (2026-12-30, was 32 MiB).
    // Unsupported widths must keep the old upper bound. A changing
    // last word in the extension must abort before *any* arena writes.
    struct Case { int mb,sys,width; };
    const Case cases[]={{33,0,16},{-1,0,16},{16,0,16},{32,0,32},{64,0,64},
                        {128,0,0},{128,256,128},{184,0,0},{184,256,184},{96,0,0},{96,257,0},{96,1,96},{64,1,64},{160,0,16}};
    for (auto test : cases) {
        wideReads=wideWrites=combined=0;
        scatterArg=test.width>16?2:0;
        mbArg=test.mb;
        sysArg=test.sys;
        s=new TVKGPU;
        if(!test.width){
            CHECK(s->probe(&pci,nullptr) && !s->start(&pci));
            s->release();
            CHECK(!opens && !tasks && !allocated && !wideWrites);
            continue;
        }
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
            CHECK(wideReads==2); // without memory for the copy nothing is remapped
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
        CHECK(wideWrites==(test.width>16) && wideReads==(test.width>16?3:0));
        // Only the writable arena map combines stores. Every refused start above made none.
        CHECK(combined==1 && !mixedTypes);
        CHECK(!c->clientClose());
        c->release();
        s->stop(&pci);s->release();
        CHECK(!opens && !tasks && !allocated);
    }
    sysArg=0;
    // A refused combining map falls back to the uncached one. With tvkdirect=1 it is never asked for.
    for (int way=0; way<2; ++way) {
        combined=0; mbArg=32; failCombined=!way; directArg=way;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
        a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
        a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
        a.scalarOutputCount=1; a.scalarOutput=out;
        CHECK(!call() && !out[0] && !combined && !mixedTypes);
        CHECK(!c->clientClose());
        c->release();
        s->stop(&pci);s->release();
        CHECK(!opens && !tasks && !allocated);
    }
    failCombined=directArg=0;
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
    // The full SHOW dispatch shares the real ABI/core, display guard and lifetime paths.
    // Only channel execution, physical pages and MMIO are faked.
    denyOpen=0;
    showArg=desktopArg=1; mbArg=64; sysArg=16; importArg=2;
    frontWords[0]=0x636f7265;
    frontWords[1]=0x80<<10;
    frontWords[0x80/4]=0x10002;
    frontWords[0x84/4]=0xfffffff;
    // Rounds 3 to 5 again with chip sharing on: the desktop must not notice.
    {   // After a start with the lid closed the screen reads another layout: no picture switching (2027-01-02).
        regs[0x610b24/4]=regs[0x610b20/4]=0x8000;
        uid=88;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
        a={};a.scalarOutputCount=1;a.scalarOutput=out;a.structureInput=&ch;a.structureInputSize=sizeof(ch);
        a.structureOutput=&cr;a.structureOutputSize=sizeof(cr);
        CHECK(!call() && !out[0] && !device->show_slots);
        c->release(); s->stop(&pci); s->release();
        regs[0x610b24/4]=regs[0x610b20/4]=0x8003;
    }
    for(unsigned round=0;round<6;++round) {
        const unsigned death=round%3;
        shareArg=recoveryArg=round/3;
        uid=88;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
        auto request=[&](void *in,unsigned bytes,void *result=nullptr,unsigned n=0){
            a={};a.scalarOutputCount=1;a.scalarOutput=out;
            a.structureInput=in;a.structureInputSize=bytes;
            a.structureOutput=result;a.structureOutputSize=n;
            return call() ? ~0u : (unsigned)out[0];
        };
        CHECK(!request(&ch,sizeof(ch),&cr,sizeof(cr)) && device->show_slots==4);
        tvk_buffer_create_req source={HEADER(BUFFER_CREATE,tvk_buffer_create_req),5120*832,4096,2,0x70};
        tvk_import_req host={HEADER(IMPORT,tvk_import_req),userBase,sizeof(displayHost)};
        tvk_buffer_reply image={},linear={};
        CHECK(!request(&create,sizeof(create),&bo,sizeof(bo)));
        CHECK(!request(&source,sizeof(source),&image,sizeof(image)));
        CHECK(!request(&host,sizeof(host),&linear,sizeof(linear)));
        OSSymbol keyShow={"TVKPresentV1"};
        auto identity=new IOMemoryDescriptor;
        identity->size=sizeof(displayHost);identity->base=userPhys;
        TVKPresent r={sizeof(TVKPresent),TVK_PRESENT_SHOW,50,42,8192,2,identity};
        auto pipe=[&](unsigned action=TVK_PRESENT_SHOW) {
            r.action=action;
            return s->callPlatformFunction(&keyShow,false,&r,nullptr,nullptr,nullptr);
        };
        CHECK(pipe()==kIOReturnUnsupported && identity->refs==2);
        tvk_show_req begin={HEADER(SHOW,tvk_show_req),1,0,50};
        begin.action=TVK_SHOW_DROP;
        auto send=[&](tvk_show_req q){return request(&q,sizeof(q));};
        CHECK(!send(begin) && send(begin)==TVK_E_BUSY);
        auto publish=begin;
        publish.seed=42;publish.width=1280;publish.height=800;
        publish.action=TVK_SHOW_PUBLISH;publish.handle=image.handle;
        publish.pitch=5120;publish.tile_mode=0x40;
        publish.host_handle=linear.handle;publish.stride=8192;
        CHECK(send(publish)==TVK_E_INVALID); // no producer
        auto draw=[&](){
            submit.channel=cr.channel;submit.buffer_count=2;
            submit.buffers[0]={bo.handle,1};submit.buffers[1]={image.handle,2};
            a={};a.structureInputDescriptor=&desc;a.scalarOutputCount=1;a.scalarOutput=out;
            a.structureOutput=&reply;a.structureOutputSize=sizeof(reply);
            return !call() && !out[0];
        };
        CHECK(draw() && send(publish)==TVK_E_BUSY);
        CHECK(pipe()==kIOReturnBusy && !device->pending); // fence retired, layer still owes publish
        auto bad=publish;bad.offset=UINT64_MAX-4095;
        CHECK(send(bad)==TVK_E_INVALID);
        bad.offset=4096; CHECK(send(bad)==TVK_E_INVALID); // padded last block
        bad=publish;bad.handle=bo.handle;CHECK(send(bad)==TVK_E_INVALID);
        bad=publish;bad.handle+=4096;CHECK(send(bad)==TVK_E_INVALID);
        bad=publish;bad.tile_mode=0x41;CHECK(send(bad)==TVK_E_INVALID);
        bad=publish;bad.host_handle=bo.handle;CHECK(send(bad)==TVK_E_PERM);
        dmaMode=8;dmaBadOffset=sizeof(displayHost)-4096;
        CHECK(send(publish)==TVK_E_PERM); // last physical page
        dmaMode=0;dmaBadOffset=0;
        CHECK(!send(publish) && send(publish)==TVK_E_INVALID);
        { // A picture that can never be settled is an error, not "busy, ask again": the same call would never work.
            Picture *held=nullptr;
            for (auto &p : s->pictures) if (p.surface==50) held=&p;
            CHECK(held);
            const auto was=held->state;
            held->state=Picture::Poisoned;
            r.stride=5120;
            CHECK(pipe()==kIOReturnError);
            held->state=Picture::Pending;
            CHECK(pipe()==kIOReturnBusy); // this one can still be published
            held->state=was;
            r.stride=8192;
        }
        auto written=shows;
        CHECK(pipe()==kIOReturnSuccess && shows==written+1);
        // Reader consumes the current pixels before another transaction.
        auto src=arenaWords+((image.gpu_va-GPU_BASE)/4);
        src[0]=0x10203040;
        src[(12*64*5120+79*64*64+31*64+60)/4]=0xaabbccdd;
        src[6]=0x01020304;src[80]=0x05060708;
        displayHost[0]=0;displayHost[1280]=1;
        CHECK(!pipe(TVK_PRESENT_CPU) && displayHost[0]==0x10203040);
        CHECK(displayHost[799*2048+1279]==0xaabbccdd && displayHost[1280]==1);
        CHECK(displayHost[2048+2]==0x01020304 && displayHost[4*2048+4]==0x05060708); // measured order: words 6 and 80
        CHECK(pipe()==kIOReturnUnsupported && shows==written+1);
        auto ready=begin;ready.action=TVK_SHOW_READY;
        CHECK(!send(ready));
        ++begin.generation;++publish.generation;
        CHECK(!send(begin) && send(ready)==TVK_E_NOENT && draw());
        // An app hung and was reset meanwhile. The desktop's picture is whole.
        if (shareArg) {
            ++device->resets;
            ++device->share.owner[GPU_APP].resets;
        }
        CHECK(pipe()==kIOReturnBusy && !send(publish));
        if (shareArg) CHECK(pipe()==kIOReturnSuccess && shows==written+2);
        src[0]=0x44332211;
        if (death==2) {
            ++begin.generation;
            CHECK(!send(begin) && pipe()==kIOReturnBusy);
        }
        if (!death) {
            CHECK(!pipe(TVK_PRESENT_CLOSE) && displayHost[0]==0x44332211);
        }
        CHECK(!c->clientDied() && displayHost[0]==0x44332211 && identity->refs==1);
        c->release();identity->release();
        uid=0;
        s->stop(&pci);s->release();
        CHECK(!opens && !tasks && !allocated && !pinned);
    }
    { // Shut down with an app on the chip and no desktop: the screen's pipe may have handed a picture over, and its
      // descriptor is given back all the same.
        shareArg=recoveryArg=1;
        uid=501; processName="firefox"; consoleOK=1;
        s=new TVKGPU;
        CHECK(s->start(&pci));
        CHECK(!s->newUserClient(task,nullptr,0,&c));
        a={}; a.scalarOutput=out; a.scalarOutputCount=1;
        a.structureInput=&create; a.structureInputSize=sizeof create;
        a.structureOutput=&bo; a.structureOutputSize=sizeof bo;
        CHECK(!c->externalMethod(0,&a,nullptr,nullptr,nullptr) && !out[0] && device->s.active);
        OSSymbol keyShow={"TVKPresentV1"};
        auto identity=new IOMemoryDescriptor;
        identity->size=sizeof(displayHost);identity->base=userPhys;
        TVKPresent r={sizeof(TVKPresent),TVK_PRESENT_SHOW,50,42,8192,2,identity};
        CHECK(s->callPlatformFunction(&keyShow,false,&r,nullptr,nullptr,nullptr)==kIOReturnUnsupported && identity->refs==2);
        s->stop(&pci);
        CHECK(identity->refs==1);
        CHECK(!c->clientClose()); c->release(); s->release(); identity->release();
        uid=0; consoleOK=0;
    }
    shareArg=recoveryArg=0;
    showArg=desktopArg=mbArg=sysArg=importArg=0;
    frontWords[0]=frontWords[1]=0;
    // tvkboot=1: the firmware's console is the proof while the picture stands still.
    stillPicture=true;
    const PE_Video good={0xaf010000,8192,1280,800,32};
    auto starts=[&](bool chip){
        auto t=new TVKGPU;
        const unsigned before=up;
        bool ok=t->start(&pci) && !t->newUserClient(task,nullptr,0,&c);
        a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
        a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
        a.scalarOutputCount=1; a.scalarOutput=out;
        ok=ok && !call() && out[0]==(chip?0:TVK_E_DEVICE) && up==before+chip;
        c->clientClose(); c->release();
        t->stop(&pci); t->release();
        return ok && !opens && !tasks && !allocated;
    };
    console=good;
    bootAnswer=2;
    CHECK(starts(false)); // without tvkboot the console proves nothing
    tvkbootArg=1;
    CHECK(starts(true));
    const int others[]={-1,0,1,3};
    for (int answer : others) { // none yet, none, the script, fallen back
        bootAnswer=answer;
        CHECK(starts(false) && bootAnswer==answer);
    }
    bootAnswer=2;
    nvramReads=0;
    scriptArg=1;
    CHECK(starts(false) && !nvramReads); // tvkscript wins
    scriptArg=0; off=1;
    s=new TVKGPU;
    CHECK(!s->probe(&pci,nullptr)); // tvkoff wins
    s->release();
    off=0;
    badStarts=2;
    CHECK(starts(true) && !nvramReads && bootAnswer==2); // the count is the accelerator's business, and nothing is written
    // The answer comes after this kext's start, as when it attaches first.
    bootAnswer=-1;
    s=new TVKGPU;
    CHECK(s->start(&pci));
    bootAnswer=2;
    CHECK(!s->newUserClient(task,nullptr,0,&c));
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0]);
    c->clientClose(); c->release();
    s->stop(&pci); s->release();
    // Each wrong value of the console alone.
    const PE_Video wrongs[]={PE_Video{0xaf000000,8192,1280,800,32},PE_Video{0xaf020000,8192,1280,800,32},
                       PE_Video{0,8192,1280,800,32},PE_Video{0xaf010000,5120,1280,800,32},
                       PE_Video{0xaf010000,8192,1024,800,32},PE_Video{0xaf010000,8192,1280,768,32},
                       PE_Video{0xaf010000,8192,1280,800,16}};
    for (auto &wrong : wrongs) {
        console=wrong;
        CHECK(starts(false));
    }
    // Good proof, but another refusal of safe(): a queued flip.
    console=good;
    regs[0x610a84/4]=1;
    CHECK(starts(false));
    regs[0x610a84/4]=0x100;
    // The colour table may be on: only ours, on the first head, in one of its two places.
    const auto lut=[&](uint32_t head,uint32_t on,uint32_t at,uint32_t memory){
        regs[(0x610a28+head)/4]=regs[(0x610a24+head)/4]=on;
        regs[(0x610a30+head)/4]=regs[(0x610a2c+head)/4]=at;
        regs[(0x610c60+head)/4]=regs[(0x610c5c+head)/4]=memory;
    };
    lut(0,0xc0000000u,0x29000,0x636f7265); CHECK(starts(true));
    lut(0,0xc0000000u,0x29010,0x636f7265); CHECK(starts(true));
    lut(0,0xc0000000u,0x40000,0x636f7265); CHECK(starts(false)); // inside the arena
    lut(0,0xc0000000u,0x29000,0x12345678); CHECK(starts(false)); // another memory object
    lut(0,0x80000000u,0x29000,0x636f7265); CHECK(starts(false)); // another mode
    lut(0,0,0x29000,0x636f7265); CHECK(starts(false));           // off, but the memory still named
    lut(0,0,0,0);
    lut(0x540,0xc0000000u,0x29000,0x636f7265); CHECK(starts(false)); // the second head stays off
    lut(0x540,0,0,0);
    // After a system sleep the display looks names up in our table: believed only when its one entry is right.
    regs[0x610010/4]=0x29109; CHECK(starts(true)); // empty table: as unknown as the firmware's, the console proof decides
    regs[0x610010/4]=0x29209; CHECK(starts(false)); // some other place
    regs[0x610010/4]=1;
    // Only the measured console at a known place, also behind BAR3, and only where the window is long enough.
    const char *why;
    TVKConsole seen={0xaf010000,1280,800,8192,32,{0xd0000000,0xce000000},{0x10000000,0x2000000}};
    CHECK(tvkConsoleAt(&seen,&why)==TVK_AT_STOLEN);
    seen.base=0xd0010000; CHECK(tvkConsoleAt(&seen,&why)==TVK_AT_BAR1);
    seen.base=0xce010000; CHECK(tvkConsoleAt(&seen,&why)==TVK_AT_BAR3);
    seen.barLength[1]=0x640000; CHECK(!tvkConsoleAt(&seen,&why));
    seen.base=0x10000; seen.bar[0]=seen.bar[1]=0; CHECK(!tvkConsoleAt(&seen,&why));
    // The block layout measured on the test Mac, and no two pixels in one place.
    const struct {unsigned x,y,at;} known[]={{0,0,0},{1,0,4},{0,1,8},{15,31,2044},{16,0,2048},{517,273,2163788},{1279,799,6455292}};
    for (auto &k : known) CHECK(tvkBlockAt(k.x,k.y,0x8003)==k.at);
    static bool taken[4096];
    for (unsigned h=0;h<2;++h) {
        for (auto &t : taken) t=false;
        for (unsigned y=0;y<(h?4u:32u);++y) for (unsigned x=0;x<(h?1024u:128u);++x) {
            const unsigned k=tvkBlockAt(x,y,h?0x8000:0x8003)/4;
            CHECK(k<4096 && !taken[k]);
            taken[k]=true;
        }
    }
    // Every block height that is let through keeps the looks inside the picture; the register's larger ones do not.
    for (unsigned h=0;h<=5;++h) {
        CHECK(tvkStorageFits(0x8000|h));
        for (unsigned i=0;i<TVK_LOOKS;++i)
            CHECK(tvkBlockAt(tvkLookX(i),tvkLookY(i),h)+4<=TVK_CONSOLE_BYTES);
    }
    for (unsigned h=6;h<16;++h) CHECK(!tvkStorageFits(0x8000|h));
    // Through the card's window the pixels must be the ones in stolen memory.
    pci.bar1.address=windowBar; pci.bar1.n=0x10000000;
    console.v_baseAddr=windowBar+0x10000;
    const unsigned storages[]={0x8003,0x8000};
    for (unsigned storage : storages) {
        regs[0x610b24/4]=regs[0x610b20/4]=storage;
        for (unsigned y=0;y<800;++y) for (unsigned x=0;x<1280;++x) {
            const uint32_t pixel=(x*7919+y*104729)&0xffffff;
            windowWords[y*2048+x]=pixel;
            frontWords[(0x10000+tvkBlockAt(x,y,storage))/4]=pixel;
        }
        CHECK(starts(true));
    }
    console.v_baseAddr|=1; // a flag, not part of the address
    CHECK(starts(true));
    pci.bar1.n=0x600000;
    CHECK(starts(false)); // the window is too short
    pci.bar1.n=0x10000000;
    for (auto &w : windowWords) w^=0x10101;
    CHECK(starts(false)); // the window shows other memory
    regs[0x610b24/4]=regs[0x610b20/4]=0x8000;
    stillPicture=false; tvkbootArg=0; badStarts=bootAnswer=-1; console={};
    // The registry changes while drivers still attach: look again, then start with all the memory (2026-12-30).
    int sysBefore=sysArg;
    auto startsWithMemory=[&](bool expected){
        auto t=new TVKGPU;
        bool ok=t->start(&pci);
        if(ok){ t->stop(&pci); }
        t->release();
        return ok==expected;
    };
    sysArg=128;
    registryBusy=3;
    CHECK(startsWithMemory(true) && !registryBusy);
    // No system memory for certain: no start at all, never a smaller desktop.
    registryCase=1;
    CHECK(startsWithMemory(false));
    registryCase=2;
    CHECK(startsWithMemory(false));
    registryCase=0;
    sysArg=sysBefore;
    regs[0x610b24/4]=regs[0x610b20/4]=0x8003; // picture switching below needs the usual layout
    // Both clients use the real externalMethod dispatch. Test admission
    // again on an open connection, and keep import tied to the caller.
    for (int mode=1;mode<=2;mode++) {
        recoveryArg=1; shareArg=mode; desktopArg=consoleOK=showArg=1; sysArg=16;
        mbArg=64; uid=88;
        holdArg=mode==2 ? 2 : 0;
        s=new TVKGPU;
        CHECK(s->start(&pci));
        IOUserClient *ws=nullptr,*other=nullptr;
        CHECK(!s->newUserClient(task,nullptr,0,&ws));
        auto invoke=[&](IOUserClient *client,void *q,unsigned bytes){
            a={}; a.scalarOutput=out; a.scalarOutputCount=1;
            a.structureInput=q; a.structureInputSize=bytes;
            a.structureOutput=&bo; a.structureOutputSize=sizeof bo;
            return client->externalMethod(0,&a,nullptr,nullptr,nullptr);
        };
        CHECK(!invoke(ws,&create,sizeof create) && !out[0]);
        uid=501;
        processName="plugin-container";
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        processName="Firefox GPU Helper"; // not on the list in this copy
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        const char *nearly[]={"Patina","patin","patina2","patina-helper"};
        for (auto close : nearly) {
            processName=close;
            CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        }
        processName="patina";
        CHECK(s->newUserClient(task,nullptr,1,&other)==kIOReturnNotPrivileged); // no more than firefox gets
        CHECK(!s->newUserClient(task,nullptr,0,&other));
        CHECK(!other->clientClose()); other->release();
        // With sharing on, root is let in only as the video firmware loader, and only with tvkvideo=1.
        uid=0; consoleOK=0; processName="tvk-metal-video";
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        videoArg=1; processName="tvk-metal-videos";
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        processName="tvk-metal-video";
        CHECK(!s->newUserClient(task,nullptr,0,&other));
        CHECK(!other->clientClose()); other->release();
        videoArg=0; uid=501; consoleOK=1;
        processName="firefox";
        CHECK(s->newUserClient(task,nullptr,1,&other)==kIOReturnNotPrivileged);
        CHECK(!s->newUserClient(task,nullptr,0,&c));
        busyFor=0;
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnBusy && busyFor==321); // it may ask again
        busyFor=0; processName="firefoxes";
        CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged && !busyFor); // it may not
        processName="firefox";
        tvk_hdr look=create.hdr;
        look.op=TVK_OP_GET_INFO; look.size=sizeof look;
        alignas(8) tvk_info_reply info;
        a={}; a.scalarOutput=out; a.scalarOutputCount=1;
        a.structureInput=&look; a.structureInputSize=sizeof look;
        a.structureOutput=&info; a.structureOutputSize=sizeof info;
        CHECK(!c->externalMethod(0,&a,nullptr,nullptr,nullptr) && !out[0] && info.chipset==0xaf);
        CHECK(!gpu_app(device) && !device->share.owner[GPU_APP].initialized); // a look takes no turn
        CHECK(!invoke(c,&create,sizeof create) && !out[0] && gpu_app(device));
        tvk_channel_create_req line={HEADER(CHANNEL_CREATE,tvk_channel_create_req),1};
        line.objects[0]={1,TVK_CLASS_2D};
        tvk_channel_reply lined={};
        a={}; a.scalarOutput=out; a.scalarOutputCount=1;
        a.structureInput=&line; a.structureInputSize=sizeof line;
        a.structureOutput=&lined; a.structureOutputSize=sizeof lined;
        CHECK(!c->externalMethod(0,&a,nullptr,nullptr,nullptr) && !out[0]);
        for (int gone=0;gone<2;gone++) {
            submit.channel=lined.channel; submit.buffer_count=0; submit.push_count=0;
            turnOf=s; spins=0; logout=gone; sleepHook=signalled;
            s->queued[GPU_DESKTOP]=1; s->streak=0;
            a={}; a.structureInputDescriptor=&desc; a.scalarOutput=out; a.scalarOutputCount=1;
            a.structureOutput=&reply; a.structureOutputSize=sizeof reply;
            CHECK(c->externalMethod(0,&a,nullptr,nullptr,nullptr)==(gone?kIOReturnNotPrivileged:kIOReturnSuccess) && spins==1);
            sleepHook=nullptr; consoleOK=1;
        }
        // tvkhold: the app stays off the chip while the desktop is between
        // two batches of one picture, but never longer than 20 ms.
        CHECK(s->grace==(holdArg ? 2000000u : 0u)); // off unless the boot argument asks
        turnOf=s; s->grace=0; s->longest=20000000;
        auto desktop=[&](){ uid=88; auto rc=invoke(ws,&create,sizeof create); uid=501; return rc==kIOReturnSuccess && !out[0]; };
        auto held=[&](unsigned long long grace,int (*hook)(int)){
            s->grace=0;
            if (!desktop()) return 1000000u; // the desktop has the chip
            s->grace=grace; s->quiet=mach_absolute_time();
            spins=0; sleepHook=hook;
            auto rc=invoke(c,&create,sizeof create);
            sleepHook=nullptr;
            return rc || out[0] ? 1000000u : spins;
        };
        // Only the end of the desktop's own batch starts a grace period.
        CHECK(desktop()); s->quiet=0; device->pending=1; s->finish(true);
        CHECK(s->quiet);
        CHECK(!invoke(c,&create,sizeof create) && !out[0]);
        s->quiet=0; device->pending=1; s->finish(true);
        CHECK(!s->quiet);
        CHECK(held(0,oneLater)==0);
        unsigned waited=held(2000000,oneLater);
        CHECK(waited>=2 && waited<=3); // one grace period
        // A look asks the chip nothing, so it does not wait even while the desktop holds the turn.
        CHECK(desktop()); s->grace=2000000; s->quiet=mach_absolute_time(); spins=0; sleepHook=oneLater;
        a={}; a.scalarOutput=out; a.scalarOutputCount=1;
        a.structureInput=&look; a.structureInputSize=sizeof look;
        a.structureOutput=&info; a.structureOutputSize=sizeof info;
        CHECK(!c->externalMethod(0,&a,nullptr,nullptr,nullptr) && !out[0] && !spins && !gpu_app(device));
        sleepHook=nullptr;
        waited=held(2000000,oneLaterDesktopBusy);
        CHECK(waited>=19 && waited<=21); // a busy desktop cannot starve the app
        spins=0; sleepHook=oneLaterDesktopBusy;
        s->quiet=mach_absolute_time();
        CHECK(!invoke(c,&create,sizeof create) && !out[0] && !spins); // the app has the turn already
        CHECK(desktop() && !spins); // the desktop is never held
        sleepHook=nullptr; s->grace=0;
        CHECK(!invoke(c,&create,sizeof create) && !out[0]); // the app ends with the turn, as before
        consoleOK=0;
        CHECK(invoke(c,&create,sizeof create)==kIOReturnNotPrivileged);
        consoleOK=1;
        tvk_import_req own={HEADER(IMPORT,tvk_import_req),userBase,4096};
        CHECK(!invoke(c,&own,sizeof own) && out[0]==(mode==1?TVK_E_PERM:TVK_OK));
        for (unsigned op=0;op<3;op++) {
            tvk_hdr forbidden=own.hdr;
            forbidden.op=op==0?TVK_OP_FULL:op==1?TVK_OP_SHOW:TVK_OP_CYCLE;
            CHECK(!invoke(c,&forbidden,sizeof forbidden) && out[0]==TVK_E_PERM);
        }
        uid=88;
        OSSymbol show={"TVKPresentV1"};
        TVKPresent shown={sizeof(TVKPresent),TVK_PRESENT_CLOSE,50,42,8192,2,nullptr};
        auto tell=[&](unsigned action){
            shown.action=action;
            return s->callPlatformFunction(&show,false,&shown,nullptr,nullptr,nullptr);
        };
        tlbFails=-1;
        CHECK(tell(TVK_PRESENT_CPU)==kIOReturnError); // the switch failed, nothing is settled
        tlbFails=0;
        CHECK(!invoke(ws,&create,sizeof create) && !out[0] && !gpu_app(device));
        s->keepVideo(static_cast<uint32_t *>(IOMalloc(TVKGPU::VideoBytes)));
        device->video_mc=1;
        goSleep(s);
        CHECK(!device->s.up && !device->video_mc);
        CHECK(!c->clientDied()); c->release();
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        CHECK(!device->share.owner[GPU_APP].id && device->s.up && device->video_mc);
        CHECK(!invoke(ws,&create,sizeof create) && !out[0]);
        CHECK(!ws->clientClose()); ws->release();
        uid=501; // an app alone has the chip, the desktop isn't there yet
        CHECK(!s->newUserClient(task,nullptr,0,&c) && !invoke(c,&create,sizeof create) && !out[0] && gpu_app(device));
        CHECK(!tell(TVK_PRESENT_CLOSE) && !tell(TVK_PRESENT_CPU) && tell(TVK_PRESENT_SHOW)==kIOReturnUnsupported);
        CHECK(!c->clientDied()); c->release();
        s->stop(&pci); s->release();
        CHECK(!opens && !tasks && !allocated);
    }
    // tvkplayer=1: our own players have a place beside the browser's, and nobody new gets in (2027-01-01).
    for (int with=0;with<2;with++) {
        recoveryArg=1; shareArg=1; playerArg=with; arenaFree=32u<<20; desktopArg=consoleOK=showArg=1; sysArg=16; mbArg=64; uid=88;
        s=new TVKGPU;
        CHECK(s->start(&pci));
        CHECK(s->g->share.owners==unsigned(with?3:2) && s->imageBytes==size_t(with?6:4)<<20);
        IOUserClient *ws=nullptr,*web=nullptr,*tube=nullptr,*other=nullptr;
        CHECK(!s->newUserClient(task,nullptr,0,&ws));
        uid=501;
        processName="patina";
        CHECK(!s->newUserClient(task,nullptr,0,&web));
        processName="tvk-metal-tube";
        int rc=s->newUserClient(task,nullptr,0,&tube);
        CHECK(rc==(with?kIOReturnSuccess:kIOReturnBusy));
        const char *refused[]={"tvk-metal","tvk-metal-","tvk-metalx","plugin-container","patina-helper"};
        for (auto name : refused) {
            processName=name;
            CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnNotPrivileged);
        }
        if (with) {
            processName="tvk-metal-rdp";
            CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnBusy); // one player at a time
            processName="firefox";
            CHECK(s->newUserClient(task,nullptr,0,&other)==kIOReturnBusy); // and the browser's place is the browser's
            CHECK(static_cast<TVKGPUClient *>(web)->role==GPU_APP && static_cast<TVKGPUClient *>(tube)->role==GPU_PLAYER);
            auto ask=[&](IOUserClient *client){
                a={}; a.scalarOutput=out; a.scalarOutputCount=1;
                a.structureInput=&create; a.structureInputSize=sizeof create;
                a.structureOutput=&bo; a.structureOutputSize=sizeof bo;
                auto got=client->externalMethod(0,&a,nullptr,nullptr,nullptr);
                return got ? 1000 : int(int64_t(out[0]));
            };
            uid=88; CHECK(!ask(ws)); uid=501;
            CHECK(!ask(tube) && gpu_role(device)==GPU_PLAYER);
            CHECK(!ask(web) && gpu_role(device)==GPU_APP);
            device->share.owner[GPU_APP].failed=1; // the browser's fault
            CHECK(ask(web)==TVK_E_DEVICE && !ask(tube));
            // Both end while she sleeps, and their places are free again after the wake.
            uid=88; CHECK(!ask(ws)); uid=501;
            goSleep(s);
            CHECK(!web->clientDied() && !tube->clientDied());
            web->release(); tube->release();
            sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
            CHECK(!device->share.owner[GPU_APP].id && !device->share.owner[GPU_PLAYER].id && device->s.up);
            processName="tvk-metal-tube";
            CHECK(!s->newUserClient(task,nullptr,0,&tube));
            CHECK(!tube->clientClose()); tube->release();
        } else { CHECK(!web->clientClose()); web->release(); }
        uid=88; CHECK(!ws->clientClose()); ws->release();
        s->stop(&pci); s->release();
    }
    // tvkside=1: the player's video runs while the desktop draws. Neither waits for the other (2027-01-02).
    for (int side=0;side<3;side++) { // 2: side by side, and a copy to the screen is what meets the fault
        recoveryArg=1; shareArg=1; playerArg=1; sideArg=!!side; arenaFree=32u<<20; desktopArg=consoleOK=showArg=1; sysArg=16; mbArg=64; uid=88;
        s=new TVKGPU;
        CHECK(s->start(&pci) && s->g->share.side==unsigned(!!side));
        IOUserClient *who[GPU_OWNERS]={};
        CHECK(!s->newUserClient(task,nullptr,0,&who[GPU_DESKTOP]));
        uid=501; processName="tvk-metal-tube";
        CHECK(!s->newUserClient(task,nullptr,0,&who[GPU_PLAYER]));
        auto ask=[&](unsigned role,void *q,size_t n,void *r,size_t m){
            uid=role ? 501 : 88;
            a={}; a.scalarOutput=out; a.scalarOutputCount=1;
            a.structureInput=q; a.structureInputSize=n; a.structureOutput=r; a.structureOutputSize=m;
            auto got=who[role]->externalMethod(0,&a,nullptr,nullptr,nullptr);
            return got ? 1000 : int(int64_t(out[0]));
        };
        static tvk_submit_req batch[GPU_OWNERS];
        auto join=[&](unsigned role){
            tvk_buffer_reply b={}; tvk_channel_reply line={};
            tvk_channel_create_req q={HEADER(CHANNEL_CREATE,tvk_channel_create_req),1};
            q.objects[0]={0xbeef5097,role ? uint32_t(TVK_CLASS_MSVLD) : uint32_t(TVK_CLASS_3D)};
            if (ask(role,&create,sizeof create,&b,sizeof b) || ask(role,&q,sizeof q,&line,sizeof line)) return 1;
            batch[role]={HEADER(SUBMIT,tvk_submit_req)};
            batch[role].channel=line.channel; batch[role].buffer_count=batch[role].push_count=1;
            batch[role].buffers[0]={b.handle,3}; batch[role].pushes[0]={0,0,0,4};
            return 0;
        };
        auto go=[&](unsigned role){
            uid=role ? 501 : 88;
            Descriptor d={&batch[role],sizeof batch[role]};
            tvk_submit_reply r={};
            a={}; a.structureInputDescriptor=&d; a.scalarOutputCount=1; a.scalarOutput=out;
            a.structureOutput=&r; a.structureOutputSize=sizeof r;
            auto got=who[role]->externalMethod(0,&a,nullptr,nullptr,nullptr);
            return got ? 1000 : int(int64_t(out[0]));
        };
        auto state=[&](unsigned role,uint64_t ns){
            tvk_wait_req w={HEADER(WAIT,tvk_wait_req),batch[role].buffers[0].handle,0,ns};
            return ask(role,&w,sizeof w,nullptr,0);
        };
        CHECK(!join(GPU_DESKTOP) && !join(GPU_PLAYER));
        working=1u<<GPU_PLAYER;
        CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
        if (!side) { // one after the other: the decoder's job had to end first
            CHECK(!gpu_busy(device) || gpu_role(device)==GPU_DESKTOP);
            CHECK(!state(GPU_PLAYER,0));
        } else {
            CHECK(device->pending && device->share.owner[GPU_PLAYER].pending);
            CHECK(state(GPU_PLAYER,0)==TVK_E_BUSY && gpu_role(device)==GPU_DESKTOP); // asking takes no turn
            CHECK(!state(GPU_DESKTOP,0) && device->share.owner[GPU_PLAYER].pending);
            // The timer ends the player's job, and so does a player that waits for it, without the turn.
            s->timer->fire();
            CHECK(device->share.owner[GPU_PLAYER].pending);
            working=0; s->timer->fire();
            CHECK(!gpu_busy(device) && !state(GPU_PLAYER,0) && gpu_role(device)==GPU_DESKTOP);
            working=1u<<GPU_PLAYER;
            CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP));
            working=0;
            CHECK(!state(GPU_PLAYER,1000000) && gpu_role(device)==GPU_DESKTOP);
            // A desktop at work holds an app up, but not a player's video.
            working=1u<<GPU_DESKTOP; s->grace=2000000; s->longest=20000000; s->quiet=mach_absolute_time();
            CHECK(!go(GPU_DESKTOP)); spins=0; sleepHook=oneLater;
            CHECK(!go(GPU_PLAYER) && !spins && device->share.owner[GPU_DESKTOP].pending);
            sleepHook=nullptr; s->grace=0;
            // A browser that kept a video channel sends the player's off the chip. The player's job ends in the kext, where
            // its memory is merged, and not on the way in gpu_select (review 2027-01-02).
            working=0; s->finishAll(true);
            uid=501; processName="firefox";
            CHECK(!s->newUserClient(task,nullptr,0,&who[GPU_APP]) && !join(GPU_APP));
            for (int beside=0;beside<2;beside++) { // the player has the turn, or is beside the desktop
                working=1u<<GPU_PLAYER;
                CHECK(!go(GPU_PLAYER) && (!beside || !go(GPU_DESKTOP)) && gpu_busy(device));
                const auto merged=s->metricsOf(GPU_PLAYER).batches;
                CHECK(!go(GPU_APP) && s->metricsOf(GPU_PLAYER).batches==merged+1);
            }
            working=0;
            uid=501; CHECK(!who[GPU_APP]->clientClose()); who[GPU_APP]->release();
            // Sleep ends both, and both carry on afterwards.
            goSleep(s);
            CHECK(!gpu_busy(device) && !device->s.up);
            sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
            CHECK(device->s.up && !state(GPU_PLAYER,0) && !state(GPU_DESKTOP,0));
            working=1u<<GPU_PLAYER;
            CHECK(!go(GPU_PLAYER) && !go(GPU_DESKTOP) && device->share.owner[GPU_PLAYER].pending);
        }
        if (side) { // a fault in the video, and the desktop is the first to ask for something
            trouble=true;
            if (side==2) {
                OSSymbol keyShow={"TVKPresentV1"};
                TVKPresent r={sizeof(TVKPresent),TVK_PRESENT_CLOSE,50,42,8192,2,nullptr};
                CHECK(device->show_slots && s->callPlatformFunction(&keyShow,false,&r,nullptr,nullptr,nullptr)==kIOReturnSuccess);
                CHECK(!trouble && !device->s.lost && !gpu_busy(device));
            }
            CHECK(!go(GPU_DESKTOP) && !trouble && !device->s.lost && !device->share.owner[GPU_PLAYER].pending);
            CHECK(go(GPU_PLAYER)==TVK_E_DEVICE);
        }
        // The player quits in the middle, and the desktop carries on.
        uid=501; CHECK(!who[GPU_PLAYER]->clientClose()); who[GPU_PLAYER]->release();
        CHECK(!device->share.owner[GPU_PLAYER].id && !device->s.lost && gpu_beside(device)==GPU_OWNERS);
        working=0;
        CHECK(!go(GPU_DESKTOP) && !state(GPU_DESKTOP,0));
        uid=88; CHECK(!who[GPU_DESKTOP]->clientClose()); who[GPU_DESKTOP]->release();
        s->stop(&pci); s->release();
    }
    sideArg=0;
    // A display wake checks the chip again, and that takes a copy of the whole arena. No memory for it is no reason to
    // give the chip up: it stays off and the next wake or request tries again (review 2027-01-02).
    for (int refusal=0; refusal<3; ++refusal) { // 0: memory only. 1: then a real refusal. 2: a restart meanwhile.
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; shareArg=1; desktopArg=consoleOK=showArg=1; sysArg=16; mbArg=64; uid=88; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci));
        IOUserClient *ws=nullptr,*web=nullptr;
        CHECK(!s->newUserClient(task,nullptr,0,&ws));
        auto invoke=[&](IOUserClient *client){
            a={}; a.scalarOutput=out; a.scalarOutputCount=1;
            a.structureInput=&create; a.structureInputSize=sizeof create;
            a.structureOutput=&bo; a.structureOutputSize=sizeof bo;
            return client->externalMethod(0,&a,nullptr,nullptr,nullptr);
        };
        auto displayOff=[&]{ panelAction(s,nullptr,kIOMessageDeviceWillPowerOff,s,nullptr,0); };
        auto displayOn=[&]{ panelAction(s,nullptr,kIOMessageDeviceHasPoweredOn,s,nullptr,0); };
        auto off=[&]{ return !device->s.lost && !device->s.up && s->parked; };
        auto on=[&]{ return !device->s.lost && device->s.up && !s->parked; };
        CHECK(!invoke(ws) && !out[0] && device->s.up);
        displayOff();
        failSnapshots=1; displayOn(); // a short shortage is over before the wake is
        CHECK(on() && !failSnapshots);
        displayOff();
        failSnapshot=true; displayOn();
        CHECK(off());
        const unsigned started=up, maps=wideReads+wideWrites;
        if (refusal==2) {
            sleepAction(s,nullptr,kIOMessageSystemWillRestart,s,nullptr,0);
            CHECK(!s->online && !s->parked && device->s.lost);
        } else {
            CHECK(invoke(ws)==kIOReturnBusy && off()); // nothing runs on a chip that was not brought back
            uint64_t key=1;
            a={}; a.scalarInput=&key; a.scalarInputCount=1; a.scalarOutput=out; a.scalarOutputCount=2;
            CHECK(ws->externalMethod(1,&a,nullptr,nullptr,nullptr)==kIOReturnBusy);
            a.scalarOutputCount=0;
            CHECK(ws->externalMethod(2,&a,nullptr,nullptr,nullptr)==kIOReturnBusy && off());
            uid=501; processName="firefox";
            CHECK(s->newUserClient(task,nullptr,0,&web)==kIOReturnBusy);
            uid=88;
            CHECK(up==started && wideReads+wideWrites==maps); // and nothing was remapped
            displayOff(); displayOn();
            CHECK(off());
        }
        failSnapshot=false;
        if (refusal==1) {
            // One that only safe() sees: the arena changes under the comparison.
            mutateTail=1; displayOff(); displayOn(); mutateTail=0;
            CHECK(device->s.lost && !device->s.up && !s->parked);
            displayOff(); displayOn();
            CHECK(device->s.lost && !device->s.up);
        } else if (!refusal) {
            displayOff(); displayOn(); // a later wake
            CHECK(on() && !invoke(ws) && !out[0]);
            displayOff(); failSnapshot=true; displayOn(); failSnapshot=false;
            CHECK(off() && !invoke(ws) && !out[0] && on()); // or a request
            displayOff(); failSnapshot=true; displayOn();
            goSleep(s); // system sleep with the chip still off
            CHECK(off());
            failSnapshot=false;
            sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
            CHECK(on() && !invoke(ws) && !out[0]);
            displayOff(); failSnapshot=true; displayOn();
            CHECK(!ws->clientClose()); ws->release(); // the desktop ends meanwhile
            CHECK(off() && device->share.owner[GPU_DESKTOP].id);
            failSnapshot=false; displayOff(); displayOn();
            // It is closed now, and with no client left the chip is stopped again.
            CHECK(!device->s.lost && !s->parked && !device->share.owner[GPU_DESKTOP].id);
        }
        if (refusal) { CHECK(!ws->clientClose()); ws->release(); }
        s->stop(&pci); s->release();
        if (refusal) arenaOwner=nullptr; // a lost device keeps the arena to itself
        uid=shareArg=desktopArg=consoleOK=showArg=sysArg=mbArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    playerArg=0; arenaFree=0;
    uid=shareArg=desktopArg=consoleOK=showArg=sysArg=mbArg=0;
    // A real sleep leaves the chip cold (Wake.h). With tvkwake=1 it is put back and the chip side goes on.
    {
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; wakeArg=1; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
        a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
        a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
        a.scalarOutputCount=1; a.scalarOutput=out;
        CHECK(!call() && !out[0]);
        regs[0x61c080/4]=0xb98; regs[0x61c084/4]=0x5e8; regs[0x61c004/4]=1; regs[0x614104/4]=0x000d0125;
        // TVKReplayWake: only for root, only after a real wake.
        OSDictionary asked; OSNumber number; asked.number=&number; number.wide=0xffffffffu;
        CHECK(s->setProperties(&asked)==kIOReturnNotReady && !s->replays);
        goSleep(s);
        CHECK(!device->s.up);
        const uint32_t units=regs[0x200/4];
        regs[0x100e10/4]=regs[0x100e14/4]=0; regs[0x200/4]=0x40030000; regs[0x32f4/4]=0; regs[0x2604/4]=0x0f7b96f9;
        regs[0x61c080/4]=regs[0x61c084/4]=0; regs[0x614104/4]=0x0007073a; regs[0x610a3c/4]=0xdae46fba;
        regs[0x610b1c/4]=0xa8936614;
        s->setPowerState(1,nullptr);
        CHECK(!device->s.lost && device->s.up);
        CHECK(regs[0x100e10/4]==GPU_PHYS>>12 && regs[0x614104/4]==0x000d0125 && regs[0x61c080/4]==0xb98);
        CHECK((regs[0x200/4]&~(1u<<12))==(units&~(1u<<12)) && regs[0x61c084/4]==(0x5e8|1u<<31));
        number.wide=0xffffffffu; CHECK(s->setProperties(&asked)==kIOReturnNotReady); // still a dark wake
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        uid=1; CHECK(s->setProperties(&asked)==kIOReturnNotPrivileged && !s->replays); uid=0;
        asked.number=nullptr; CHECK(s->setProperties(&asked)==kIOReturnUnsupported); asked.number=&number;
        number.wide=1ull<<44; CHECK(s->setProperties(&asked)==kIOReturnBadArgument && !s->replays);
        number.wide=0xffffffffu; // no video BIOS in this test, so it runs and lights nothing
        CHECK(s->setProperties(&asked)==kIOReturnIOError && s->replays==1 && device->s.up && !device->s.lost);
        regs[0x610a3c/4]=0x636f7265; regs[0x610b1c/4]=0x03200500; regs[0x100e10/4]=GPU_PHYS>>12; regs[0x100e14/4]=0x10000;
        c->clientClose(); c->release(); s->stop(&pci); s->release();
        wakeArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    { // TVKScreen lets the Mac sleep only when this driver can restore the screen: wake on and the video BIOS read.
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; wakeArg=1; regs[0x1540/4]=0xf7030003;
        const uint32_t places[]={0u,9u};
        for (const uint32_t where : places) {
            regs[0x619f04/4]=where; regs[0x700000/4]=where ? 0xaa55 : 0;
            s=new TVKGPU;
            CHECK(s->start(&pci) && s->wakeReady==(where!=0));
            s->stop(&pci); s->release();
        }
        wakeArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    { // A sleep while no client has the chip up: nothing is parked, but a cold wake still ends with the panel's
      // step done, the display word off Busy and cold cleared (it used to stay set and skip the next start's checks).
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; wakeArg=1; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !device->s.up);
        const unsigned word=(0x700000+(TVKRelight::Word&0xffff))/4;
        goSleep(s);
        CHECK(!s->parked && regs[word]==TVKRelight::Busy);
        regs[0x100e10/4]=regs[0x100e14/4]=0; regs[0x200/4]=0x40030000; regs[0x32f4/4]=0; regs[0x2604/4]=0x0f7b96f9;
        s->setPowerState(1,nullptr);
        CHECK(s->woke && !s->cold && regs[word]!=TVKRelight::Busy && !device->s.lost);
        CHECK(s->restoredSignals==2); // after the registers and after the panel: the accelerator sets its light again
        s->stop(&pci); s->release();
        wakeArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    { // The same sleep after a client had started the chip and left: once the panel is lit again the next start
      // passes the full display check and brings the chip up (review 2027-01-02).
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; wakeArg=1; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        const unsigned word=(0x700000+(TVKRelight::Word&0xffff))/4;
        auto start=[&]{
            if (s->newUserClient(task,nullptr,0,&c)) return false;
            a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
            a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
            a.scalarOutputCount=1; a.scalarOutput=out;
            const bool made=!call() && !out[0] && device->s.up;
            c->clientClose(); c->release();
            return made && !device->s.up;
        };
        CHECK(s->start(&pci) && start());
        goSleep(s);
        CHECK(!s->parked && regs[word]==TVKRelight::Busy);
        regs[0x100e10/4]=regs[0x100e14/4]=0; regs[0x200/4]=0x40030000; regs[0x32f4/4]=0; regs[0x2604/4]=0x0f7b96f9;
        s->setPowerState(1,nullptr);
        regs[0x1100/4]=0; // a real chip clears the fault bits the restore writes; the fake one keeps the word
        // The display words are left as a lit display has them: the fake chip's relight does not write them.
        CHECK(s->woke && !s->cold && regs[word]!=TVKRelight::Busy && !device->s.lost);
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        CHECK(start() && !device->s.lost);
        s->stop(&pci); s->release();
        wakeArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    { // A sleep that did not take the chip's power: the display word is set once, not again on every later request.
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; wakeArg=1; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci));
        const unsigned word=(0x700000+(TVKRelight::Word&0xffff))/4;
        goSleep(s);
        CHECK(regs[word]==TVKRelight::Busy);
        s->setPowerState(1,nullptr);
        CHECK(!s->woke && regs[word]!=TVKRelight::Busy);
        regs[word]=0x1234;
        s->resume(); // what every request does
        CHECK(regs[word]==0x1234);
        s->stop(&pci); s->release();
        wakeArg=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    for (int refused=0;refused<2;refused++) { // Power management that was begun is ended, also without a driver entry.
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; powerFails=refused; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci) && s->joined && s->powered==!refused);
        s->stop(&pci);
        CHECK(!s->joined);
        s->release();
        powerFails=0;
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    for (int moved=0;moved<2;moved++) { // A picture moved out to normal memory is not in the list of app buffers.
        static uint32_t before[0x400000];
        for (unsigned i=0;i<0x400000;++i) before[i]=regs[i];
        recoveryArg=1; regs[0x1540/4]=0xf7030003;
        s=new TVKGPU;
        CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
        a={}; a.structureInput=&create; a.structureInputSize=sizeof create;
        a.structureOutput=&bo; a.structureOutputSize=sizeof bo;
        a.scalarOutputCount=1; a.scalarOutput=out;
        CHECK(!c->externalMethod(0,&a,nullptr,nullptr,nullptr) && !out[0] && device->s.up);
        auto picture=TVKGPU::wire(static_cast<Apertures *>(s),4096);
        CHECK(picture);
        device->move[0].pages=1; device->move[0].sys=picture;
        goSleep(s);
        CHECK(s->parked);
        if (moved) picture->dma[0]^=0x1000; // macOS has it elsewhere than the chip's tables say
        sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
        CHECK(!s->sleeping && !!device->s.lost==!!moved);
        device->move[0].pages=0; device->move[0].sys=nullptr;
        CHECK(!unwire(picture));
        CHECK(!c->clientClose()); c->release();
        s->stop(&pci); s->release();
        arenaOwner=nullptr; // a lost device keeps the arena to itself, as on the real machine; the cases below need it
        for (unsigned i=0;i<0x400000;++i) regs[i]=before[i];
    }
    { // Nothing is written back unless it was saved going down, and only a cold chip counts as cold.
        static struct Chip { // a register file; reading `bad` raises the bus fault, as a dead address does
            uint32_t at[1024]={}, v[1024]={}, bad=0, writes=0, faults=0; unsigned n=0; bool fetched=false;
            uint32_t &reg(uint32_t a){ for(unsigned i=0;i<n;++i) if(at[i]==a) return v[i]; at[n]=a; v[n]=0; return v[n++]; }
            uint32_t rd(uint32_t a){ if(a==0x32ec && fetched) return 0x1000; if(a&&a==bad){reg(0x1100)|=8; reg(0x9084)=a; return 0xbad;} return reg(a); }
            void wr(uint32_t a,uint32_t x){ if(a==0x32ec) fetched=true; if(a==0x1100) reg(a)&=~x; else { reg(a)=x; ++writes; } }
            void delay(unsigned){}
        } io;
        auto say=[](const char *what,uint32_t,uint32_t,uint32_t,uint32_t){ if(what[0]=='F') ++io.faults; };
        TVKWake w;
        CHECK(!w.cold(io));
        io.reg(0x200)=0xc0b13111; io.reg(0x100e10)=0xaf000; io.reg(0x61c080)=0xb98; io.reg(0x100c18)=0;
        io.reg(0xe820)=0x01010015; io.reg(0xe824)=0x12345; io.reg(0x4120)=0x001c3021; io.reg(0x4160)=0x3e063121;
        io.bad=0x004194; io.reg(0x610010)=1;
        w.save(io,say);
        CHECK(io.faults==1 && !(io.reg(0x1100)&8) && !w.cold(io) && !io.writes); // found, named, cleared
        io.bad=0;
        io.reg(0x100e10)=0; io.reg(0xe820)=0x01010008; io.reg(0xe824)=0; io.reg(0x4120)=0x001c0101;
        io.reg(0x4160)=0x00040101; io.reg(0x4194)=0x77;
        CHECK(w.cold(io));
        io.reg(0x140)=1; io.reg(0x2140)=0xbfffffff; // a cold chip's masks can hold anything
        io.reg(0x610010)=0;
        io.reg(0x61c084)=0x40000412; // the firmware lights the panel fully
        w.restore(io,say);
        CHECK(io.reg(0x61c084)==1u<<31); // it was dark going down: 0 has to be applied too (a dark wake lit it, 2027-01-01)
        CHECK(io.reg(0x610010)==1); // the display's memory exactly as it was, without nouveau's 8
        CHECK(!io.reg(0x140) && !io.reg(0x2140) && !io.fetched);
        CHECK(io.reg(0x200)==0xc0912111); // what gpu_preflight asks for
        CHECK(io.reg(0x100e10)==0xaf000 && io.reg(0xe820)==0x01010015 && io.reg(0xe824)==0x12345);
        CHECK(io.reg(0x4120)==0x001c3021 && io.reg(0x4160)==0x3e063121);
        CHECK(io.reg(0x4194)==0x77); // could not be read going down, so never written
        // Asleep with the video engines still on (2027-01-01 13:16, 1.3.56): written back like that, the chip was refused.
        io.reg(0x200)=0xc5f3b113; io.reg(0x100e10)=0xaf000; w.save(io,say);
        io.reg(0x200)=0xc0110111; io.reg(0x100e10)=0; w.restore(io,say);
        CHECK(io.reg(0x200)==0xc0912111);
        { // The picture: the saved methods are sent again, the supervisor answered, the panel script run.
            static uint8_t rom[512];
            static struct Engine { // Chip plus a display engine that walks the three supervisor stages
                uint32_t at[1024]={}, v[1024]={}, sent[128]={}, words=0, stage=0, pll=0; unsigned n=0, fed=0, tries=0; bool stuck=false, unheard=false; uint32_t takes=0;
                uint32_t &reg(uint32_t a){ for(unsigned i=0;i<n;++i) if(at[i]==a) return v[i]; at[n]=a; v[n]=0; return v[n++]; }
                uint32_t rd(uint32_t a){ if(a>=0x700000 && a<0x710000 && rd(0x1700)==0x291) a+=0x210000; for(unsigned i=0;i<n;++i) if(at[i]==a) return v[i]; return 0; } // reads add nothing
                bool finds(){ // is "core" where the engine looks, and an object it takes?
                    ++tries; const uint32_t t=(rd(0x610010)&~0xffu)==0x29100 ? 0x910000 : 0;
                    if(!t || rd(t+0x858)!=0x636f7265 || rd(t+0x85c)!=0x00400000 || rd(t+0x1004)!=0x0fffffff || rd(t+0x1014)!=0x10000) return false;
                    return !takes || rd(t+0x1000)==takes; }
                void arm(){ reg(0x610a3c)=unheard ? 0 : 0x636f7265; }
                void refuse(){ reg(0x610020)=0x10000; reg(0x610080)=0x000b5080; }
                void wr(uint32_t a,uint32_t x){
                    if(a==0x700000 && rd(0x1700)==0x291) a=0x910000; else if(a>0x700000 && a<0x710000 && rd(0x1700)==0x291) a+=0x210000;
                    if(a==0x610300 && x>>31) { reg(a)=x; if(stuck) return; reg(a)=x&0x7fffffff; // the command port
                        if(words+2>128) return; sent[words++]=1u<<18|(x&0x1ffc); sent[words++]=reg(0x610304);
                        if((x&0x1ffc)==0x80) { if(!finds()) { refuse(); words=0; return; } arm(); reg(0x610024)=0x10; reg(0x610030)=0x280; } return; }
                    if(a==0x640000) { reg(a)=x; reg(0x640004)=x; if(x) { words=x/4; ++fed;
                        for(uint32_t i=0;i<words;++i) sent[i]=reg(0x700000+4*i); if(!finds()) { refuse(); words=0; return; } arm(); reg(0x610024)=0x10; reg(0x610030)=0x280; } return; }
                    if(a==0x610020) { reg(a)&=~x; return; } // write 1 to clear
                    if(a==0x610024) { reg(a)&=~x; stage=x; return; }
                    if(a==0x610030) { if(stage==0x10) reg(0x610024)=0x20; if(stage==0x20) reg(0x610024)=0x40; return; }
                    if(a==0x614100) ++pll;
                    reg(a)=x; }
                void delay(unsigned){}
                uint8_t rd8(uint32_t){return 0;} void wr8(uint32_t,uint8_t){}
            } e;
            const auto put=[](unsigned a,uint32_t v,unsigned bytes){for(unsigned i=0;i<bytes;++i) rom[a+i]=uint8_t(v>>(8*i));};
            put(0x10,0x4942b8ff,4); put(0x14,0x0054,2); put(0x19,6,1); put(0x1a,1,1); // BIT header at 0x10
            put(0x1c,'U',1); put(0x1d,1,1); put(0x20,0x30,2); put(0x30,0x40,2);
            put(0x40,0x21,1); put(0x41,5,1); put(0x42,2,1); put(0x43,1,1); put(0x44,12,1); put(0x45,0x60,2);
            put(0x60,3,2); put(0x62,0x1c1,4); put(0x65,1,1); put(0x6e,0x80,2); // output, one setting, clocks at 0x80
            put(0x80,7000,2); put(0x82,0xa0,2); put(0x70,0x88,2); put(0x88,7000,2); put(0x8a,0xd0,2); // the second script
            put(0xd0,0x6e,1); put(0xd1,0x4000e104,4); put(0xd5,~0u,4); put(0xd9,0x20,4); put(0xdd,0x71,1);
            put(0xa0,0x5b,1); put(0xa1,0xc0,2); // call, then write two output registers and mask one
            put(0xa3,0x58,1); put(0xa4,0x4061c118,4); put(0xa8,2,1); put(0xa9,0x15151515,4); put(0xad,0x15,4);
            put(0xb1,0x71,1);
            put(0xc0,0x6e,1); put(0xc1,0x4000e100,4); put(0xc5,0xfff7ffff,4); put(0xc9,0x00080000,4); put(0xcd,0x71,1);
            const auto say=[](const char *,uint32_t,uint32_t,uint32_t,uint32_t){};
            static TVKRelight light; static TVKWake w; static uint32_t table[TVKRelight::Table]; light.table=table;
            e.reg(0x610798)=0x00000301; e.reg(0x610a28)=0xc0000000; e.reg(0x610c60)=0x636f7265; e.reg(0x610b74)=0xa8a01aac; // the panel output's setting, and noise beside it
            e.reg(0x610ad4)=71000; e.reg(0x610b1c)=0x03200500; e.reg(0x614104)=0x000d0125; e.reg(0x61c040)=0x8b0000;
            e.reg(0x001700)=0xff0; e.reg(0x700000)=0x1234; e.reg(0x00e100)=0;
            e.reg(0x702000)=0x636f7265; e.reg(0x00e104)=0; // the display's own table
            w.save(e,say); light.save(e,say);
            e.reg(0x702000)=0xdead; e.reg(0x702004)=5; e.reg(0x614104)=7; e.reg(0x61c040)=0;
            CHECK(!TVKRelight::panelScript({rom,sizeof rom},60000) && !light.light(e,nullptr,0,w,say) && !e.words);
            CHECK(light.light(e,rom,sizeof rom,w,say));
            CHECK(e.reg(0x61c040)==0x8b0000 && e.reg(0x61c118)==0x15151515 && e.reg(0x61c11c)==0x15);
            CHECK(e.reg(0x00e100)==0x00080000 && e.reg(0x614104)==0x000d0125 && e.pll==1);
            bool size=false; for(uint32_t i=0;i+1<e.words;i+=2) size|=e.sent[i]==(1u<<18|0x868) && e.sent[i+1]==0x03200500;
            CHECK(size && e.sent[e.words-2]==(1u<<18|0x80) && e.fed==1); // through the list, which works on a cold chip
            const auto output=[&]{ for(uint32_t i=0;i+1<e.words;i+=2) if(e.sent[i]==(1u<<18|0x600)) return e.sent[i+1]; return ~0u; };
            CHECK(output()==0x00000301 && e.reg(0x702000)==0x636f7265 && !e.reg(0x702004) && e.reg(0x00e104)==0x20);
            const auto sent=[&](uint32_t m){ uint32_t v=~0u; for(uint32_t i=0;i+1<e.words;i+=2) if(e.sent[i]==(1u<<18|m)) v=e.sent[i+1]; return v; };
            CHECK(sent(0x840)==0xc0000000 && sent(0x85c)==0x636f7265); // a colour table always comes with its memory
            { // the same again on request, without another sleep
                TVKReplay r;
                CHECK(!TVKReplay::read(1ull<<44,r) && !TVKReplay::read(3ull<<40,r) && TVKReplay::read(0xffffffffu,r));
                CHECK(r.inst==~0u && !r.variant && !r.route && !r.reset && !r.script);
                CHECK(TVKReplay::read(0x29109u|5ull<<32|2ull<<40|3ull<<42,r) && r.inst==0x29109 && r.variant==5 && r.route==2 && r.reset && r.script);
                CHECK(!TVKReplay::read(6ull<<32,r));
                static unsigned tables; tables=0;
                static unsigned resets, sends; resets=sends=0;
                const auto count=[](const char *what,uint32_t,uint32_t,uint32_t,uint32_t){
                    resets+=what[0]=='d'&&what[8]=='e'&&what[15]=='r'; sends+=what[0]=='s'&&what[1]=='e'&&what[2]=='n'&&what[3]=='d';
                    tables+=what[0]=='o'&&what[4]=='t'; };
                TVKReplay plain; plain.route=1;
                e.words=0; e.fed=0; e.reg(0x614104)=7;
                CHECK(plain.run(e,rom,sizeof rom,w,light,count) && !e.fed && output()==0x00000301 && !resets && sends*2==e.words);
                CHECK(e.reg(0x614104)==0x000d0125); // the display registers are put back for every try
                TVKReplay buffer; buffer.route=2; buffer.inst=0x29101; buffer.reset=true; buffer.variant=3;
                e.words=0;
                CHECK(buffer.run(e,rom,sizeof rom,w,light,count) && e.fed==1 && resets==1);
                CHECK(e.reg(0x610010)==0x29101 && e.rd(0x911000)==0x1c09003d); // as chosen, and only the third kind
                CHECK(!light.route && !light.variant && !light.every && light.inst==~0u); // a wake is as before
                e.takes=1; e.tries=0; e.words=0; // refused: this route stops there, and the port is not tried
                CHECK(!buffer.run(e,rom,sizeof rom,w,light,count) && e.tries==1); e.takes=0;
                TVKReplay port; port.route=1; e.stuck=true; e.words=0; e.fed=0;
                tables=0; CHECK(!port.run(e,rom,sizeof rom,w,light,count) && !e.fed && tables==TVKRelight::Kinds);
                port.variant=2; tables=0; CHECK(!port.run(e,rom,sizeof rom,w,light,count) && tables==1);
                e.stuck=false;
            }
            e.stuck=true; e.words=0; e.fed=0; e.reg(0x700000)=0x1234; light.save(e,say); // a dead port: the buffer is the way in
            CHECK(light.light(e,rom,sizeof rom,w,say) && e.fed==1 && output()==0x00000301);
            CHECK(e.rd(0x610010)==0x29109 && e.rd(0x911000)==TVKRelight::kind(0)); // nouveau's own kind first
            // An engine that only takes plain memory: every kind is tried, port and buffer, and the last one is it.
            e.stuck=false; e.words=0; e.tries=0; e.fed=0; e.takes=TVKRelight::kind(4); e.reg(0x700000)=0x1234; light.save(e,say);
            CHECK(light.light(e,rom,sizeof rom,w,say) && e.rd(0x911000)==0x0009003d && e.tries==9 && e.fed==5);
            e.words=0; e.takes=1; light.save(e,say); // none will do: said so, and nothing is left on
            CHECK(!light.light(e,rom,sizeof rom,w,say) && !(e.rd(0x610200)&3));
            CHECK(e.rd(0x001700)==0xff0);
            // No complaint, but the picture's memory is not in use: not taken for a success.
            e.words=0; e.takes=0; e.unheard=true; light.save(e,say); e.reg(0x610a3c)=0;
            CHECK(!light.light(e,rom,sizeof rom,w,say));
            { // start-up scripts: conditions, repeats, the display reset, and a stop at what is not known
                static uint8_t image[512];
                static struct Board {
                    uint32_t at[64]={}, v[64]={}; unsigned n=0, offs=0; uint8_t port=0;
                    uint32_t &reg(uint32_t a){ for(unsigned i=0;i<n;++i) if(at[i]==a) return v[i]; at[n]=a; v[n]=0; return v[n++]; }
                    uint32_t rd(uint32_t a){ return reg(a); }
                    void wr(uint32_t a,uint32_t x){ if(a==0x200 && !(x&0x40000000)) ++offs; reg(a)=x; }
                    uint8_t rd8(uint32_t){ return 0; } void wr8(uint32_t a,uint8_t x){ if(a==0x6013c3) port=x; }
                    void delay(unsigned){}
                } b;
                const auto set=[](unsigned a,uint32_t v,unsigned bytes){for(unsigned i=0;i<bytes;++i) image[a+i]=uint8_t(v>>(8*i));};
                set(0x10,0x4942b8ff,4); set(0x14,0x0054,2); set(0x19,6,1); set(0x1a,1,1);
                set(0x1c,'I',1); set(0x1d,1,1); set(0x1e,16,2); set(0x20,0x30,2);
                set(0x30,0x50,2); set(0x36,0x60,2);                  // script table, condition table
                set(0x50,0x80,2); set(0x52,0xc0,2);                  // two scripts
                set(0x60,0x00001000,4); set(0x64,1,4); set(0x68,1,4); // condition 0: register 0x1000 bit 0
                unsigned a=0x80;
                set(a,0x75,1); set(a+1,0,1); a+=2;                   // fails: register is 0
                set(a,0x7a,1); set(a+1,0x2000,4); set(a+5,7,4); a+=9; // so not written
                set(a,0x72,1); a+=1;
                set(a,0x33,1); set(a+1,2,1); a+=2; set(a,0x6e,1); set(a+1,0x80002004,4); set(a+5,~0u,4);
                set(a+9,1,4); a+=13; set(a,0x36,1); a+=1;
                set(a,0x69,1); set(a+1,0x3c3,2); set(a+3,0,1); set(a+4,1,1); a+=5;
                set(a,0x71,1);
                set(0xc0,0xee,1);                                    // not an instruction
                b.reg(0x200)=0x40000000;
                CHECK(!TVKRelight::post(b,image,sizeof image,say));
                CHECK(!b.reg(0x2000) && b.reg(0x2004)==1 && b.offs==1 && b.reg(0x200)==0x40000000);
                CHECK(b.port==1 && b.reg(0x614100)==0x10000018);
            }
            // The accelerator goes on with this list: the channel is left on, reading it (its Feed.h asks for exactly this).
            e.stuck=false; e.unheard=false; e.takes=0; e.words=0; e.fed=0; light.save(e,say);
            CHECK(light.light(e,rom,sizeof rom,w,say) && e.fed==1 && (e.rd(0x610200)&0x10) && e.reg(0x610204)==(0x2920000u>>8|1));
            CHECK(e.reg(0x001700)==0xff0 && e.rd(0x640000)==4*e.words);
            CHECK(TVKRelight::inUse(e)==TVKRelight::Ready);
            TVKRelight::tell(e,TVKRelight::Busy); CHECK(e.reg(0x701000)==TVKRelight::Busy && e.reg(0x001700)==0xff0);
            light.stop(e); CHECK(TVKRelight::inUse(e)==TVKRelight::Free); // a stopped list is not offered
        }
        static struct Rom { uint32_t where=0x00bf0009, window=7; uint32_t rd(uint32_t a){
                return a==0x619f04?where:a==0x001700?window:a==0x700000?0x1234aa55:a; }
            void wr(uint32_t a,uint32_t v){if(a==0x001700)window=v;} } rom;
        static uint32_t image[TVKWake::Bios/4];
        CHECK(TVKWake::bios(rom,image)==TVKWake::Bios && image[1]==0x700004 && rom.window==7);
        rom.where=0x00bf0000; CHECK(!TVKWake::bios(rom,image)); // not enabled: nothing is touched
    }
    // Last case deliberately pins the fake arena after a changed PTE.
    recoveryArg=1;
    s=new TVKGPU;
    CHECK(s->start(&pci) && !s->newUserClient(task,nullptr,0,&c));
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    a.structureOutput=&bo; a.structureOutputSize=sizeof(bo);
    a.scalarOutputCount=1; a.scalarOutput=out;
    CHECK(!call() && !out[0]);
    sleepAction(s,nullptr,kIOMessageSystemWillSleep,s,nullptr,0);
    CHECK(device->s.up && !s->parked && !call() && !out[0]); // the desktop goes on drawing until the power goes
    a={}; a.structureInput=&create; a.structureInputSize=sizeof(create);
    goSleep(s);
    CHECK(!device->s.up);
    const int before=resumed;
    arenaWords[(GPU_PT-GPU_BASE)/4]^=1;
    sleepAction(s,nullptr,kIOMessageSystemHasPoweredOn,s,nullptr,0);
    CHECK(device->s.lost && !device->s.up && resumed==before);
    return 0;
}

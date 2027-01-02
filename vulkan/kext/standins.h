// Host-only IOKit substitutes. Exercise actual client, dispatch and mapping
// lifetimes without importing kernel headers or making any system calls.
#include <stdint.h>
#include <stddef.h>
using UInt32=uint32_t;
using UInt64=uint64_t;
using IOByteCount=uint64_t;
using SInt32=int32_t;
using IOReturn=int;
using task_t=void*;
using vm_size_t=size_t;
#define OSDeclareDefaultStructors(T) public: T() = default;
#define OSDefineMetaClassAndStructors(T,B)
#define OSDynamicCast(T,p) static_cast<T*>(p)
#define IOLog(...)
#define bzero(p,n) memset(p,0,n)
#define bcopy(p,q,n) memcpy(q,p,n)
extern "C" void *memset(void *p,int c,size_t n){
    while(n--) ((volatile uint8_t*)p)[n]=c;
    return p;
}
extern "C" void *memcpy(void *p,const void *q,size_t n){
    while(n--) ((volatile uint8_t*)p)[n]=((const uint8_t*)q)[n];
    return p;
}
enum {
    kIOReturnSuccess, kIOReturnBusy, kIOReturnUnsupported, kIOReturnError, kIOReturnNotPrivileged, kIOReturnNoMemory, kIOReturnNoResources,
    kIOReturnBadArgument, kIOReturnNotOpen,kIOReturnNotReady,kIOReturnIOError,kIOClientPrivilegeAdministrator,kIOClientPrivilegeLocalUser,
    kIOPCIConfigVendorID,kIOPCIConfigBaseAddress0,kIOPCIConfigBaseAddress1,kIOPCIConfigBaseAddress3,kIOPCIConfigCommand,gIOServicePlane,
    kIOMessageSystemHasPoweredOn,kIOMessageSystemWillNotSleep,
    kIOMessageDeviceWillPowerOff,kIOMessageDeviceHasPoweredOn,
    gIOFirstMatchNotification,gIOGeneralInterest,
    kIOMessageSystemWillSleep,kIOMessageSystemWillRestart,kIOMessageSystemWillPowerOff,
    THREAD_ABORTSAFE,THREAD_AWAKENED,THREAD_UNINT,THREAD_INTERRUPTED,kIODirectionOut,kIODirectionInOut,
    kIOMapUnique=1,kIOMapInhibitCache=2,kIOMapAnywhere=4,kIOMapReadOnly=8,kIOMemoryKernelUserShared=32,kIOMapWriteCombineCache=64
};
static int recoveryArg,showArg,fullArg,thermalWrites,wakeArg;
static int tvkbootArg,scriptArg;
static int shareArg, holdArg;
static const char *processName="firefox";
static void proc_selfname(char *out,unsigned n){
    unsigned i=0;
    while(i+1<n && processName[i]){out[i]=processName[i];++i;}
    out[i]=0;
}
static int busyFor;
static int proc_selfpid(){return 321;}
static int directArg,consoleArg,consoleOK,directFlags,desktopArg;
static int mbArg,mutateTail,wideReads,wideWrites;
static int combined,failCombined,mixedTypes; // write-combining maps: made, refused on request, asked for wrongly
static int scatterArg=-1;
static int sysArg,importArg,pciCommand=6;
static int boot,off,denyOpen,uid,unmaps,failMapping,opens,tasks,allocated;
static task_t kernel_task=&boot,task=&uid;
static unsigned pos;
alignas(16) static char pool[200000000] /* bump-only fixture includes extra devices and larger page arrays; round 9: the move window slot table grows struct gpu by ~152 KiB per device (128 KiB of window slot records, ~24 KiB of per-object move fields) */;
static uint64_t snapshot[184u<<17];
static bool failSnapshot;
static int failSnapshots; // only the next so many
static void *IOMalloc(size_t n){
    if(n >= (32u<<20)) {
        if(failSnapshot || n>sizeof(snapshot)) return nullptr;
        if(failSnapshots) { --failSnapshots; return nullptr; }
        ++allocated;
        return snapshot;
    }
    pos+=(n+15)&~15ull;
    if(pos>=sizeof(pool)) __builtin_trap();
    ++allocated;
    return pool+pos-((n+15)&~15ull);
}
static void IOFree(void*,size_t){--allocated;}
void *operator new(size_t n){return IOMalloc(n);}
void operator delete(void *p) noexcept {IOFree(p,0);}
// "tvkdirect" and "tvkdesktop" share k[3]=='d'; k[4] separates them.
static int videoArg, idleArg, playerArg, sideArg, powerFails;
static bool PE_parse_boot_argn(const char *k,int *v,unsigned){
    if(k[3]=='i' && k[4]=='d') { *v=idleArg; return idleArg!=0; }
    if(k[3]=='p' && k[4]=='l') { *v=playerArg; return playerArg!=0; }
    if(k[3]=='s' && k[4]=='i') { *v=sideArg; return sideArg!=0; }
    if(k[3]=='v') { *v=videoArg; return videoArg!=0; }
    if(k[3]=='s' && k[4]=='h') { *v=shareArg; return true; }
    if(k[3]=='w') { *v=wakeArg; return wakeArg!=0; }
    if(k[3]=='h') { *v=holdArg; return holdArg!=0; }
    if(k[3]=='f' && k[4]=='u') { *v=fullArg; return fullArg!=0; }
    if(k[3]=='f') { *v=showArg; return true; }
    if(k[3]=='b') { *v=tvkbootArg; return true; }
    if(k[3]=='s' && k[4]=='c' && k[5]=='r') { *v=scriptArg; return true; }
    if(k[3]=='s' && k[4]=='c') {
        if(scatterArg<0) return false;
        *v=scatterArg;
        return true;
    }
    *v=k[3]=='r'?recoveryArg:k[3]=='g'?boot:k[3]=='o'?off:k[3]=='m'?mbArg:k[3]=='d'&&k[4]=='i'?directArg:
       k[3]=='d'&&k[4]=='e'?desktopArg:k[3]=='c'?consoleArg:
       k[3]=='s'&&k[4]=='y'?sysArg:k[3]=='i'&&k[4]=='m'?importArg:0;
    return true;
}
static task_t current_task(){return task;}
static void task_reference(task_t){tasks++;}
static void task_deallocate(task_t){tasks--;}
static int kauth_cred_get(){return uid;}
static int kauth_cred_getuid(int v){return v;}
// A deterministic, nonzero clock step detects missing duration accounting.
static uint64_t clockExtra; // a test may let seconds pass
static uint64_t mach_absolute_time(){static uint64_t t; return (t+=73)+clockExtra;}
static void absolutetime_to_nanoseconds(uint64_t v,uint64_t *p){*p=v;}
static void nanoseconds_to_absolutetime(uint64_t v,uint64_t *p){*p=v;}
alignas(8) static uint32_t regs[0x400000],frontWords[0x650000/4],arenaWords[184u<<18];
static bool stillPicture; // as at the first start of WindowServer: nothing on the screen changes
static unsigned colourPending; // sleeps until the panel has taken the new colour setting
static void IOSleep(int){
    if(colourPending && !--colourPending) regs[0x610a24/4]=regs[0x610a28/4];
    if(!stillPicture) frontWords[0x10000/4]++;
    if(mutateTail) ++arenaWords[mutateTail-1];
}
static void IODelay(int){}
#define NSEC_PER_USEC 1000u
enum { THREAD_WAITING=-1 };
#define THREAD_CONTINUE_NULL nullptr
static int assert_wait_timeout(void *,int,unsigned,unsigned) { return THREAD_WAITING; }
static int thread_block(void *) { return 1; }
struct IOLock {bool held=false;};
static IOLock *IOLockAlloc(){return new IOLock;}
static void IOLockFree(IOLock*l){delete l;}
static void IOLockLock(IOLock*l){if(l->held)__builtin_trap();l->held=true;}
static void IOLockUnlock(IOLock*l){if(!l->held)__builtin_trap();l->held=false;}
static int sleeps;
static int (*sleepHook)(int);
static int IOLockSleepDeadline(IOLock*,void*,uint64_t,int how){++sleeps;return sleepHook?sleepHook(how):0;}
static void IOLockWakeup(IOLock*,void*,bool){}
struct OSObject {
    int refs=1;
    virtual ~OSObject()=default;
    virtual void free(){}
    void retain(){++refs;}
    void release(){if(!--refs){free();delete this;}}
    bool mapper=false;
    bool metaCast(const char*name){const char *key="IOMapper";
        while(*key && *name==*key){++name;++key;}
        return mapper && !*key && !*name;}
    OSObject *getNextObject(){return nullptr;}
    bool isValid(){return true;}
};
enum { kIORegistryIterateRecursively=1 };
static int registryCase;
static unsigned registryBusy; // so many walks end with a changed registry
struct IORegistryIterator:OSObject {
    bool first=true;
    OSObject entry;
    static IORegistryIterator *iterateOver(int plane,int options){
        if(plane!=gIOServicePlane||options!=1)__builtin_trap();
        return registryCase==3?nullptr:new IORegistryIterator;
    }
    OSObject *getNextObject(){
        if(!first)return nullptr;
        first=false;
        entry.mapper=registryCase==1;
        return &entry;
    }
    bool isValid(){if(registryBusy){--registryBusy;return false;}return registryCase!=2;}
};
struct IOMemoryMap:OSObject {
    void *p;
    size_t n;
    IOMemoryMap(void *v,size_t bytes):p(v),n(bytes){}
    uintptr_t getAddress(){return (uintptr_t)p;}
    uintptr_t getVirtualAddress(){return getAddress();}
    size_t getLength(){return n;}
    void unmap(){++unmaps;}
};
// The card's window onto the console, rows of 8192 bytes, at BAR1 + 0x10000 in these tests.
enum : uint32_t { windowBar=0xd0000000 };
static uint32_t windowWords[8192*800/4];
struct IODeviceMemory:OSObject {
    void *p=regs;
    size_t n=sizeof(regs);
    uint64_t address=0;
    uint64_t getPhysicalAddress(){return address;}
    size_t getLength(){return n;}
    IOMemoryMap *map(int flags){
        // One memory type a map, and only writable arena maps may combine: never registers or the screen.
        if(!(flags & kIOMapWriteCombineCache)==!(flags & kIOMapInhibitCache)) ++mixedTypes;
        if(flags & kIOMapWriteCombineCache){
            if(p!=arenaWords || (flags & kIOMapReadOnly)) ++mixedTypes;
            if(failCombined) return nullptr;
            ++combined;
        }
        if(p==arenaWords && n>=0x2000000){
            if(flags & kIOMapReadOnly) ++wideReads;
            else ++wideWrites;
        }
        return new IOMemoryMap(p,n);
    }
    IOMemoryMap *createMappingInTask(task_t t,int,int flags){
        directFlags=flags;
        return failMapping||t!=task?nullptr:new IOMemoryMap(p,n);
    }
    static IODeviceMemory *withRange(uint32_t a,size_t n){
        auto r=new IODeviceMemory;
        r->p=a==windowBar+0x10000?windowWords:a==0xaf010000?frontWords+0x4000:a==0xaf000000?frontWords:arenaWords+(a-0xb3000000)/4;
        r->n=n;
        return r;
    }
};
// Scatter at 8 KiB intervals above 4 GiB. Corrupt only a specified page
// so a successful boot probe or first page cannot hide later failures.
enum {kIOMemoryMapperNone=128};
static int dmaMode,dmaLive,dmaChecks,bufferFlags;
static size_t dmaBadOffset;
static void (*beforeDetach)();
static bool detachFails;
static uint64_t nextAddress=0x105000000ull;
// Wiring is counted so a test can see that nothing is released, or left wired, by
// mistake. A user range is numbers only: the kext must never touch its bytes.
static uint64_t userBase=0x700000000000ull,userSize=64ull<<20,userPhys=0x140000000ull;
static int userReadOnly,pinned,userWrapped;
static void (*beforeComplete)();
static uint32_t displayHost[8192*800/4];
struct IOMemoryDescriptor:OSObject {
    size_t size=0;
    uint64_t base=0;
    bool attached=false,prepared=false,mapped=true,writable=true;
    static IOMemoryDescriptor *withAddressRange(uint64_t a,uint64_t n,unsigned options,task_t t);
    virtual int prepare(int direction) {
        if(direction!=kIODirectionInOut||prepared)__builtin_trap();
        if(!mapped||!writable)return kIOReturnNoResources;
        prepared=true; ++pinned;
        return 0;
    }
    virtual int complete(int direction) {
        if(direction!=kIODirectionInOut||!prepared||attached)__builtin_trap();
        if(beforeComplete)beforeComplete();
        prepared=false; --pinned;
        return 0;
    }
    void free() override {if(attached||prepared)__builtin_trap();}
    size_t getLength(){return size;}
    uint64_t address(size_t offset) {
        if(offset==dmaBadOffset)switch(dmaMode){
            case 2:return 0;
            case 3:return 0x10000000000ull;
            case 4:return 0x123004;
            case 5:return 0xaf000000;
            case 6:return 0xbefff000;
            case 7:return 0xfffffff000ull;
            case 13:return 0xc0000000;
            case 14:return 0x9f000;
            case 15:return 0xa0000;
            case 16:return 0xbf000000;
        }
        return base+offset*2;
    }
    uint64_t getPhysicalSegment(IOByteCount off,IOByteCount *length,unsigned flags){
        if(off>=size||off%4096||flags!=kIOMemoryMapperNone||(!prepared&&!attached))__builtin_trap();
        *length=off==dmaBadOffset && dmaMode==8 ? 2048:4096;
        return address(off);
    }
    virtual IOMemoryMap *createMappingInTask(task_t t,int,int){
        if (t!=kernel_task || !prepared || size>sizeof(displayHost)) __builtin_trap();
        return new IOMemoryMap(displayHost,size);
    }
};
IOMemoryDescriptor *IOMemoryDescriptor::withAddressRange(uint64_t a,uint64_t n,unsigned options,task_t t) {
    if(options!=kIODirectionInOut||t!=task||!n||n%4096||a%4096)__builtin_trap();
    auto d=new IOMemoryDescriptor;
    d->size=n;
    d->mapped=a>=userBase&&n<=userSize&&a-userBase<=userSize-n;
    d->writable=!userReadOnly;
    d->base=userPhys+(a-userBase)*2;
    ++userWrapped;
    return d;
}
struct IOBufferMemoryDescriptor:IOMemoryDescriptor {
    void *page;
    static IOBufferMemoryDescriptor *inTaskWithOptions(task_t t,int,size_t n,int align){
        if(t!=kernel_task || !n || n>1048576 || n%4096 || align!=4096)return nullptr;
        auto b=new IOBufferMemoryDescriptor;
        b->size=n;
        b->base=nextAddress;
        nextAddress+=2*n;
        b->page=IOMalloc(n);
        memset(b->page,0x5a,n);
        return b;
    }
    void free() override {
        if(attached)__builtin_trap();
        IOFree(page,size);
    }
    void *getBytesNoCopy(){return page;}
    IOMemoryMap *createMappingInTask(task_t t,int,int flags) override {
        bufferFlags=flags;
        return failMapping||t!=task?nullptr:new IOMemoryMap(page,size);
    }
};
struct IODMACommand:OSObject {
    enum {OutputHost64=4,kMapped=8};
    struct Segment64 {UInt64 fIOVMAddr,fLength;};
    IOMemoryDescriptor *buffer=nullptr;
    static IODMACommand *withSpecification(int format,unsigned bits,UInt64 limit,int flags) {
        if(format!=OutputHost64||bits!=64||limit!=4096||flags!=kMapped)__builtin_trap();
        return new IODMACommand;
    }
    IOReturn setMemoryDescriptor(IOMemoryDescriptor *b) {
        if(buffer||b->attached)__builtin_trap();
        buffer=b;
        b->attached=true;
        b->retain();
        ++dmaLive;
        return 0;
    }
    IOReturn gen64IOVMSegments(UInt64 *offset,Segment64 *segment,UInt32 *count) {
        auto off=*offset;
        if(!buffer||*count!=1||off>=buffer->size||off%4096)__builtin_trap();
        ++dmaChecks;
        int mode=off==dmaBadOffset?dmaMode:0;
        if(mode==9)return kIOReturnNoResources;
        segment->fIOVMAddr=buffer->address(off)+(mode==1?4096:0);
        segment->fLength=mode==10?4095:4096;
        if(mode!=11)*offset+=segment->fLength;
        if(mode==12)*count=0;
        return 0;
    }
    IOReturn clearMemoryDescriptor() {
        if(!buffer)__builtin_trap();
        if(beforeDetach)beforeDetach();
        if(detachFails)return kIOReturnNoResources;
        buffer->attached=false;
        buffer->release();
        buffer=nullptr;
        --dmaLive;
        return 0;
    }
    void free() override {if(buffer)__builtin_trap();}
};
struct IOUserClient;
struct IONotifier:OSObject {void remove(){release();}};
struct IOService;
static auto panelAction=(IOReturn(*)(void*,void*,UInt32,IOService*,void*,vm_size_t))nullptr;
struct OSSymbol {
    const char *key;
    bool isEqualTo(const char *p) const {
        auto s=key;
        while(*s && *s==*p) { ++s; ++p; }
        return *s==*p;
    }
};
struct OSData:OSObject {
    unsigned char byte=0;
    const void *getBytesNoCopy(){return &byte;}
    unsigned getLength(){return 1;}
};
struct OSNumber:OSObject {
    unsigned value=0;
    unsigned unsigned32BitValue(){return value;}
    unsigned long long wide=0;
    unsigned long long unsigned64BitValue(){return wide;}
};
struct OSDictionary:OSObject {
    OSNumber *number=nullptr; // the only key asked for
    OSObject *getObject(const char*){return number;}
};
// NVRAM and the registry root, as far as TVKGPU asks, which is only the answer in the root. -1 means the property isn't there.
static int badStarts=-1,bootAnswer=-1,nvramReads;
static int gIODTPlane;
struct IORegistryEntry:OSObject {
    bool options=false;
    static IORegistryEntry *fromPath(const char*,int){++nvramReads;auto e=new IORegistryEntry;e->options=true;return e;}
    static IORegistryEntry *getRegistryRoot();
    OSObject *copyProperty(const char*){
        if(options){if(badStarts<0)return nullptr;auto d=new OSData;d->byte=badStarts;return d;}
        if(bootAnswer<0)return nullptr;
        auto n=new OSNumber;n->value=bootAnswer;return n;
    }
    bool setProperty(const char*,unsigned long long v,unsigned){if(options)__builtin_trap();bootAnswer=int(v);return true;}
};
// Made in place: a static object would need the C runtime.
alignas(16) static char rootPlace[sizeof(IORegistryEntry)];
struct Here {};
void *operator new(size_t,void *p,Here) noexcept {return p;}
inline IORegistryEntry *IORegistryEntry::getRegistryRoot(){return new(rootPlace,Here{}) IORegistryEntry;}
struct PE_Video {unsigned long v_baseAddr,v_rowBytes,v_width,v_height,v_depth;};
static PE_Video console;
struct IOPlatformExpert {IOReturn getConsoleInfo(PE_Video *v){*v=console;return kIOReturnSuccess;}};
static IOPlatformExpert platform;
enum{kIOPMPowerOn=2,kIOPMDeviceUsable=0x8000,kIOPMAckImplied=0};
#define iokit_vendor_specific_msg(n) (0xe3ff8000u+(n))
struct IOPMPowerState{unsigned long version,capabilityFlags,outputPowerCharacter,inputPowerRequirement,rest[8];};
struct IOService:OSObject {
    static IOPlatformExpert *getPlatform(){return &platform;}
    virtual IOReturn callPlatformFunction(const OSSymbol*,bool,void*,void*,void*,void*){return kIOReturnUnsupported;}
    static int serviceMatching(const char*){return 1;}
    int restoredSignals=0;
    IOReturn messageClients(UInt32 message,void* =nullptr,vm_size_t=0){if(message==iokit_vendor_specific_msg(1))++restoredSignals;return kIOReturnSuccess;}
    IONotifier *addMatchingNotification(int,int,bool(*found)(void*,void*,IOService*,IONotifier*),void *d,void *r){
        found(d,r,this,nullptr);
        return new IONotifier;
    }
    IONotifier *registerInterest(int,decltype(panelAction) cb,void*,void*){
        panelAction=cb;
        return new IONotifier;
    }
    bool inactive=false;
    virtual IOService *probe(IOService*,int*){return this;}
    virtual bool start(IOService*){return true;}
    virtual void stop(IOService*){}
    virtual int newUserClient(task_t,void*,UInt32,IOUserClient**){return -1;}
    void registerService(){}
    bool isInactive(){return inactive;}
    bool wakeReady=false; // the only yes/no mark a check reads
    bool setProperty(const char*name,bool v){if(name[3]=='W')wakeReady=v;return true;}
    bool setProperty(const char*,void *p,int n){if(n==4)__builtin_memcpy(&busyFor,p,4);return n==9||n==4;}
    void terminate(){inactive=true;}
    int joined=0;
    void PMinit(){} void PMstop(){joined=0;}
    void joinPMtree(IOService *child){child->joined=1;}
    IOReturn registerPowerDriver(IOService*,IOPMPowerState*,unsigned long){return powerFails;}
    void changePowerStateTo(unsigned long){}
    virtual IOReturn setPowerState(unsigned long,IOService*){return 0;}
    virtual IOReturn setProperties(OSObject*){return kIOReturnUnsupported;}
};
struct IOPCIDevice:IOService {
    IODeviceMemory bar;
    bool open(IOService*){if(denyOpen)return false;++opens;return true;}
    void close(IOService*){--opens;}
    IODeviceMemory bar1;
    IODeviceMemory *getDeviceMemoryWithRegister(int which){
        return which==kIOPCIConfigBaseAddress1?&bar1:which==kIOPCIConfigBaseAddress3?nullptr:&bar;
    }
    unsigned configRead32(int){return 0x08a010de;}
    unsigned configRead16(int){return pciCommand;}
    void configWrite16(int,unsigned v){pciCommand=v;}
    OSObject *getChildIterator(int){return new OSObject;}
    int getBusNumber(){return 1;}
    int getDeviceNumber(){return 0;}
    int getFunctionNumber(){return 0;}
};
struct Descriptor {
    void *p;
    size_t n;
    unsigned reads,done,shortRead;
    size_t getLength(){return n;}
    int prepare(int){return 0;}
    int complete(int){done++;return 0;}
    size_t readBytes(int,void *q,size_t len){reads++;memcpy(q,p,len);return len-shortRead;}
};
struct IOExternalMethodArguments {
    unsigned asyncWakePort,scalarInputCount,scalarOutputCount,structureInputSize,structureOutputSize;
    Descriptor *structureInputDescriptor,*structureOutputDescriptor;
    void *structureInput,*structureOutput;
    uint64_t *scalarInput,*scalarOutput;
};
struct IOExternalMethodDispatch {};
struct IOUserClient:IOService {
    static int clientHasPrivilege(task_t,int kind){
        return kind==kIOClientPrivilegeLocalUser && !consoleOK?kIOReturnNotPrivileged:0;
    }
    bool initWithTask(task_t,void*,UInt32){return true;}
    bool attach(IOService*){return true;}
    void detach(IOService*){}
    virtual int externalMethod(uint32_t,IOExternalMethodArguments*,IOExternalMethodDispatch*,OSObject*,void*){return -1;}
    virtual int clientClose(){return -1;}
    virtual int clientDied(){return -1;}
};

static auto sleepAction=(IOReturn(*)(void*,void*,UInt32,IOService*,void*,vm_size_t))nullptr;
static IONotifier *registerPrioritySleepWakeInterest(decltype(sleepAction) cb,void*,void*){
    sleepAction=cb;return new IONotifier;
}
struct IOTimerEventSource;
static IOTimerEventSource *thermalTimer, *newestTimer, *deviceTimer; // the device's own is made just before the thermal one
struct IOTimerEventSource:OSObject {
    OSObject *owner;
    void (*action)(OSObject*,IOTimerEventSource*);
    void fire(){action(owner,this);}
    static IOTimerEventSource *timerEventSource(OSObject *o,void(*fn)(OSObject*,IOTimerEventSource*)){
        auto t=new IOTimerEventSource;
        t->owner=o; t->action=fn;
        deviceTimer=newestTimer; newestTimer=t;
        return t;
    }
    void cancelTimeout(){}
    int setTimeoutUS(int us){if(us==1000000) thermalTimer=this; return 0;}
};
struct IOWorkLoop:OSObject {
    static IOWorkLoop *workLoop(){return new IOWorkLoop;}
    int addEventSource(OSObject*){return 0;}
    void removeEventSource(OSObject*){}
};
void operator delete(void *p,size_t n) noexcept {IOFree(p,n);}

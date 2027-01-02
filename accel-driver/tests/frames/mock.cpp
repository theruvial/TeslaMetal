#include "Pick.h"
#include "Pointer.h"
#include "TVKPresent.h"
#include "Strokes.h"
#include "Beam.h"
// Minimal XNU substitutes. The production frame functions and lock bodies are
// inserted by test.py. Failures and callback order are deterministic.
using uint8_t = unsigned char;
using uint32_t = unsigned;
using int32_t = int;
using uint64_t = unsigned long long;
using user_addr_t = uint64_t;
using task_t = int *;
using thread_call_t = void *;
using thread_call_param_t = void *;
using IOReturn = int;
using eLockType = unsigned;
using IOLock = int;
enum { kIOReturnSuccess, kIOReturnBadArgument,kIOReturnNotReady, kIOReturnNoMemory, kIOReturnUnsupported, kIOReturnVMError,
       kIOReturnIOError, kIOReturnBusy, kIOFBSystemAperture, kIOMapWriteCombineCache, kMicrosecondScale };
enum { row = 5120, height = 800, pitch = 5136, size = pitch * height };
#include "Frame.h"
#include "Rows.h"
#include "Spare.h"
#include "Fallback.h"

static uint8_t screen[8192*height], a[size], b[size], pool[12*size];
static unsigned used, written, callbacks, reads;
static int failIn, failOut, badRead, failAlloc, taskA, taskB, lock, errors;
static int family;
static void (*hook)(), (*asleep)();
static unsigned regs[0x61e000/4], sleeps, beamStep;
void IOSleep(unsigned){
    if(lock) ++errors;
    ++sleeps;
    regs[0x616340/4]=(regs[0x616340/4]+beamStep)%823;
    if(asleep){auto h=asleep;asleep=nullptr;h();}
}
static task_t task = &taskA;
static uint64_t time;
static bool live = true;
static int tvkPipeLevel = 2;
static bool tvkLive() {return live;}
void IOLog(const char*,...) {}
#define SCREENLOG IOLog
#define STARTLOG(most, ...) ((void)0) // the start log has its own tests
static void tvkStartReady() {}
#define SAYSOME IOLog
#define TAKE_RESULT(r) int r = family
#define PASS_RESULT(r) (void)r
using size_t = decltype(sizeof 0);
using IOSimpleLock = int;
static int simple, locks[3], allocated;
IOSimpleLock *IOSimpleLockAlloc() {return &simple;}
int IOSimpleLockLockDisableInterrupt(IOSimpleLock *p){if ((*p)++) ++errors; return 0;}
void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *p,int){if (--*p) ++errors;}
struct OSSymbol {static const OSSymbol *withCString(const char*){static OSSymbol s;return &s;} void release() const {}};
struct OSDictionary {void release(){}};
struct IOService;
struct OSIterator {IOService *getNextObject(){return nullptr;} void release(){}};
#define OSDynamicCast(T,x) static_cast<T*>(x)
typedef unsigned long vm_size_t;
typedef uint32_t UInt32;
#define iokit_vendor_specific_msg(n) (0xe3ff8000u+(n))
struct IONotifier {void remove(){}};
static const int gIOGeneralInterest=0;
struct IOService {
    IONotifier *registerInterest(int,int (*)(void*,void*,UInt32,IOService*,void*,vm_size_t),void*,void*){return nullptr;}
    unsigned removed;
    void removeProperty(const char*){++removed;}
    void setProperty(const char*,const void*,unsigned){}
    void retain(){}
    static OSDictionary *serviceMatching(const char*){return nullptr;}
    static OSIterator *getMatchingServices(OSDictionary*){return nullptr;}
    IOService *getProvider(){return nullptr;}
    int callPlatformFunction(const OSSymbol*,bool,void*,void*,void*,void*);
} service;
enum { kSecondScale = 1000000000 };
static unsigned alarms;
void clock_interval_to_deadline(uint32_t,uint32_t,uint64_t *p){*p=0;}
bool thread_call_enter_delayed(thread_call_t,uint64_t){++alarms;return false;}
void tvkScanServer(int);
struct TVKBurst {};
bool tvkBurst(TVKBurst *,unsigned) {return false;}
static void checkUnlocked(){if(lock) ++errors;}
void clock_get_uptime(uint64_t *p){*p=++time;}
void absolutetime_to_nanoseconds(uint64_t n,uint64_t *p){*p=n;}
task_t current_task(){return task;}
void task_reference(task_t t){++*t;}
void task_deallocate(task_t t){--*t;}
IOLock *IOLockAlloc(){return allocated < 2 ? &locks[allocated++] : &lock;}
void IOLockLock(IOLock *p){if((*p)++) ++errors;}
void IOLockUnlock(IOLock *p){if(--*p) ++errors;}
thread_call_t thread_call_allocate(void(*)(void*,void*),void*) {return a;}
void thread_call_enter(thread_call_t){++callbacks;}
void *IOMalloc(unsigned n){
    checkUnlocked();
    if (failAlloc || used+n>sizeof pool) return nullptr;
    n=(n+7)&~7u;
    used+=n;
    return pool+used-n;
}
void IOFree(void*,uint64_t) {}
using Copy = void *(*)(void*,const void*,uint64_t);
using Set = void *(*)(void*,int,uint64_t);
using Compare = int (*)(const void*,const void*,uint64_t);
static Copy moveBytes;
static Set setBytes;
static Compare compareBytes;
extern "C" __declspec(dllexport) void init(Copy c,Set s,Compare m){moveBytes=c;setBytes=s;compareBytes=m;}
extern "C" void *memset(void *p,int v,uint64_t n){return setBytes(p,v,n);}
extern "C" void *memcpy(void *p,const void *q,uint64_t n){return moveBytes(p,q,n);}
extern "C" int memcmp(const void *p,const void *q,uint64_t n){return compareBytes(p,q,n);}
static uint64_t between, output, input, calls;
extern "C" void *memmove(void *p,const void *q,uint64_t n){return memcpy(p,q,n);}
void *countedCopy(void *p,const void *q,uint64_t n){
    checkUnlocked();
    if (uint64_t(p)-uint64_t(screen)<sizeof screen){
        ++written; output+=n;
        if (hook) {auto h=hook;hook=nullptr;h();}
    }
    if(uint64_t(p)-uint64_t(pool)<sizeof pool) between+=n;
    return memcpy(p,q,n);
}
static bool within(uint64_t p, unsigned n){
    return p-uint64_t(a)<=size-n || p-uint64_t(b)<=size-n;
}
int copyin(user_addr_t p,void *q,unsigned n){
    checkUnlocked();
    if (!within(p,n)) {++errors; return 1;}
    if (failIn && !--failIn) return 1;
    input+=n; ++calls;
    memcpy(q,(void *)p,n);
    return 0;
}
int copyout(const void *q,user_addr_t p,unsigned n){
    checkUnlocked();
    if (!within(p,n)) {++errors; return 1;}
    if (failOut && !--failOut) return 1;
    memcpy((void *)p,q,n);
    return 0;
}
struct IOPixelInformation {unsigned activeWidth=1280,activeHeight=height,bytesPerRow=pitch,bitsPerPixel=32;};
bool screenInfo(IOPixelInformation *p){checkUnlocked();*p={};return true;}
IOReturn tvkPanelTrial(uint64_t);
struct IOMemoryDescriptor {
    uint64_t getLength(){return sizeof screen;}
    uint8_t *getVirtualAddress(){return screen;}
    int prepare(){checkUnlocked();return badRead==4;}
    int complete(){return badRead==3;}
    unsigned readBytes(uint64_t off,void *dest,unsigned n){
        auto p=static_cast<uint8_t *>(dest);
        ++reads;
        if (badRead==7 && reads==1200) tvkPanelTrial(0);
        if (badRead==1 && reads==799) return 0;
        if (badRead==5) memcpy(p,b+off,n);
        else if (badRead==6) {
            memset(p,0,n);
            for(unsigned i=3;i<n;i+=4) p[i]=255;
        } else memset(p,4,n);
        if (badRead==2 && reads==1599) ++p[n-1];
        return n;
    }
} frame,*picture=&frame;
struct IODeviceMemory : IOService {
    IODeviceMemory *getApertureRange(int){return this;}
    IOMemoryDescriptor *map(int){return &frame;}
    void release(){}
} *tvkScreen;
struct IOSurface {
    unsigned getWidth(){return 1280;}
    unsigned getHeight(){return height;}
    unsigned getBytesPerRow(){return pitch;}
    unsigned getPixelFormat(){return TVK_BGRA;}
    unsigned getSurfaceID(){return 3;}
    int held=0; // counted by OSObject below, as the real declaration has no retain or release of its own
    IOMemoryDescriptor *getMemoryDescriptor(){return &frame;}
} surface;

class TVKDisplayPipe;
class IOAccelResource2;
static bool offer;
static unsigned lookups;
struct OSObject {
    void retain(){if((void*)this==(void*)&surface)++surface.held;}
    void release(){if((void*)this==(void*)&surface)--surface.held;}
};
static OSObject screenResource;
bool tvkIsScanout(OSObject *o){return o==&screenResource;}

static unsigned action, pending, callsShow, callsClose;
// The display engine: three places and the firmware's picture, and which of them the panel reads.
#define TVK_FRAME_TEST
#include "Places.h"
static uint32_t stored[5][TVK_PRESENT_BYTES/4], onPanel=0x10000;
static bool stuck;
void IODelay(unsigned){++regs[0x616340/4];}
struct IOPCIDevice : IOService {};
struct IOMemoryMap {void *at; void *getVirtualAddress(){return at;} void release(){}};
struct TVKFlip {
    unsigned char *bar=(unsigned char *)regs;
    void wr(unsigned a,unsigned v){regs[a/4]=v;}
    bool open(IOPCIDevice*){return true;}
    unsigned rd(unsigned a){return regs[a/4];}
    bool busy(){return false;}
    bool quick(unsigned at){if(stuck)return false;onPanel=at;return true;}
    void state(const char*){}
    static IOMemoryMap *stolen(unsigned at,unsigned,bool,int){
        static IOMemoryMap maps[5];
        const unsigned i=at==0x10000?4:(at-TVK_PRESENT_BASE)/TVK_PRESENT_BYTES;
        maps[i].at=stored[i];return &maps[i];
    }
};
static uint32_t panelPixel(unsigned x,unsigned y){
    if(onPanel==0x10000) return reinterpret_cast<uint32_t*>(screen)[y*2048+x];
    return stored[(onPanel-TVK_PRESENT_BASE)/TVK_PRESENT_BYTES][tvkPlaceAt(x,y)/4];
}
int IOService::callPlatformFunction(const OSSymbol*,bool,void *ptr,void*,void*,void*){
    checkUnlocked();
    auto q=static_cast<TVKPresent*>(ptr);
    if (!q || q->size!=sizeof *q) return kIOReturnUnsupported;
    if (action==4 && q->action!=TVK_PRESENT_CLOSE) return kIOReturnBusy; // the chip driver is not ready for either path
    if (locks[1]) ++errors;
    if (q->action==TVK_PRESENT_SHOW) {
        ++callsShow;
        if (q->identity!=&frame || q->surface!=3 || q->stride!=pitch) ++errors;
        if (pending) {--pending; return kIOReturnBusy;}
        if (!action) return kIOReturnUnsupported;
        if (action==3) return kIOReturnIOError;
        if (q->slot>3 || onPanel==TVK_PRESENT_BASE+q->slot*TVK_PRESENT_BYTES) {++errors;return kIOReturnIOError;}
        for(unsigned y=0;y<height;y++) for(unsigned x=0;x<1280;x++)
            stored[q->slot][tvkPlaceAt(x,y)/4]=reinterpret_cast<uint32_t*>(b+y*pitch)[x];
    }
    if(q->action==TVK_PRESENT_CLOSE) ++callsClose;
    return kIOReturnSuccess;
}

// DISPLAY

using IOAccelSurfaceInformation=TVKLocked;
struct IOAccelLegacySurface {
    void surface_lock_options(unsigned,unsigned,TVKLocked*,uint64_t){}
    void surface_unlock_options(unsigned,unsigned){}
    void surfaceStop(){}
    void free(){}
    void set_shape(unsigned,unsigned,TVKRegion*,uint64_t){}
    void set_shape_backing_length_ext(unsigned,unsigned,uint64_t,unsigned,uint64_t,TVKRegion*,uint64_t){}
    void didSubmitSwap(unsigned,unsigned){}
};
using IOAccelDeviceRegion=TVKRegion;
using eIOAccelSurfaceShapeBits=unsigned;
struct TestSurface : IOAccelLegacySurface {
// SURFACE
    void begin(uint8_t *pixels,unsigned stride=row,unsigned w=1280,unsigned t=2){
        TVKLocked info={{uint64_t(pixels)},stride,w,height,4};
        surface_lock_options(t,1,&info,0xffff000000000001ull);
    }
    void shape(int x,int y,int w=4,int h=4){
        TVKRect rect={short(x),short(y),short(w),short(h)};
        TVKRegion r={1,rect,{rect}};
        set_shape(0,0,&r,20);
    }
    void take(int x=0,int y=0,int w=4,int h=4){
        shape(x,y,w,h);
        TVKLocked info={{uint64_t(b)},unsigned(4*w),unsigned(w),unsigned(h),4};
        surface_lock_options(2,1,&info,sizeof info);
        end();
    }
    void end(){surface_unlock_options(2,1);}
    void swap(){didSubmitSwap(0,0);}
} A,B,C;

static void show(){
#if NEW
    callbacks=0;
    showWorker(nullptr,nullptr);
#else
    copyFrame(current_task());
#endif
}
static bool equal(const uint8_t *pixels,unsigned stride=row){
    for(unsigned y=0;y<height;y++){
        if(memcmp(screen+y*pitch,pixels+y*stride,row)) return false;
        for(unsigned i=row;i<pitch;i++) if(screen[y*pitch+i]!=99) return false;
    }
    return true;
}
#define CHECK(flag) if(!(flag)) return __LINE__
static void publish(TestSurface &s,uint8_t *pixels){
    s.begin(pixels);s.end();s.swap();show();
}

static int regression(int);
static int scan(int);
extern "C" __declspec(dllexport) int test(int which){
    memset(screen,99,sizeof screen);
    tvkCompareRows=true;
    tvkForward=0;
    CHECK(tvkFramesStart());
    show();
    written=0;
    if(which==1){ // uniform screen is valid, then last byte outside the sample changes
        publish(A,a);
        CHECK(equal(a) && written==height);
        written=0;
        a[height*row-1]=1;
        publish(A,a);
        CHECK(equal(a) && written==1);
        written=0;
        a[height*row]=42;
        publish(A,a);
        CHECK(equal(a) && !written);
    } else if(which==2){
        a[0]=1;
        publish(A,a);
        CHECK(equal(a));
        written=0;
        publish(A,a);
        CHECK(!written && equal(a));
    } else if(which==3){ tvkScan=1; // short transaction and mutation cannot change one screen byte
        for(badRead=1;badRead<=4;badRead++){
            reads=0;
            CHECK(copyPicture(&surface)!=0);
            for(auto v:screen) CHECK(v==99);
        }
        badRead=0;
        CHECK(copyPicture(&surface)==0);
        memset(a,4,size);
        CHECK(equal(a));
    } else if(which==4){ // independent locks, opposite swap order
        a[0]=1;b[0]=2;
        A.begin(a);B.begin(b);A.end();B.end();A.swap();show();
        CHECK(equal(a));
        B.swap();show();
        CHECK(equal(b));
    } else if(which==5){
        a[0]=1;b[0]=2;
        A.begin(a);family=1;A.begin(b);family=0;A.end();A.swap();show();
        CHECK(equal(a));
        A.begin(b);A.begin(b);A.end();A.end();A.swap();show();
        CHECK(equal(a));
        A.begin(b);family=int(0xe00002bc);A.end();family=0;A.swap();show();
        CHECK(equal(a));
    } else if(which==6){
        a[0]=1;b[0]=2;
        publish(A,a);
        failIn=1;publish(A,b);
        CHECK(equal(a));
        tvkForward=1;
        B.begin(b); CHECK(b[0]==2);B.end();
        b[0]=3;
        b[0]=1;C.take();C.swap();show();
        failOut=1;A.begin(b);b[0]=4;A.end();A.swap();show();
        CHECK(equal(a));
    }
    else if(which>100) return scan(which);
    else if(which>=19) return regression(which);
#if NEW
    else if(which==7){
        a[0]=7;
        A.begin(a);task=&taskB;A.end();A.swap();show();
        CHECK(!written);
        task=&taskA;A.begin(a);A.end();A.swap();
        task=&taskB;B.begin(b);show();
        CHECK(!written && taskA==0 && taskB==1 && !b[0]);
        B.end();B.swap();show();CHECK(equal(b));
        B.begin(b);B.surfaceStop();B.end();B.swap();show();
        CHECK(equal(b));
    } else if(which==8){
        a[0]=7;b[0]=8;
        A.begin(a);A.end();A.swap();
        hook=[](){
            if(copyPicture(&surface)!=kIOReturnBusy) ++errors;
            B.begin(b);B.end();B.swap();
            C.begin(b);C.end();C.swap();
            show(); // callback collides with the current write
        };
        show();
        CHECK(equal(a) && callbacks);
        show();
        CHECK(equal(b));
        CHECK(copyPicture(&surface)==0);
        written=0;publish(C,b);
        CHECK(written==height && equal(b));
    } else if(which==9){
        failAlloc=1;
        publish(A,a);
        failAlloc=0;
        A.begin((uint8_t*)-2ull); A.end(); A.swap(); show();
        A.begin(a,row-1);A.end();A.swap();show();
        A.begin(a,65537);A.end();A.swap();show();
        A.begin(a,row,1279);A.end();A.swap();show();
        A.begin(a,row,1280,1);A.end();A.swap();show();
        CHECK(!written);
        a[123]=9;
        A.begin(a,row);A.end();A.swap();show();
        CHECK(equal(a,row));
        tvkForward=1;
        C.take();C.swap();show();
        A.begin(b,row);CHECK(b[123]==9);A.end();
    } else if(which==10){
        for(unsigned i=0;i<32;i++){
            a[(i*100000+1)%size] ^= 7;
            A.begin(a); A.end(); A.swap();
            if(i%3==0){show();CHECK(equal(a));}
        }
        show();CHECK(equal(a));
        tvkCompareRows=false;written=0;
        publish(A,a);
        CHECK(written==height && equal(a));
    } else if(which==11){
        a[0]=1;
        A.begin(a); A.end(); A.swap();
        hook=[](){
            task=&taskB;
            B.begin(b); B.end(); B.swap();
        };
        show();
        CHECK(callbacks);
        written=0;
        show();
        CHECK(written==height && equal(b));
    } else if(which==12){
        TVKLocked reply={{uint64_t(a)},row,1280,height,4};
        A.surface_lock_options(2,1,&reply,32);A.end();A.swap();show();
        reply.pixelFormat=0x52474241;
        A.surface_lock_options(2,1,&reply,sizeof reply);A.end();A.swap();show();
        reply.pixelFormat=TVK_BGRA;
        A.surface_lock_options(2,1,&reply,sizeof reply);A.end();A.swap();show();
        reply.pixelFormat=4;
        reply.flags=1;
        A.surface_lock_options(2,1,&reply,sizeof reply);A.end();A.swap();show();
        reply.flags=0;
        reply.address[1]=uint64_t(b);
        A.surface_lock_options(2,1,&reply,sizeof reply);A.end();A.swap();show();
        A.surface_lock_options(2,1,nullptr,sizeof reply);A.end();A.swap();show();
        CHECK(!written);
    } else if(which==13){
        publish(A,a);
        screen[77]=33;
        tvkInvalidateRows();
        written=0;
        publish(A,a);
        CHECK(equal(a) && written==height);
    } else if(which==14){
        a[0]=1; b[0]=2; publish(A,a);
        b[0]=1;C.take();C.swap();show();
        tvkTrace=2; tvkForward=1;
        A.begin(b); CHECK(b[0]==1 && traceSource==A.capture.source);
        B.begin(a); B.end(); CHECK(tvkTrace==2 && traceSource==A.capture.source);
        b[4]=7; A.end(); A.swap(); show();
        CHECK(equal(b) && !traceSource && tvkTrace==1);
        tvkForward=0; A.begin(a); tvkTrace=0; A.end();
        CHECK(!traceSource && !traceBusy && tvkTrace==0);
    } else if(which==16){
        offer=true;
        A.swap();show();
        memset(a,4,size);
        CHECK(lookups && written==height && equal(a) && taskA==1);
        lookups=0;
        a[0]=9;
        publish(A,a);
        CHECK(!lookups && equal(a));
        B.swap();show();
        CHECK(!lookups && equal(a));
    } else if(which==17){
        a[0]=8;
        publish(A,a);
        CHECK(equal(a) && written==height);
        TVKLocked reply={{uint64_t(b)},row,1280,height,TVK_BGRA};
        A.surface_lock_options(2,1,&reply,sizeof reply);A.end();A.swap();show();
        CHECK(equal(a));
    } else if(which==18){
        a[0]=8;
        A.begin(a);family=17;A.end();family=0;
        show();CHECK(!written);
        A.swap();show();CHECK(equal(a));
        a[0]=9;
        A.begin(a);family=int(0xe00002c2);A.end();family=0;
        A.swap();show();CHECK(screen[0]==8);
        A.end();publish(A,a);CHECK(equal(a));
    }
#endif
    CHECK(!errors && !lock);
    return 0;
}


// tvkscan=1. Time here is nanoseconds that pass only when a case says so.
static void scanningOn(){
    tvkScan=1; tvkScanService=&service;
    tvkFramesStart();
}
static int flipHeld;
static int scan(int n){
    a[0]=1; b[0]=7;
    if (n >= 109) {
        tvkPresentMode = 1;
        frames.info.bytesPerRow = 8192;
        presentDevice = &service;
        flipLock = &flipHeld; flipCall = a;
        for(unsigned i=0;i<4;i++) places[i]=TVKFlip::stolen(TVK_PRESENT_BASE+i*TVK_PRESENT_BYTES,0,true,0);
        regs[0x616340/4]=850;
        action = 1;
    }
    switch(n){
    case 109: { // a clipped pointer moves across itself, then is hidden
        uint32_t pixels[] = {0xff000077,0x800000ff,0xff224466};
        pointerImage(pixels,3,1); pointerMove(-1,0,true);
        CHECK(!copyPicture(&surface) && callsShow==1 && !reads && !shownValid && onPanel==0x10000);
        flipWork(nullptr,nullptr);
        CHECK(onPanel==0x1000000 && showing==0 && queued==Nothing);
        CHECK(panelPixel(0,0)==tvkOver(7,pixels[1]) && panelPixel(1,0)==pixels[2]);
        pointerMove(1,0,true); pointerPaint(nullptr,nullptr);
        CHECK(panelPixel(0,0)==7 && panelPixel(1,0)==pixels[0] && panelPixel(2,0)==tvkOver(0,pixels[1]));
        b[4]=13;
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        CHECK(onPanel==0x1640000 && panelPixel(1,0)==pixels[0]);
        pointerMove(1,0,false); pointerPaint(nullptr,nullptr);
        CHECK(panelPixel(0,0)==7 && panelPixel(1,0)==13 && panelPixel(2,0)==0);
        pointerMove(400,300,true); pointerPaint(nullptr,nullptr);
        CHECK(panelPixel(400,300)==pixels[0] && panelPixel(402,300)==pixels[2] && panelPixel(1,0)==13);
        break;
    }
    case 110: // a picture still being drawn is asked for again without holding a lock
        pending=2;
        asleep=[](){if(locks[0]||locks[1]||lock||flipHeld) ++errors;};
        CHECK(!copyPicture(&surface) && callsShow==3 && !reads && sleeps==2);
        flipWork(nullptr,nullptr); CHECK(panelPixel(0,0)==7);
        break;
    case 111: // stopping leaves the same picture on the firmware's own place, and the processor copies from then on
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        CHECK(!tvkPresentStop() && !away); flipWork(nullptr,nullptr);
        CHECK(onPanel==0x10000 && stored[4][tvkPlaceAt(0,0)/4]==7);
        CHECK(!copyPicture(&surface) && callsShow==1 && reads && screen[0]==4 && shownValid);
        break;
    case 112: // an error never lets the processor read memory that is not up to date
        action=3;
        CHECK(copyPicture(&surface)==kIOReturnIOError && !reads && screen[0]==99);
        break;
    case 113: // a picture only the processor can copy: all of it is painted before the screen goes back
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        action=0;
        CHECK(!copyPicture(&surface) && onPanel==0x1000000 && screen[0]==4 && screen[799*8192]==4 && shownValid && !away);
        flipWork(nullptr,nullptr); CHECK(onPanel==0x10000);
        break;
    case 114: // three pictures inside one refresh: the newest is shown, the one on the panel is never drawn into
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        b[0]=8; CHECK(!copyPicture(&surface)); b[0]=9; CHECK(!copyPicture(&surface)); b[0]=10; CHECK(!copyPicture(&surface));
        CHECK(panelPixel(0,0)==7 && switches.replaced==2);
        flipWork(nullptr,nullptr); CHECK(panelPixel(0,0)==10);
        break;
    case 117: // in the middle of the picture the switch waits; close to its end it goes on at the first blank line
        regs[0x616340/4]=400;
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        CHECK(onPanel==0x10000 && alarms==1 && queued==0);
        regs[0x616340/4]=820; flipWork(nullptr,nullptr);
        CHECK(onPanel==0x1000000 && regs[0x616340/4]>=843);
        break;
    case 119: { // the panel may still read the place it has just left: nothing is drawn into it for a refresh
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        const unsigned was=onPanel; const auto slot=(was-TVK_PRESENT_BASE)/TVK_PRESENT_BYTES;
        b[0]=8; CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr); CHECK(onPanel!=was);
        b[0]=9; CHECK(!copyPicture(&surface)); b[0]=10; CHECK(!copyPicture(&surface));
        CHECK(uint8_t(stored[slot][0])==7);
        time+=18000000; b[0]=11; CHECK(!copyPicture(&surface)); b[0]=12; CHECK(!copyPicture(&surface));
        CHECK(uint8_t(stored[slot][0])==11 || uint8_t(stored[slot][0])==12);
        break;
    }
    case 120: { // the answer comes before the copy, the picture is held until it is done, and none overtakes another
        tvkLater=1;
        CHECK(!copyLater(&surface) && surface.held==1 && !callsShow && later.busy);
        asleep=[](){laterWork(nullptr,nullptr);};
        b[0]=8; CHECK(!copyLater(&surface) && callsShow==1 && surface.held==1 && sleeps==1);
        asleep=nullptr; laterWork(nullptr,nullptr); flipWork(nullptr,nullptr);
        CHECK(callsShow==2 && !surface.held && !later.busy && later.copied==2 && panelPixel(0,0)==8);
        laterWork(nullptr,nullptr); CHECK(callsShow==2); // nothing waits: nothing happens
        break;
    }
    case 121: // a failed copy is counted and lets go; switched off or stopped, the copy comes before the answer again
        tvkLater=1; action=3;
        CHECK(!copyLater(&surface)); laterWork(nullptr,nullptr);
        CHECK(later.failed==1 && !surface.held && !later.busy && !reads);
        action=1; tvkLater=0; callsShow=1; // however often the late copy was tried
        CHECK(!copyLater(&surface) && callsShow==2 && !surface.held);
        tvkLater=1; CHECK(!tvkPresentStop());
        CHECK(!copyLater(&surface) && callsShow==2 && !surface.held && reads);
        break;
    case 122: { // a swap made after the answer is newer: the late copy never covers it, whether the worker has run or not
        tvkLater=1;
        CHECK(!copyLater(&surface));
        a[0]=3; publish(A,a);
        laterWork(nullptr,nullptr);
        CHECK(!callsShow && screen[0]==3 && !surface.held && !later.busy);
        CHECK(!copyLater(&surface));
        a[0]=5; A.begin(a); A.end(); A.swap();
        laterWork(nullptr,nullptr); show();
        CHECK(!callsShow && screen[0]==5 && !surface.held);
        break;
    }
    case 123: // a picture that keeps failing gives way to the next one, which is never refused
        tvkLater=1; action=4;
        CHECK(!copyLater(&surface));
        asleep=[](){laterWork(nullptr,nullptr);};
        sleeps=0;
        CHECK(!copyLater(&surface) && sleeps<=200);
        break;
    case 125: { // the display sleeps: light off and a black picture; it wakes: the same light, and new pictures show again
        regs[0x61c880/4]=0x5000; regs[0x61c884/4]=0x40002000; b[4]=7;
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr);
        const unsigned lit=onPanel; CHECK(lit!=0x10000);
        tvkPanelPower(false); panelWork(nullptr,nullptr); flipWork(nullptr,nullptr);
        CHECK(!(regs[0x61c884/4]&0xffffff) && onPanel!=lit);
        for(unsigned y=0;y<800;y+=7) for(unsigned x=0;x<1280;++x) CHECK(!panelPixel(x,y));
        tvkPanelPower(true); panelWork(nullptr,nullptr);
        CHECK((regs[0x61c884/4]&0xffffff)==0x2000);
        const unsigned dark=onPanel; b[4]=9;
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr); CHECK(onPanel!=dark);
        break;
    }
    case 124: // the last picture before the desktop goes still is tried again after a failure
        tvkLater=1; action=3;
        CHECK(!copyLater(&surface));
        asleep=[](){action=1;};
        laterWork(nullptr,nullptr);
        CHECK(later.copied==1 && !later.failed && !surface.held && !later.busy);
        break;
    case 118: // a screen that does not take a switch: no more of them
        stuck=true;
        CHECK(!copyPicture(&surface)); flipWork(nullptr,nullptr); CHECK(disabled);
        CHECK(!copyPicture(&surface) && callsShow==1 && reads && screen[0]==4);
        break;
    case 115:
        frames.info.activeWidth=1279;
        CHECK(copyPicture(&surface)==kIOReturnUnsupported && !callsShow && callsClose==1 && !reads);
        break;
    case 116:
        A.begin(a); A.end(); A.swap();
        action=3;
        CHECK(copyPicture(&surface)==kIOReturnIOError && !frames.again);
        show();
        CHECK(!reads && screen[0]==99);
        break;
    case 101: // off: a transaction still gives up at once when the display is busy
        hook=[](){if(copyPicture(&surface)!=kIOReturnBusy) ++errors;};
        a[0]=3; publish(A,a); CHECK(!sleeps && !alarms && !scanState.owed);
        break;
    case 102: // on: it waits for the other writer and lands after it
        scanningOn(); publish(A,a); frames.busy=true;
        asleep=[](){frames.busy=false;};
        badRead=5; CHECK(copyScanned(&surface)==0 && sleeps==1);
        CHECK(transactions.copied==1 && !scanState.owed);
        break;
    case 103: // a locked picture waiting to be copied is older and never lands on the composed one
        scanningOn(); publish(A,a);
        a[0]=3; A.begin(a); A.end(); A.swap();
        CHECK(!copyScanned(&surface) && screen[0]==4);
        written=0; show(); CHECK(!written && screen[0]==4);
        a[0]=9; publish(A,a); CHECK(equal(a)); // a later one does
        break;
    case 104: // a failed frame keeps the older locked one waiting, and is owed for 20 s
        scanningOn(); publish(A,a);
        a[0]=3; A.begin(a); A.end(); A.swap();
        badRead=4; CHECK(copyScanned(&surface)!=0 && scanState.owed && alarms==1);
        badRead=0; time+=19000000000ull; scanTimeout(nullptr,nullptr);
        CHECK(tvkScan && alarms==2);
        time+=1000000000ull; scanTimeout(nullptr,nullptr);
        CHECK(!tvkScan && service.removed==1);
        show(); CHECK(equal(a));
        break;
    case 105: // a plane resource is not an empty update
        scanningOn(); publish(A,a);
        CHECK(!planeWithout(nullptr) && !scanState.owed);
        CHECK(!planeWithout(&screenResource) && !scanState.owed);
        {OSObject other; CHECK(planeWithout(&other)==kIOReturnUnsupported && scanState.owed);}
        CHECK(transactions.empty==1 && transactions.own==1 && transactions.resource==1);
        a[0]=3; publish(A,a); CHECK(!scanState.owed); // a locked picture pays as well
        time+=30000000000ull; scanTimeout(nullptr,nullptr); CHECK(tvkScan);
        break;
    case 106: // the composed frame waits for the panel's line
        scanningOn(); publish(A,a);
        regs[0x610aec/4]=14u<<16; regs[0x610af4/4]=815u<<16; regs[0x610afc/4]=823u<<16;
        tvkBeamStart(reinterpret_cast<const volatile uint8_t *>(regs)); tvkBeam=1;
        regs[0x616340/4]=100; beamStep=50; sleeps=0;
        CHECK(!copyScanned(&surface) && sleeps>8 && sleeps<18);
        break;
    case 107: // two WindowServer restarts inside a minute end it, the same one asking again does not count
        scanningOn();
        tvkScanServer(50); tvkScanServer(50); tvkScanServer(60); tvkScanServer(60); CHECK(tvkScan);
        time+=59000000000ull; tvkScanServer(70); CHECK(!tvkScan && service.removed==1);
        break;
    case 108: // restarts further apart than that do not
        scanningOn();
        for(int pid=50;pid<60;++pid){time+=40000000000ull; tvkScanServer(pid);}
        CHECK(tvkScan && !service.removed);
        break;
    }
    CHECK(!errors && !lock);
    return 0;
}

static TestSurface many[6];
static int regression(int n){
    a[0]=1; b[0]=7;
    publish(A,a);
    switch(n){
    case 19:
        B.take(); B.shape(10,10); B.swap(); show();
        CHECK(screen[0]==7 && !screen[pitch*10+40]);
        break;
    case 20:
        B.take(); B.free(); B=TestSurface{}; B.shape(0,0); B.swap(); show();
        CHECK(equal(a));
        break;
    case 21:
        B.take(); task=&taskB; a[0]=3; publish(C,a);
        B.swap(); show(); CHECK(equal(a));
        break;
    case 22:
        B.take(); B.swap(); show();
        task=&taskB; a[0]=3; publish(C,a); tvkForward=1;
        C.begin(b); CHECK(b[0]==7);
        break;
    case 23:
        for(int i=0;i<6;i++) many[i].take(i*4,0);
        for(auto &s:many) s.swap();
        show();
        for(int i=0;i<6;i++) CHECK(screen[i*16]==7);
        break;
    case 24:
        B.take(); B.begin(a,1); B.end(); B.swap(); show(); CHECK(equal(a));
        break;
    case 25:
        A.begin(a); a[100]=4; A.end(); B.take(); B.swap(); show();
        CHECK(screen[0]==7 && !screen[100]);
        A.swap(); show(); CHECK(screen[0]==7 && screen[100]==4);
        break;
    case 26:
        B.take(); B.swap(); show(); tvkForward=1;
        A.begin(a); CHECK(a[0]==7); failIn=1; A.end(); A.swap();
        A.begin(b+64); CHECK(b[64]==7);
        break;
    case 27:
        B.take(); B.swap(); show(); tvkForward=1;
        C.begin(b+64); CHECK(!b[64]);
        break;
    case 28:
        B.take(0,0,1,4); B.swap(); show(); CHECK(screen[0]==7);
        break;
    case 29:
        B.take(); B.swap(); show(); a[0]=9; publish(A,a); B.swap(); show(); CHECK(equal(a));
        break;
    case 30:
        B.take(); B.swap(); show(); tvkForward=1; A.begin(a);
        C.take(4,0); C.swap(); a[100]=8; A.end(); A.swap(); show();
        CHECK(screen[16]==7 && screen[100]==8);
        break;
    case 31:
        B.take(); B.begin(b); B.swap(); show(); CHECK(equal(a));
        break;
    case 32:
        B.take(); family=1; B.shape(10,10); family=0; B.swap(); show();
        CHECK(screen[0]==7);
        break;
    case 33:
        B.take(); B.swap(); show(); tvkForward=1;
        b[64]=5; failOut=1; A.begin(b+64); A.end(); A.swap(); show();
        CHECK(screen[0]==7);
        break;
    case 34:
        B.take(); B.swap(); show(); B.take(4,0); B.swap(); show();
        CHECK(screen[0]==7 && screen[16]==7);
        break;
    case 35:
        B.take(); B.swap(); show();
        task=&taskB; C.begin(a); C.end(); C.swap(); show();
        task=&taskA; B.take(); B.swap(); show(); CHECK(equal(a));
        break;
    case 36:
        B.take(); B.swap(); show(); B.take(4,0);
        hook=[](){C.take(8,0); C.swap();};
        B.swap(); show(); CHECK(screen[16]==7 && !screen[32]);
        show(); CHECK(screen[32]==7);
        break;
    case 38:
        B.take(); B.swap();
        // The displayed slot could now contain the next frame's pixels.
        a[0]=7; publish(A,a); CHECK(equal(a));
        break;
    case 39:
        B.take(); B.swap(); show();
        hook=[](){B.take(8,0); B.swap(); C.take(16,0); C.swap();};
        a[0]=3; publish(A,a); CHECK(equal(a)); show();
        CHECK(screen[0]==3 && screen[32]==7 && screen[64]==7);
        break;
    case 40:
        B.take(); B.swap(); show(); tvkForward=1;
        A.begin(a); CHECK(a[0]==7);
        B.take(8,0); B.swap(); A.end(); A.swap(); show();
        CHECK(screen[32]==7);
        A.begin(a); CHECK(a[32]==7);
        break;
    case 41:
        B.take(); B.swap(); show();
        a[0]=3; A.begin(a); failIn=2; A.end(); A.swap(); show();
        B.take(8,0); B.swap(); show(); CHECK(screen[0]==7 && screen[32]==7);
        break;
    case 42:
        hook=[](){if(copyPicture(&surface)!=kIOReturnBusy) ++errors;};
        a[0]=3; publish(A,a); CHECK(equal(a) && !errors);
        break;
    case 43:
        B.take(); B.swap(); show(); written=0;
        B.take(); B.swap(); show(); CHECK(!written);
        b[15]=1; B.take(); B.swap(); show(); CHECK(screen[15]==1 && written==1);
        break;
    case 44:
        B.take(); B.swap(); show(); B.take(16,0); B.shape(0,0,1,1); B.swap(); show();
        CHECK(screen[64]==7);
        break;
    case 45:
        B.take(); B.swap(); show(); tvkForward=1;
        B.take(8,700); B.swap(); show();
        a[300*row]=44; A.begin(a);
        CHECK(a[0]==7 && a[700*row+32]==7 && a[300*row]==44);
        break;
    case 46:
        B.take(); B.swap(); show();
        B.take(4,0); failIn=1; B.take(8,0); B.swap(); show();
        CHECK(!screen[16] && !screen[32]);
        break;
    case 47: // 2026-12-30: every hover showed a stale screen with the update in its top left corner
        a[0]=3; publish(A,a);
        B.shape(100,50); b[0]=7; b[row+12]=9; b[16]=44; b[4*row]=44; B.begin(b); B.end(); B.swap(); show();
        CHECK(screen[0]==3 && screen[50*pitch+400]==7 && screen[51*pitch+412]==9);
        CHECK(screen[50*pitch+416]==a[50*row+416] && screen[54*pitch+400]==a[54*row+400]);
        break;
    case 48:
        a[0]=3; publish(A,a);
        B.shape(0,0,1,1); b[0]=7; B.begin(b); B.end(); B.swap(); show();
        CHECK(equal(a));
        break;
    case 49: {
        a[0]=3; publish(A,a);
        TVKRegion r={2,{0,0,1280,800},{{0,10,4,1},{8,20,4,1}}};
        B.set_shape(0,0,&r,28);
        b[0]=7; b[10*row]=8; b[20*row+32]=9; B.begin(b); B.end(); B.swap(); show();
        CHECK(screen[0]==3 && screen[10*pitch]==8 && screen[20*pitch+32]==9);
        break;
    }
    case 51: // a picture and a stroke arrive while the copy waits: the newest is shown, by one worker
        regs[0x610aec/4]=14u<<16; regs[0x610af4/4]=815u<<16; regs[0x610afc/4]=823u<<16;
        tvkBeamStart(reinterpret_cast<const volatile uint8_t *>(regs)); tvkBeam=1;
        regs[0x616340/4]=100; beamStep=50; a[0]=3; publish(A,a);
        CHECK(equal(a) && sleeps>8 && sleeps<18);
        regs[0x616340/4]=100; a[0]=4; A.begin(a); A.end(); A.swap();
        asleep=[](){ B.take(4,0); B.swap(); show(); if(screen[0]!=3 || screen[16]) ++errors; };
        show(); CHECK(screen[0]==4 && screen[16]==7);
        break;
    case 52: // a panel that stopped cannot stop the desktop, and head 0 without a picture is not used
        regs[0x610aec/4]=14u<<16; regs[0x610af4/4]=815u<<16; regs[0x610afc/4]=823u<<16;
        tvkBeamStart(reinterpret_cast<const volatile uint8_t *>(regs)); tvkBeam=1;
        regs[0x616340/4]=100; a[0]=3; publish(A,a); CHECK(equal(a) && sleeps==18);
        tvkBeam=0; sleeps=0; a[0]=5; publish(A,a); CHECK(equal(a) && !sleeps);
        break;
    case 53:
        tvkBeamStart(reinterpret_cast<const volatile uint8_t *>(regs)); tvkBeam=1;
        a[0]=3; publish(A,a); CHECK(equal(a) && !sleeps);
        break;
    case 54:
        CHECK(!tvkPanelAnswer(1,0,false) && tvkPanelAnswer(1,0,true));
        CHECK(tvkPanelTrial(0x100000001ull)==kIOReturnBadArgument);
        tvkPipeLevel=1; CHECK(tvkPanelTrial(1)!=0); tvkPipeLevel=2;
        CHECK(!tvkPanelTrial(1));
        CHECK(!tvkPanelAnswer(2,0,false) && !tvkPanelAnswer(1,1,false));
        CHECK(tvkPanelAnswer(1,0,false) && !tvkPanelAnswer(1,0,false));
        CHECK(!tvkPanelTrial(0) && !tvkPanelAnswer(1,0,false));
        CHECK(!tvkPanelTrial(2)); time+=10000000000ull;
        CHECK(!tvkPanelAnswer(2,0,false));
        CHECK(!tvkPanelTrial(2)); tvkInvalidateRows();
        CHECK(!tvkPanelAnswer(2,0,false) && tvkPanelTrial(2)!=0);
        break;
    case 55:
        CHECK(!tvkPanelTrial(2) && tvkPanelAnswer(2,0,false));
        badRead=6; written=0;
        CHECK(copyPicture(&surface)!=0 && !written && equal(a) && !frames.trial);
        a[5]=31; publish(A,a); CHECK(equal(a));
        break;
    case 56:
        // Model the producer's completed linear store, padding and alpha included.
        CHECK(!tvkPanelTrial(1) && tvkPanelAnswer(1,0,false));
        badRead=5;
        for(unsigned y=0;y<height;++y){
            memset(b+y*pitch,y%251,row);
            memset(b+y*pitch+row,77,pitch-row);
        }
        b[(height-1)*pitch+row-1]=211;
        CHECK(!copyPicture(&surface) && equal(b,pitch) && !frames.trial);
        written=0; publish(A,a); CHECK(equal(a) && written==height);
        break;
    case 57:
        for(badRead=1;badRead<=4;++badRead){
            CHECK(!tvkPanelTrial(1) && tvkPanelAnswer(1,0,false));
            written=reads=0;
            CHECK(copyPicture(&surface)!=0 && !written && equal(a) && !frames.trial);
            ++a[9]; publish(A,a); CHECK(equal(a));
        }
        break;
    case 58:
        CHECK(!tvkPanelTrial(1) && tvkPanelAnswer(1,0,false));
        badRead=7; written=reads=0;
        CHECK(copyPicture(&surface)!=0 && !written && equal(a));
        CHECK(!tvkPanelTrial(1)); time+=10000000000ull;
        CHECK(!copyPicture(&surface) && !frames.trial);
        break;
    case 50:
        A.shape(0,0,1280,800); a[0]=3; publish(A,a); CHECK(equal(a));
        B.shape(100,50); B.begin(b); B.end(); B.swap(); show();
        a[0]=5; publish(A,a); CHECK(equal(a));
        break;
    case 37:
        a[799*pitch+5119]=88; A.begin(a,pitch); A.end(); A.swap(); show(); CHECK(equal(a,pitch));
        break;
    }
    CHECK(!errors && !lock);
    return 0;
}


// Independent packed full-copy reference, including the last alpha byte.
static uint8_t reference[size], snapshot[size];
static unsigned seed;
static unsigned draw(){ seed=1664525*seed+1013904223; return seed; }
static void change(){
    if(draw()%5==0){
        unsigned stride=draw()%2 ? pitch : row;
        for(unsigned y=0;y<height;y++) memcpy(a+y*stride,reference+y*row,row);
        for(int i=0;i<11;i++) a[draw()%height*stride+draw()%row]^=uint8_t(draw()>>24);
        for(unsigned y=0;y<height;y++) memcpy(reference+y*row,a+y*stride,row);
        A.begin(a,stride); A.end(); A.swap();
    }else{
        int x=int(draw()%1300)-10,y=int(draw()%820)-10;
        int w=2+draw()%60,h=2+draw()%40;
        memset(b,draw()>>24,4*w*h);
        B.take(x,y,w,h); B.swap();
        for(int j=0;j<h;j++) for(int i=0;i<w;i++)
            if(unsigned(x+i)<1280 && unsigned(y+j)<800)
                memcpy(reference+(y+j)*row+4*(x+i),b+4*(j*w+i),4);
    }
}
static void duringRead(){for(int i=0;i<4;i++) change();}
extern "C" __declspec(dllexport) int randomFrames(unsigned start,int compare){
    seed=start; tvkCompareRows=compare; tvkForward=0;
    memset(screen,99,sizeof screen);
    CHECK(tvkFramesStart());show();
    a[0]=reference[0]=1; publish(A,a);
    for(int step=0;step<500;step++){
        change();
        if(draw()%3==0) continue;
        memcpy(snapshot,reference,row*height);
        if(draw()%4==0) hook=duringRead;
        show();hook=nullptr;
        CHECK(equal(snapshot));
    }
    show();CHECK(equal(reference) && !errors && !lock);
    return 0;
}

extern "C" __declspec(dllexport) int bench(int mode,int rounds,uint64_t *totals){
    tvkForward=0;tvkCompareRows=mode!=3;
    if(!rounds){
        CHECK(tvkFramesStart());show();a[0]=1;publish(A,a);
    }
    between=output=input=calls=0;
    for(int i=0;i<rounds;i++){
        if(mode==5){
            // Swap the next stroke at the first display write of this one.
            b[0]^=1; B.take(100,100,32,32); B.swap();
            hook=[](){ C.take(200,200,32,32); C.swap();};
            show();show();
        }else if(mode==0 || mode==4 || mode==6){
            if(mode==4){ a[71]^=1; publish(A,a); }
            if(mode==6) memset(b,1+i%200,4096); else b[0]^=1;
            B.take(100,100,32,32); B.swap(); show();
        }else{
            if(mode==2 || mode==3) memset(a+row,1+(i%200),row*(height-1));
            a[71]^=1; publish(A,a);
        }
    }
    totals[0]=input;totals[1]=calls;totals[2]=between;totals[3]=output;
    CHECK(!errors && !lock);
    return 0;
}

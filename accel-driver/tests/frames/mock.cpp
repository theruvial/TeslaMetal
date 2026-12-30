#include "Pick.h"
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
       kIOReturnIOError, kIOReturnBusy, kIOFBSystemAperture, kIOMapWriteCombineCache };
enum { row = 5120, height = 800, pitch = 5136, size = pitch * height };
#include "Frame.h"
#include "Rows.h"
#include "Spare.h"

static uint8_t screen[size], a[size], b[size], pool[12*size];
static unsigned used, written, callbacks, reads;
static int failIn, failOut, badRead, failAlloc, taskA, taskB, lock, errors;
static int family;
static void (*hook)(), (*asleep)();
static unsigned regs[0x617000/4], sleeps, beamStep;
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
#define SAYSOME IOLog
#define TAKE_RESULT(r) int r = family
#define PASS_RESULT(r) (void)r
struct TVKBurst {};
bool tvkBurst(TVKBurst *,unsigned) {return false;}
static void checkUnlocked(){if(lock) ++errors;}
void clock_get_uptime(uint64_t *p){*p=++time;}
void absolutetime_to_nanoseconds(uint64_t n,uint64_t *p){*p=n;}
task_t current_task(){return task;}
void task_reference(task_t t){++*t;}
void task_deallocate(task_t t){--*t;}
IOLock *IOLockAlloc(){return &lock;}
void IOLockLock(IOLock *){if(lock++) ++errors;}
void IOLockUnlock(IOLock *){if(--lock) ++errors;}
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
    uint64_t getLength(){return size;}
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
struct IODeviceMemory{
    IODeviceMemory *getApertureRange(int){return this;}
    IOMemoryDescriptor *map(int){return &frame;}
    void release(){}
} *tvkScreen;
struct IOSurface {
    unsigned getWidth(){return 1280;}
    unsigned getHeight(){return height;}
    unsigned getBytesPerRow(){return badRead==5 ? pitch : row;}
    unsigned getPixelFormat(){return TVK_BGRA;}
    unsigned getSurfaceID(){return 3;}
    IOMemoryDescriptor *getMemoryDescriptor(){return &frame;}
} surface;

class IOAccelResource2;
static bool offer;
static unsigned lookups;
struct OSObject {void release(){}};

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
extern "C" __declspec(dllexport) int test(int which){
    memset(screen,99,size);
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
    } else if(which==3){ // short transaction and mutation cannot change one screen byte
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
    memset(screen,99,size);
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

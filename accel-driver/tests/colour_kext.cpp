// Host checks of kext/Colour.inc: it writes nothing unless the screen's registers are open and the chip driver says it
// allows the table, and it gives up after the screen refuses once. Returns 0, or the line that failed.
#include <stdint.h>
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static void IOLog(const char *, ...) {}
typedef int IOReturn;
typedef void *thread_call_param_t;
typedef void (*thread_call_fn)(thread_call_param_t, thread_call_param_t);
struct Call { thread_call_fn fn; int entered; };
typedef Call *thread_call_t;
static Call call;
static thread_call_t thread_call_allocate(thread_call_fn f, void *) { call.fn = f; return &call; }
static void thread_call_enter(thread_call_t c) { ++c->entered; }
struct IOLock { int held; };
static IOLock locks[2];
static int lockCount, broken;
static IOLock *IOLockAlloc() { return &locks[lockCount++]; }
static void IOLockLock(IOLock *l) { if (l->held++) ++broken; }
static void IOLockUnlock(IOLock *l) { if (!l->held--) ++broken; }
static IOLock *flipLock;
static void IODelay(unsigned) {}
enum { kMicrosecondScale = 1000 };
static unsigned delayed;
static void clock_interval_to_deadline(uint32_t, uint32_t, uint64_t *when) { *when = 0; }
template<class Call> static void thread_call_enter_delayed(Call, uint64_t) { ++delayed; }
enum { kIOMapWriteCombineCache = 4 };
static uint16_t memory[2][0x800];
static int maps;
struct IOMemoryMap { void *at; uintptr_t getVirtualAddress() { return reinterpret_cast<uintptr_t>(at); } void release() { --maps; } };
struct TVKFlip {
    enum : uint32_t { Control = 0x610300, Pending = 1u << 31 };
    bool bar, refuse;
    uint32_t sent, lut, at, memoryName, control = 0x10080;
    uint32_t rd(uint32_t a) { return a == Control ? control : a == 0x610a28 ? lut : a == 0x610c60 ? memoryName : 0; }
    void wr(uint32_t a, uint32_t v) { if (a == Control) control = v; }
    bool send(uint32_t m, uint32_t v) {
        if (refuse) return false;
        if (!flipLock->held) ++broken; // the register pair is shared with the picture switches
        ++sent;
        if (m == 0x840) lut = v; // the stand-in takes a method at once
        if (m == 0x844) at = v;
        if (m == 0x85c) memoryName = v;
        return true;
    }
    void state(const char *) {}
    void attend() {}
    bool waking = false;
    bool busy() { return waking; }
    void park(uint32_t old) { wr(Control, old & ~Pending); }
    static IOMemoryMap *stolen(uint32_t a, uint32_t, bool, uint32_t) {
        static IOMemoryMap m;
        m.at = memory[(a - 0x2900000) / 0x1000];
        ++maps;
        return &m;
    }
};
static TVKFlip screenSwitch;
struct OSObject { bool retained = false; };
static OSObject yes, *const kOSBooleanTrue = &yes;
static OSObject *flag;
struct IOService : OSObject {
    OSObject *getProperty(const char *) { return flag; }
    static struct OSDictionary *serviceMatching(const char *);
    static struct OSIterator *getMatchingServices(struct OSDictionary *);
};
static IOService chip;
struct OSDictionary { void release() const {} };
struct OSIterator { OSObject *getNextObject() { return &chip; } void release() const {} };
static OSDictionary dictionary;
static OSIterator iterator;
OSDictionary *IOService::serviceMatching(const char *) { return &dictionary; }
OSIterator *IOService::getMatchingServices(OSDictionary *) { return &iterator; }
#define OSDynamicCast(T, x) static_cast<T *>(x)
struct OSSymbol { static OSSymbol *withCString(const char *); void release() const {} };
static OSSymbol symbol;
OSSymbol *OSSymbol::withCString(const char *) { return &symbol; }
static void (*sink)(const uint16_t *);
struct IOFramebuffer {
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *a, void *, void *, void *) {
        sink = reinterpret_cast<void (*)(const uint16_t *)>(a);
        return 0;
    }
};
extern "C" void *memcpy(void *to, const void *from, unsigned long long n) {
    for (unsigned long long i = 0; i < n; ++i) static_cast<volatile char *>(to)[i] = static_cast<const char *>(from)[i];
    return to;
}
#include "Colour.inc"

extern "C" __declspec(dllexport) int check() {
    static IOFramebuffer screen;
    static IOLock flips;
    static uint16_t table[TVK_LUT_WORDS];
    table[1020] = 16376;
    table[1022] = 8184;
    colourConnect(&screen, true);
    CHECK(!sink); // the screen's registers are not open
    screenSwitch.bar = true;
    flipLock = &flips;
    colourConnect(&screen, false);
    call.fn(nullptr, nullptr);
    CHECK(!screenSwitch.sent); // with no table ever written, nothing is
    colourConnect(&screen, true);
    CHECK(!sink); // an older chip driver would refuse the chip
    flag = &yes;
    colourConnect(&screen, true);
    CHECK(sink);
    sink(table);
    call.fn(nullptr, nullptr);
    CHECK(screenSwitch.lut == 0xc0000000u && screenSwitch.memoryName == 0x636f7265 && screenSwitch.at == 0x29010);
    CHECK(memory[1][1022] == 8184 && screenSwitch.control == 0x10080 && !maps);
    sink(table);
    call.fn(nullptr, nullptr);
    CHECK(screenSwitch.at == 0x29000 && memory[0][1022] == 8184); // the other place
    colourConnect(&screen, false);
    CHECK(!sink);
    call.fn(nullptr, nullptr);
    CHECK(!screenSwitch.lut && !screenSwitch.memoryName); // off with the desktop
    colourConnect(&screen, true);
    // while_the_chip_driver_brings_the_screen_back_nothing_is_sent_and_nothing_is_given_up
    const uint32_t earlier = screenSwitch.sent;
    screenSwitch.waking = true;
    colourWork(nullptr, nullptr);
    CHECK(screenSwitch.sent == earlier && delayed == 1);
    screenSwitch.waking = false;
    screenSwitch.refuse = true;
    sink(table);
    call.fn(nullptr, nullptr);
    screenSwitch.refuse = false;
    const uint32_t sent = screenSwitch.sent;
    sink(table);
    call.fn(nullptr, nullptr);
    CHECK(screenSwitch.sent == sent && !broken && !flips.held);
    return 0;
}

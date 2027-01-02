// SPDX-License-Identifier: GPL-3.0-only
// Runs kext/Direct.inc and TVKBootWay.h on the PC, on a clock that only IOSleep moves. Built by test_boot.py.
using uint8_t = unsigned char; using uint32_t = unsigned; using uint64_t = unsigned long long; using size_t = decltype(sizeof 0);
extern "C" void *memset(void *p, int v, size_t n) { for (volatile char *q = (char *)p; n--;) *q++ = (char)v; return p; }
#define EXPORT extern "C" __declspec(dllexport)
static char events[4096]; static unsigned at;
static void say(const char *t) { while (*t && at < sizeof events - 1) events[at++] = *t++; events[at] = 0; }
static void sayNumber(int n) { if (n > 9) sayNumber(n / 10); char c[] = {char('0' + n % 10), 0}; say(c); }
#define IOLog(...) ((void)0)

static uint64_t now;
static int bootArg, scriptArg, offArg, screenArg = 1;
static bool same(const char *a, const char *b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
static bool PE_parse_boot_argn(const char *k, void *v, size_t) {
    *(int *)v = same(k, "tvkboot") ? bootArg : same(k, "tvkscript") ? scriptArg : same(k, "tvkoff") ? offArg : same(k, "tvkscreen") ? screenArg : 0;
    return true;
}
static int argument(const char *k) { int v = 0; PE_parse_boot_argn(k, &v, 4); return v; }

struct OSObject { void release() {} void retain() {} };
#define OSDynamicCast(T, p) static_cast<T *>(p)
struct OSData : OSObject { unsigned char b; static OSData *withBytes(const void *p, unsigned); const void *getBytesNoCopy() { return &b; } unsigned getLength() { return 1; } };
struct OSString : OSObject { static OSString *withCString(const char *); };
struct OSNumber : OSObject { unsigned v; unsigned unsigned32BitValue() { return v; } };
struct OSDictionary : OSObject { const char *name; };
static OSData made, stored; static OSString text; static OSNumber said;
OSData *OSData::withBytes(const void *p, unsigned) { made.b = *(const unsigned char *)p; return &made; }
OSString *OSString::withCString(const char *) { return &text; }
static int nvram = -1, answer = -1; static bool noNvram, deafNvram;
enum { gIODTPlane, gIOServicePlane };
struct IORegistryEntry : OSObject {
    int kind = 0; // 1 NVRAM, 2 the root, 3 the resources
    IORegistryEntry *parent = nullptr;
    static IORegistryEntry *fromPath(const char *, int); static IORegistryEntry *getRegistryRoot();
    IORegistryEntry *getParentEntry(int) { return parent; }
    OSObject *copyProperty(const char *name) {
        if (kind == 1) { if (nvram < 0) return nullptr; stored.b = (unsigned char)nvram; return &stored; }
        if (kind == 2) { if (answer < 0) return nullptr; said.v = answer; return &said; }
        return same(name, "IONVRAM") ? &text : nullptr;
    }
    bool setProperty(const char *name, OSObject *v) {
        if (same(name, "IONVRAM-SYNCNOW-PROPERTY")) { say("sync "); return true; }
        if (!same(name, "tvk-boot-starts")) { say("FOREIGN "); return false; }
        say("bad="); sayNumber(((OSData *)v)->b); say(" ");
        if (!deafNvram) nvram = ((OSData *)v)->b;
        return true;
    }
    bool setProperty(const char *, uint64_t v, unsigned) { answer = (int)v; return true; }
};
static IORegistryEntry options, root;
IORegistryEntry *IORegistryEntry::fromPath(const char *, int) { say("nvram "); options.kind = 1; return noNvram ? nullptr : &options; }
IORegistryEntry *IORegistryEntry::getRegistryRoot() { root.kind = 2; return &root; }
struct OSIterator : OSObject { OSObject *next; OSObject *getNextObject() { auto n = next; next = nullptr; return n; } };
struct IOService : IORegistryEntry {
    static OSDictionary *serviceMatching(const char *); static OSIterator *getMatchingServices(OSDictionary *); static IOService *getResourceService();
};
static IOService resources, cardThere, nub, service; static OSDictionary wantedNow; static OSIterator foundNow;
static uint64_t framebufferAt, gpuAt, askedAt; // seconds after which each is there
IOService *IOService::getResourceService() { return &resources; }
OSDictionary *IOService::serviceMatching(const char *name) { wantedNow.name = name; return &wantedNow; }
OSIterator *IOService::getMatchingServices(OSDictionary *d) {
    nub.parent = &cardThere; service.parent = &nub;
    foundNow.next = now >= (same(d->name, "NVDA") ? framebufferAt : gpuAt) ? &service : nullptr;
    return &foundNow;
}

enum { KERN_SUCCESS, kIOReturnSuccess = 0, kIOReturnError, kIOReturnUnsupported }; using IOReturn = int;
struct IOLock { bool held; }; static IOLock lockThere;
static IOLock *IOLockAlloc() { return &lockThere; }
static void IOLockLock(IOLock *l) { if (l->held) __builtin_trap(); l->held = true; }
static void IOLockUnlock(IOLock *l) { if (!l->held) __builtin_trap(); l->held = false; }
static void IOSleep(unsigned ms);
static void clock_get_uptime(uint64_t *t) { *t = now; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *n) { *n = t; }
enum { kSecondScale = 1000000000 };
static void clock_interval_to_deadline(unsigned n, unsigned s, uint64_t *t) { *t = now + (uint64_t)n * s; }
using thread_call_param_t = void *;
struct Call { void (*f)(void *, void *); void *a; uint64_t when; }; using thread_call_t = Call *;
static Call calls[3]; static unsigned callCount;
static thread_call_t thread_call_allocate(void (*f)(void *, void *), void *a) { calls[callCount] = {f, a, 0}; return &calls[callCount++]; }
// A `when` of 0 is a call that is not queued. Both answer as xnu does: whether it was.
static bool thread_call_enter_delayed(thread_call_t c, uint64_t when) { const bool was = c->when; c->when = when; return was; }
static bool thread_call_cancel(thread_call_t c) { const bool was = c->when; c->when = 0; return was; }
#include "screen/Flight.h"
using thread_t = void *; using wait_result_t = int;
static void (*threadBody)(void *, wait_result_t); static void *threadArg;
static int kernel_thread_start(void (*f)(void *, wait_result_t), void *a, thread_t *) { threadBody = f; threadArg = a; return 0; }
static void thread_deallocate(thread_t) {} static thread_t current_thread() { return nullptr; } static int thread_terminate(thread_t) { return 0; }
static int self, dead; static int proc_selfpid() { return self; }
using proc_t = int *; static proc_t proc_find(int pid) { return pid == dead ? nullptr : &self; } static int proc_rele(proc_t) { return 0; }
static int snprintf(char *out, size_t, const char *, const char *why) { // "fell back: %s, desktop off"
    const char *parts[] = {"fell back: ", why, ", desktop off"};
    for (auto p : parts) while (*p) *out++ = *p++;
    *out = 0; return 0;
}

static int tvkPipeLevel, tvkDirect, screenThere, *tvkScreen;
static void tvkPointerConnect(bool on) { say(on ? "pointer+ " : "pointer- "); }
static int tvkPresentOff() { say("presentoff "); return 0; }
struct Machine { unsigned count; unsigned getFramebufferCount() { return count; } };
struct TVKDisplay : Machine { bool wasAsked() { return now >= askedAt; } };
static int connectAnswer; static unsigned pipes;
static char property[160];

#include "kext/TVKBootWay.h"
class TVKAccel {
public:
    int desktop = 0; Machine *machine; IOService *card = &cardThere; TVKDisplay display;
    void retain() {} void release() {}
    void setProperty(const char *name, const char *v) { if (same(name, "TVKBoot")) { char *o = property; while ((*o++ = *v++)) {} } }
    void setProperty(const char *name, bool on) { if (same(name, "TVKBootCounted") && !on) say("uncounted "); if (same(name, "TVKBootGood")) say("good "); }
    int connectScreen() { say("connect "); display.count = pipes; tvkScreen = pipes ? &screenThere : nullptr; return connectAnswer; }
    int switchBeam(bool) { say("beam "); return 0; }
#include "kext/Direct.inc"
};
alignas(16) static char place[sizeof(TVKAccel)]; struct Here {};
void *operator new(size_t, void *p, Here) noexcept { return p; }
static TVKAccel *a; static uint64_t threadAt; static bool threadRan;
static void IOSleep(unsigned ms) {
    now += ms * 1000000ull;
    if (now > 100000000000ull) { say("HUNG "); a->bootState = TVKAccel::Failed; } // so that a wait without an end fails a test
    if (threadBody && !threadRan && threadAt && now >= threadAt) { threadRan = true; threadBody(threadArg, 0); }
}

EXPORT void reset(int boot, int script, int off, int bad) { // another boot
    bootArg = boot; scriptArg = script; offArg = off; nvram = bad; answer = -1; screenArg = 1; noNvram = deafNvram = false;
    now = 1000000000; framebufferAt = gpuAt = askedAt = 0; connectAnswer = 0; pipes = 1; threadAt = 0; threadRan = false; threadBody = nullptr;
    tvkPipeLevel = 2; tvkDirect = 0; tvkScreen = nullptr; callCount = 0; dead = 0; at = 0; events[0] = property[0] = 0; lockThere.held = false;
    a = new (place, Here{}) TVKAccel; a->machine = &a->display;
}
EXPORT void world(int fb, int gpu, int asked, int pipeCount, int answers, int screen) { // seconds, -1 never
    framebufferAt = fb < 0 ? ~0ull : fb * 1000000000ull; gpuAt = gpu < 0 ? ~0ull : gpu * 1000000000ull;
    askedAt = asked < 0 ? ~0ull : asked * 1000000000ull; pipes = pipeCount; connectAnswer = answers; screenArg = screen;
}
EXPORT void nvramIs(int gone, int deaf) { noNvram = gone; deafNvram = deaf; }
EXPORT int begin(int metal, int pipe) { tvkPipeLevel = pipe; a->bootPrepare(metal); a->bootBegin(); return threadBody != nullptr; }
EXPORT void thread() { if (threadBody && !threadRan) { threadRan = true; threadBody(threadArg, 0); } }
EXPORT int rules() { return a->bootRules(); }
EXPORT void threadAfter(int seconds) { threadAt = now + seconds * 1000000000ull; }
// What newUserClient does for WindowServer. The answer is whether it gets a client.
EXPORT int server(int pid) { self = pid; a->bootWait(); a->bootServer(pid); if (!a->desktop) return 0; a->bootServed(pid); return 1; }
EXPORT void wait(int seconds) {
    const uint64_t end = now + seconds * 1000000000ull;
    for (auto &c : calls) if (&c < calls + callCount && c.when && c.when <= end) { now = c.when; c.when = 0; c.f(c.a, nullptr); }
    now = end;
}
EXPORT void dies(int pid) { dead = pid; }
EXPORT void byHand(int on) { a->desktop = on; }
EXPORT void stopping() { a->bootStop(); }
// What TVKAccel::stop does with the three timers. 1: none was left due or running.
EXPORT int stopTimers() {
    const bool good = a->goodFlight.finish(a->goodCall), sync = a->syncFlight.finish(a->syncCall),
               undo = a->undoFlight.finish(a->undoCall);
    return good && sync && undo;
}
EXPORT int count() { return nvram; }
EXPORT int noSleep() { return tvkDirect; }
EXPORT int ms() { return int(now / 1000000); }
EXPORT const char *log() { return events; }
EXPORT const char *said_() { return property; }
EXPORT int way(int boot, int script, int off, unsigned bad) { return tvkBootWay(boot, script, off, bad); }
EXPORT int decide() { return tvkBootDecide(); }
EXPORT void raised(int bad) { nvram = bad; }
EXPORT unsigned readBad(const void *p, unsigned n) { return tvkBadRead(p, n); }
EXPORT int raise(unsigned bad) { return tvkBadRaise(bad); }
EXPORT int goodAt(int pid, unsigned seconds) { TVKLoop l = {}; tvkLoopSaw(&l, 88, 5); return tvkGoodStart(&l, pid, 5 + seconds * 1000000000ull); }

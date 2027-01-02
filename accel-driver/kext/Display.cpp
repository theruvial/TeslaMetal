// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Copies WindowServer's finished frames onto the picture the firmware set up.
// The CPU path is the default. Present.inc coordinates optional TVKGPU copies.
// Adapted from NullMoth Systems' NVDisplayPipe::performTransaction
// (nvrm-accel.cpp:1491 at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <sys/systm.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include "Display.h"
#include "Pointer.h"
#include "Frame.h"
#include "Rows.h"
#include "Pick.h"
#include "Strokes.h"
#include "Beam.h"
#include "Fallback.h"

int tvkPipeLevel = 0;
int tvkConnected = 0;
IOFramebuffer *tvkScreen = nullptr;

void tvkStep(const char *what) {
    static unsigned step;
    IOLog("TVKAccel step %u: %s\n", __atomic_add_fetch(&step, 1u, __ATOMIC_RELAXED), what);
    if (!tvkDirect) IOSleep(300);
}

bool tvkBurst(TVKBurst *b, unsigned most) {
    uint64_t now, gone;
    clock_get_uptime(&now);
    const auto since = __atomic_load_n(&b->since, __ATOMIC_RELAXED);
    absolutetime_to_nanoseconds(now - since, &gone);
    if (!since || gone > 5000000000ull) { // two threads may both reset: a line more, no harm
        __atomic_store_n(&b->since, now, __ATOMIC_RELAXED);
        __atomic_store_n(&b->said, 0u, __ATOMIC_RELAXED);
    }
    return __atomic_fetch_add(&b->said, 1u, __ATOMIC_RELAXED) < most;
}

// Exported by the IOSurface and IOAcceleratorFamily2 kexts with no public kernel
// header. Declarations as in NullMoth's nvrm-accel.cpp:1406 and 1416.
class IOSurface {
public:
    IOMemoryDescriptor *getMemoryDescriptor() const;
    unsigned long long getWidth() const;
    unsigned long long getHeight() const;
    unsigned long long getBytesPerRow() const;
    unsigned int getPixelFormat() const;
    unsigned int getSurfaceID() const;
};
class IOAccelDisplayPipeTransaction2 {
public:
    IOSurface *getPlaneIOSurface(unsigned int, unsigned int) const;
    OSObject *getPlaneResource(unsigned int, unsigned int) const;
};

// Transactions arrive with every frame, so each place logs only its first few.
// Counted per place: WindowServer's restarts used up one shared count (run 45).
#define PIPELOG(fmt, ...) do { static unsigned said; \
    if (__atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 12) \
        IOLog("TVKAccel pipe %u: " fmt "\n", index, ##__VA_ARGS__); } while (0)

// The window onto the firmware's picture, made once and kept until restart.
static IOMemoryMap *picture;

#define SCREENLOG(fmt, ...) do { static unsigned said; \
    if (__atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 8) \
        IOLog("TVKAccel screen: " fmt "\n", ##__VA_ARGS__); } while (0)

// Asked once: outside its own lock Apple's framebuffer driver logs a warning with
// a backtrace for each question (run 55, five lines a second), and we never change
// the boot display's mode.
// Never call this inside the family's calls: they hold the accelerator's lock and the framebuffer takes its own.
static bool screenInfo(IOPixelInformation *out) {
    static IOPixelInformation kept;
    static bool known;
    if (!__atomic_load_n(&known, __ATOMIC_ACQUIRE)) {
        IODisplayModeID mode = 0;
        IOIndex depth = 0;
        IOPixelInformation info;
        bzero(&info, sizeof info);
        if (!tvkScreen || tvkScreen->getCurrentDisplayMode(&mode, &depth) != kIOReturnSuccess ||
            tvkScreen->getPixelInformation(mode, depth, kIOFBSystemAperture, &info) != kIOReturnSuccess) return false;
        kept = info;
        __atomic_store_n(&known, true, __ATOMIC_RELEASE);
    }
    *out = kept;
    return true;
}

bool tvkCompareRows;
static IOReturn mapScreen() {
    if (!picture) {
        IODeviceMemory *aperture = tvkScreen->getApertureRange(kIOFBSystemAperture);
        if (aperture) {
            picture = aperture->map(kIOMapWriteCombineCache);
            aperture->release();
        }
        if (!picture) {
            SCREENLOG("screen memory would not map");
            return kIOReturnNoMemory;
        }
    }
    return kIOReturnSuccess;
}

// A slot may be held by scanout history, the worker, a fill, or a
// producer. Two additional slots let two surfaces wait for their own swaps.
// Allocate lazily, keep through boot. Never wait for a slot under family locks.
enum { TVK_W = 1280, TVK_H = 800, TVK_ROW = 4 * TVK_W, TVK_SIZE = TVK_ROW * TVK_H, TVK_SLOTS = 5 };
struct TVKSlot {
    uint8_t *pixels;
    uint64_t source;
    unsigned fills;
    bool writing, pending;
    TVKDamage missing;
};
static struct {
    IOLock *lock;
    thread_call_t worker;
    task_t owner; // retained owner; fallback holds its own temporary reference
    uint64_t epoch, next, history, displayedHistory;
    uint64_t swaps; // locked pictures and strokes taken so far: a late copy (laterWork) is older than any after its answer
    TVKSlot slots[TVK_SLOTS];
    TVKDamage unpainted, outgoing;
    // Only strokes after a matching full lock need replay at its swap.
    TVKDamage replay;
    uint32_t mask[TVK_H][TVK_W / 32];
    uint64_t drawing;
    unsigned strokeBytes;
    int latest = -1, reading = -1, displayed = -1;
    unsigned trial; // 1 pipe, 2 machine. Protected by frames.lock.
    bool answered;
    uint64_t armed;
    bool edited; // displayed slot contains newer strokes than the aperture
    bool waiting; // a worker is waiting for the beam and will take the newest picture itself
    bool busy, again, mapped, locked; // locked disables search until the next owner
    IOPixelInformation info;
} frames;

// tvkscan=1: answer the framebuffer question. Cleared for the rest of the boot by scanOff.
int tvkScan;
IOService *tvkScanService; // carries the property the plug-in reads
static TVKFallback scanState; // under frames.lock
static thread_call_t scanTimer;
static inline bool scanning() { return __atomic_load_n(&tvkScan, __ATOMIC_ACQUIRE) != 0; }
static uint64_t nanoseconds() {
    uint64_t now, ns;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &ns);
    return ns;
}

// ---- the mouse pointer (Pointer.h) ----
// panelLock: whoever writes the panel, and the copy of what lies there without the pointer. imageLock: the pointer's
// image. spot: its place, set from macOS's pointer code, which must not wait. Taken in that order.
static IOLock *panelLock, *imageLock;
static IOSimpleLock *spot;
static thread_call_t pointerCall;
static uint8_t *shown;
static bool shownValid;
static TVKPart pointerDrawn;
static uint32_t *pointerPixels, pointerSeen, pointerImages; // images counted under imageLock, seen under panelLock
static TVKPointerView pointerNow;

static TVKPointerView pointerView() { // imageLock held
    const auto was = IOSimpleLockLockDisableInterrupt(spot);
    TVKPointerView v = pointerNow;
    IOSimpleLockUnlockEnableInterrupt(spot, was);
    return v;
}
static bool pointerReady; // all or nothing, kept until a restart
#include "Present.inc"
static void paintPart(const TVKPart &r, const TVKPointerView &v) { // panelLock and imageLock held
    static uint32_t line[TVK_W];
    const auto dst = reinterpret_cast<uint8_t *>(picture->getVirtualAddress());
    if (r.empty()) return;
    const size_t bytes = size_t(r.r - r.l) * 4;
    for (int y = r.t; y < r.b; ++y) {
        __builtin_memcpy(line, shown + y * TVK_ROW + r.l * 4, bytes);
        tvkPointerRow(line, y, r.l, r.r, v);
        __builtin_memcpy(dst + y * frames.info.bytesPerRow + r.l * 4, line, bytes);
    }
}
static void pointerPaint(thread_call_param_t, thread_call_param_t) {
    IOLockLock(panelLock);
    if (away) placePointer(false);
    else if (shownValid) {
        IOLockLock(imageLock);
        const TVKPointerView v = pointerView();
        const TVKPart now = tvkPointerRect(v, TVK_W, TVK_H), old = pointerDrawn;
        if (!now.same(old) || pointerSeen != pointerImages) {
            if (now.meets(old)) paintPart(tvkUnion(now, old), v);
            else { paintPart(now, v); paintPart(old, v); } // the new one first, so it is never missing
            pointerDrawn = now;
            pointerSeen = pointerImages;
        }
        IOLockUnlock(imageLock);
    }
    IOLockUnlock(panelLock);
}
static void pointerImage(const uint32_t *pixels, unsigned w, unsigned h) {
    const bool ok = pixels && w && h && w <= TVK_POINTER && h <= TVK_POINTER;
    IOLockLock(imageLock);
    if (ok) __builtin_memcpy(pointerPixels, pixels, size_t(w) * h * 4);
    const auto was = IOSimpleLockLockDisableInterrupt(spot);
    pointerNow.pixels = ok ? pointerPixels : nullptr;
    pointerNow.w = ok ? int(w) : 0;
    pointerNow.h = ok ? int(h) : 0;
    IOSimpleLockUnlockEnableInterrupt(spot, was);
    ++pointerImages;
    IOLockUnlock(imageLock);
    thread_call_enter(pointerCall);
}
static void pointerMove(int x, int y, bool visible) {
    const auto was = IOSimpleLockLockDisableInterrupt(spot);
    pointerNow.x = x;
    pointerNow.y = y;
    pointerNow.visible = visible;
    IOSimpleLockUnlockEnableInterrupt(spot, was);
    thread_call_enter(pointerCall);
}
static void pointerStart() {
    if (pointerReady) return;
    panelLock = IOLockAlloc();
    imageLock = IOLockAlloc();
    spot = IOSimpleLockAlloc();
    pointerCall = thread_call_allocate(pointerPaint, nullptr);
    pointerPixels = static_cast<uint32_t *>(IOMalloc(TVK_POINTER * TVK_POINTER * 4));
    shown = static_cast<uint8_t *>(IOMalloc(TVK_SIZE + TVK_ROW));
    pointerReady = panelLock && imageLock && spot && pointerCall && pointerPixels && shown;
    IOLog("TVKAccel pointer: %s\n", pointerReady ? "ready" : "no memory for it");
}
// ---- the panel's light (Panel.inc) ----
static bool laterIdle();
#include "Panel.inc"
#include "Colour.inc"
// With the desktop on the processor again, macOS draws the pointer itself.
void tvkPointerConnect(bool on) {
    static TVKPointerSink sink = { pointerImage, pointerMove };
    if (!tvkScreen) return;
    const OSSymbol *name = OSSymbol::withCString("TVKPointerSink");
    if (!name) return;
    const IOReturn r = tvkScreen->callPlatformFunction(name, false, on && pointerReady ? &sink : nullptr, nullptr, nullptr, nullptr);
    name->release();
    IOLog("TVKAccel pointer: ours %d (0x%x)\n", on && pointerReady, r);
    colourConnect(tvkScreen, on);
    // The same for the panel's light. An older screen driver answers "unsupported", and the light then stays on.
    if (!panelCall) panelCall = thread_call_allocate(panelWork, nullptr);
    const OSSymbol *light = OSSymbol::withCString("TVKPanelPower");
    if (!light) return;
    if (!on) tvkPanelPower(true); // nobody could turn it on again later
    // Only with the display registers open (tvkflip=1). Without them panelWork writes nothing: the light was
    // taken over and then never switched, and the slider moved with no effect (review 2027-01-01).
    const bool can = on && panelCall && screenSwitch.bar;
    const IOReturn p = tvkScreen->callPlatformFunction(light, false, can ? reinterpret_cast<void *>(&tvkPanelPower) : nullptr, nullptr, nullptr, nullptr);
    light->release();
    // And its brightness (2026-12-31). A screen driver without tvkbright=1 answers "unsupported".
    if (const OSSymbol *level = OSSymbol::withCString("TVKPanelLevel")) {
        tvkScreen->callPlatformFunction(level, false, can ? reinterpret_cast<void *>(&tvkPanelBrightness) : nullptr,
                                        nullptr, nullptr, nullptr);
        level->release();
    }
    IOLog("TVKAccel panel: light follows macOS %d (0x%x)\n", can, p);
}
// The processor's own picture is going to the panel: there is no clean copy to repaint the pointer from.
static void panelTaken() {
    if (!pointerReady) return;
    IOLockLock(panelLock);
    shownValid = false;
    IOLockUnlock(panelLock);
}

static void showWorker(thread_call_param_t, thread_call_param_t);
static void scanTimeout(thread_call_param_t, thread_call_param_t);
bool tvkFramesStart() {
    if (tvkPipeLevel != 2) return true;
    pointerStart();
    tvkStartReady();
    if (!frames.lock) frames.lock = IOLockAlloc();
    if (!frames.worker) frames.worker = thread_call_allocate(showWorker, nullptr);
    if (scanning() && !scanTimer) scanTimer = thread_call_allocate(scanTimeout, nullptr);
    if (scanning() && !scanTimer) __atomic_store_n(&tvkScan, 0, __ATOMIC_RELEASE); // no fallback, no experiment
    return frames.lock && frames.worker;
}

// A probe may change just one answer on the boot head. Do not leave
// an unconsumed request around for a future login or mode change.
static bool trialExpired() {
    uint64_t now, elapsed;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now - frames.armed, &elapsed);
    return elapsed >= 10000000000ull; // ten seconds to exercise one query
}
static bool trialReady() {
    return frames.locked && frames.displayed >= 0 && !frames.busy && !frames.waiting && !frames.again &&
           frames.displayedHistory == frames.history && frames.mapped;
}
IOReturn tvkPanelTrial(uint64_t which) {
    if (which > 2) return kIOReturnBadArgument;
    if (!frames.lock || tvkPipeLevel != 2 || !tvkLive()) return kIOReturnNotReady;
    IOLockLock(frames.lock);
    const bool ok = !which || trialReady();
    if (ok) {
        frames.trial = unsigned(which);
        frames.answered = false;
        clock_get_uptime(&frames.armed);
    }
    IOLockUnlock(frames.lock);
    IOLog("TVKAccel panel trial %u accepted %d\n", unsigned(which), ok);
    return ok ? kIOReturnSuccess : kIOReturnNotReady;
}

bool tvkPanelAnswer(unsigned which, unsigned index, bool base) {
    if (index || !frames.lock || tvkPipeLevel != 2 || !tvkLive()) return base;
    if (__atomic_load_n(&tvkScan, __ATOMIC_ACQUIRE) == 2) return true; // tvkscan=2: the screen's resource is given, so its mode is ours
    IOLockLock(frames.lock);
    bool probe = frames.trial == which && !frames.answered;
    if (probe) {
        if (trialExpired() || !trialReady()) frames.trial = 0;
        else frames.answered = true;
    }
    const bool use = probe && frames.answered;
    IOLockUnlock(frames.lock);
    if (probe) IOLog("TVKAccel panel query %u base %d used %d\n", which, base, use);
    return base || use;
}

static void scanArm() {
    uint64_t deadline;
    clock_interval_to_deadline(20, kSecondScale, &deadline);
    thread_call_enter_delayed(scanTimer, deadline);
}
// Back to today's behaviour, once, for the rest of the boot. The answer already given can't be taken back:
// the next WindowServer asks again and gets none. The newest locked picture is painted again now.
static void scanOff(const char *why) {
    if (!__atomic_exchange_n(&tvkScan, 0, __ATOMIC_ACQ_REL)) return;
    tvkPresentOff();
    IOLog("TVKAccel scan: OFF, %s. The old way until the next restart\n", why);
    if (tvkScanService) tvkScanService->removeProperty("TVKPanelStore");
    IOLockLock(frames.lock);
    ++frames.history;
    if (frames.latest >= 0 && !tvkPresentMode) frames.again = true;
    IOLockUnlock(frames.lock);
    thread_call_enter(frames.worker);
}
// A picture is on its way to the panel, or one failed to get there.
static void scanOwes() {
    if (!scanning()) return;
    IOLockLock(frames.lock);
    const bool first = !scanState.owed;
    if (first) scanState.owed = nanoseconds();
    IOLockUnlock(frames.lock);
    if (first) scanArm();
}
static void scanPaid() {
    IOLockLock(frames.lock);
    scanState.owed = 0;
    IOLockUnlock(frames.lock);
}
static void scanTimeout(thread_call_param_t, thread_call_param_t) {
    IOLockLock(frames.lock);
    const bool late = tvkOverdue(scanState, nanoseconds()), owed = scanState.owed != 0;
    IOLockUnlock(frames.lock);
    if (late) scanOff("no picture copied in 20 s");
    else if (owed) scanArm(); // paid and owed again since this call was set
}
void tvkScanServer(int pid) {
    if (!scanning() || !frames.lock) return;
    IOLockLock(frames.lock);
    const bool fresh = pid != scanState.pid[0];
    const bool twice = tvkServerStarted(scanState, pid, nanoseconds());
    IOLockUnlock(frames.lock);
    if (fresh) IOLog("TVKAccel scan: WindowServer %d is here\n", pid);
    if (twice) scanOff("WindowServer restarted twice within a minute");
}

// The aperture still belongs to the fixed boot mode. A mode notification
// makes the next swap repaint, including when a write is still in flight.
void tvkInvalidateRows() {
    if (!frames.lock) return;
    IOLockLock(frames.lock);
    frames.trial = 0;
    ++frames.history;
    IOLockUnlock(frames.lock);
}

static bool belongs(const TVKCapture &c) {
    return c.source && c.epoch == frames.epoch && frames.owner == current_task();
}

static void dropped(const char *reason) {
    static unsigned count;
    const unsigned n = __atomic_add_fetch(&count, 1u, __ATOMIC_RELAXED);
    if (n <= 16 || !(n % 64)) IOLog("TVKAccel frame drops %u last %s\n", n, reason);
}

// Matching surface only. The fill is a reader too. Pin across every copyout.
int tvkForward = 1;
int tvkTrace;
// One optional diagnostic snapshot. traceSource pairs the two log lines.
// A nested or overlapping lock must never borrow another surface's sample.
static uint8_t *traced;
static uint64_t traceSource;
static bool traceBusy;
struct TVKChange { unsigned pixels, left, top, right, bottom; };
static TVKChange difference(const uint8_t *a, const uint8_t *b) {
    TVKChange c = { 0, TVK_W, TVK_H, 0, 0 };
    for (unsigned y = 0; y < TVK_H; ++y) {
        auto p = reinterpret_cast<const uint32_t *>(a + y * TVK_ROW), q = reinterpret_cast<const uint32_t *>(b + y * TVK_ROW);
        if (tvkSameRow(a + y * TVK_ROW, b + y * TVK_ROW, TVK_ROW)) continue;
        for (unsigned x = 0; x < TVK_W; ++x) {
            if (!((p[x] ^ q[x]) & 0xffffff)) continue;
            ++c.pixels;
            if (x < c.left) c.left = x;
            if (x > c.right) c.right = x;
            if (y < c.top) c.top = y;
            c.bottom = y;
        }
    }
    return c;
}
static bool takeRows(uint64_t address, unsigned pitch, uint8_t *to) {
    int bad = 0;
    for (unsigned y = 0; y < TVK_H && !bad; ++y)
        bad = copyin(user_addr_t(address + (unsigned long long)y * pitch), to + y * TVK_ROW, TVK_ROW);
    return !bad;
}


// Called with frames.lock held. Release the previous reference after dropping it.
static task_t bindSurface(TVKCapture &c, task_t task) {
    task_t old = nullptr;
    if (!c.source) {
        if (frames.owner != task) {
            task_reference(task);
            old = frames.owner;
            frames.owner = task;
            frames.trial = 0;
            ++frames.epoch;
            frames.locked = false;
            frames.unpainted = {};
            frames.drawing = 0;
            frames.outgoing.all();
            traceSource = 0;
            ++frames.history;
            frames.latest = -1;
            frames.again = false;
            for (auto &s : frames.slots) s.pending = false;
        }
        c.source = ++frames.next;
        c.epoch = frames.epoch;
    }
    return old;
}

bool tvkGiveFrame(TVKCapture &c) {
    if (!frames.lock || !c.address || !c.w || !c.h || c.w > 2 * TVK_W || c.h > 2 * TVK_H ||
        c.pitch < 4 * c.w || c.pitch > 65536 ||
        c.address > ~0ull - ((c.h - 1ull) * c.pitch + 4 * c.w - 1)) return false;
    const bool full = c.whole;
    if (!full && !c.region.count) return false;
    task_t old = nullptr;
    const task_t task = current_task();
    IOLockLock(frames.lock);
    old = bindSurface(c, task);
    const bool valid = belongs(c);
    int from = full ? frames.latest : -1;
    const auto debt = frames.unpainted;
    if (valid && full && from >= 0 && frames.slots[from].source == c.source) {
        frames.drawing = c.source;
        frames.replay = {};
    }
    const bool fill = __atomic_load_n(&tvkForward, __ATOMIC_ACQUIRE);
    const bool trace = !traceSource && !traceBusy && __atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE) > 0;
    if (!valid || from < 0 || frames.slots[from].source != c.source || (!fill && !trace)) from = -1;
    else {
        ++frames.slots[from].fills;
        if (trace) traceBusy = true;
    }
    IOLockUnlock(frames.lock);
    if (old) task_deallocate(old);
    if (from < 0) return valid;
    auto &slot = frames.slots[from];
    int bad = 0;
    bool ready = false;
    if (trace) {
        if (!traced) traced = static_cast<uint8_t *>(IOMalloc(TVK_SIZE));
        if (traced && takeRows(c.address, c.pitch, traced)) {
            const auto d = difference(traced, slot.pixels);
            IOLog("TVKAccel trace: lock %llx, differs from the newest in %u points %u,%u-%u,%u, fill %d\n",
                  (c.address >> 12) & 0xfffffull, d.pixels, d.left, d.top, d.right, d.bottom, fill);
            if (fill) for (unsigned y = 0; y < TVK_H; ++y)
                if (debt.has(y)) __builtin_memcpy(traced + y * TVK_ROW, slot.pixels + y * TVK_ROW, TVK_ROW);
            ready = true;
        }
    }
    if (fill) for (unsigned y = 0; y < TVK_H && !bad; ++y)
        if (debt.has(y)) bad = copyout(slot.pixels + y * TVK_ROW, user_addr_t(c.address + y * c.pitch), TVK_ROW);
    IOLockLock(frames.lock);
    --slot.fills;
    if (trace) {
        traceBusy = false;
        if (ready && !bad && belongs(c)) traceSource = c.source;
    }
    IOLockUnlock(frames.lock);
    if (bad) dropped("partial fill");
    return !bad;
}

static void releaseStroke(TVKCapture &c) {
    if (c.stroke) {
        IOLockLock(frames.lock);
        frames.strokeBytes -= c.bytes;
        IOLockUnlock(frames.lock);
        IOFree(c.stroke, c.bytes);
        c.stroke = nullptr;
    }
    c.ready = false;
}

void tvkBeginFrame(TVKCapture &c) {
    if (!frames.lock || !c.source) return;
    releaseStroke(c);
    IOLockLock(frames.lock);
    for (auto &s : frames.slots) if (s.source == c.source) s.pending = false;
    if (traceSource == c.source) traceSource = 0;
    if (frames.drawing == c.source) frames.drawing = 0;
    IOLockUnlock(frames.lock);
}

void tvkForgetFrame(TVKCapture &c) {
    releaseStroke(c);
    if (!frames.lock || !c.source) return;
    IOLockLock(frames.lock);
    for (auto &s : frames.slots)
        if (s.source == c.source) s.pending = false;
    if (traceSource == c.source) traceSource = 0;
    if (frames.drawing == c.source) frames.drawing = 0;
    if (frames.latest >= 0 && frames.slots[frames.latest].source == c.source) {
        frames.trial = 0;
        frames.latest = -1;
        frames.unpainted = {};
        ++frames.history;
        frames.again = false;
    }
    c = {};
    IOLockUnlock(frames.lock);
}

// Read each visible byte once before the unlock. The family contract is
// the producer boundary here. An extra read cannot substitute for that.
void tvkTakeFrame(TVKCapture &c, unsigned long long spent) {
    IOLockLock(frames.lock);
    if (belongs(c)) {
        for (int i = 0; i < TVK_SLOTS; ++i) {
            auto &s = frames.slots[i];
            if (s.fills || s.writing || s.pending || i == frames.latest ||
                i == frames.reading || i == frames.displayed) continue;
            c.staging = i;
            s.missing.all(); // even a failed copy may overwrite part of the slot
            s.source = c.source;
            s.writing = true;
            break;
        }
    }
    IOLockUnlock(frames.lock);
    if (c.staging < 0) { dropped("owner or pool"); return; }
    auto &slot = frames.slots[c.staging];
    if (!slot.pixels) slot.pixels = static_cast<uint8_t *>(IOMalloc(TVK_SIZE));
    uint64_t start, end, copied;
    clock_get_uptime(&start);
    int bad = slot.pixels ? 0 : -1;
    // One 4 MB request was slower than batches in the PC copy harness.
    if (!bad && c.pitch == TVK_ROW) {
        constexpr unsigned batch = 32 * TVK_ROW; // 25 equal transfers on the fixed panel
        for (unsigned at = 0; at < TVK_SIZE && !bad; at += batch)
            bad = copyin(user_addr_t(c.address + at), slot.pixels + at, batch);
    }
    else for (unsigned y = 0; y < TVK_H && !bad; ++y)
        bad = copyin(user_addr_t(c.address + y * c.pitch), slot.pixels + y * TVK_ROW, TVK_ROW);
    clock_get_uptime(&end);
    absolutetime_to_nanoseconds(end - start, &copied);
    IOLockLock(frames.lock);
    const bool trace = !bad && traceSource == c.source && belongs(c);
    if (trace) traceBusy = true;
    IOLockUnlock(frames.lock);
    if (trace) {
        const auto d = difference(traced, slot.pixels);
        int left = __atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE);
        if (left > 0 && __atomic_compare_exchange_n(&tvkTrace, &left, left - 1, false,
                                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            IOLog("TVKAccel trace: drew %u points %u,%u-%u,%u in %llu us\n",
                  d.pixels, d.left, d.top, d.right, d.bottom, spent / 1000);
        IOLockLock(frames.lock);
        traceBusy = false;
        IOLockUnlock(frames.lock);
    }
    static TVKBurst burst;
    if (tvkBurst(&burst, 4)) {
        unsigned buffer = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (!c.known[i]) c.known[i] = c.address;
            if (c.known[i] == c.address) { buffer = i + 1; break; }
        }
        unsigned long long sum = 0xcbf29ce484222325ull;
        if (!bad) for (unsigned y = 0; y < TVK_H; y += 4)
            for (unsigned x = y / 4 % 4; x < TVK_W; x += 4)
                sum = (sum ^ (reinterpret_cast<uint32_t *>(slot.pixels)[y * TVK_W + x] & 0xffffff)) * 0x100000001b3ull;
        IOLog("TVKAccel locked frame: written in %llu ms, copied in %llu us -> %d, points %08x, buffer %u\n",
              spent / 1000000, copied / 1000, bad, unsigned(sum), buffer);
    }
    if (bad) {
        dropped("capture");
        IOLockLock(frames.lock);
        slot.writing = false;
        IOLockUnlock(frames.lock);
        c.staging = -1;
    }
}

void tvkFinishFrame(TVKCapture &c, bool success) {
    if (!frames.lock || !c.source) return;
    IOLockLock(frames.lock);
    if (traceSource == c.source) traceSource = 0;
    // Even a failed attempt supersedes any older unswapped candidate.
    for (auto &s : frames.slots)
        if (s.source == c.source) s.pending = false;
    if (c.staging >= 0) {
        auto &s = frames.slots[c.staging];
        s.writing = false;
        s.pending = success && belongs(c);
        c.staging = -1;
    }
    IOLockUnlock(frames.lock);
    if (!success || !c.ready) releaseStroke(c);
    if (!success) dropped("family unlock");
}

// One candidate per surface. Bound total storage without evicting another swap.
void tvkTakeStroke(TVKCapture &c) {
    releaseStroke(c);
    c.bytes = 4 * c.w * c.h;
    IOLockLock(frames.lock);
    const bool ok = belongs(c) && frames.strokeBytes + c.bytes <= 16 * TVK_SIZE; // old four largest strokes
    if (ok) frames.strokeBytes += c.bytes;
    IOLockUnlock(frames.lock);
    if (!ok) { dropped("stroke owner or pool"); return; }
    c.stroke = static_cast<uint8_t *>(IOMalloc(c.bytes));
    if (!c.stroke) {
        IOLockLock(frames.lock);
        frames.strokeBytes -= c.bytes;
        IOLockUnlock(frames.lock);
        dropped("stroke allocation");
        return;
    }
    if (c.pitch == 4 * c.w) {
        c.ready = !copyin(user_addr_t(c.address), c.stroke, c.bytes);
        if (!c.ready) dropped("stroke capture");
        return;
    }
    for (unsigned y = 0; y < c.h; ++y) {
        if (copyin(user_addr_t(c.address + y * c.pitch), c.stroke + y * 4 * c.w, 4 * c.w)) {
            dropped("stroke capture");
            return;
        }
    }
    c.ready = true;
}

// Family callbacks serialize producers. An active worker can read both
// the current picture and its predecessor, so leave both slots alone.
void tvkPaintStroke(TVKCapture &c) {
    if (!c.ready) return;
    struct Guard { TVKCapture &c; ~Guard() { releaseStroke(c); } } guard{c};
    IOLockLock(frames.lock);
    const int from = belongs(c) ? frames.latest : -1;
    // With no reader, take the display gate until the pixels are complete.
    // The following tvkShow queues any callback deferred by the gate.
    const bool inplace = from >= 0 && !frames.busy && !frames.slots[from].fills;
    int to = inplace ? from : -1;
    if (inplace) frames.busy = true;
    else if (from >= 0) for (int i = 0; i < TVK_SLOTS; ++i) {
        const auto &s = frames.slots[i];
        if (i == from || i == frames.reading || i == frames.displayed || s.pending || s.writing || s.fills) continue;
        to = i;
        frames.slots[i].writing = true;
        break;
    }
    IOLockUnlock(frames.lock);
    if (to < 0) { dropped("stroke base or spare"); return; }
    auto &dst = frames.slots[to];
    const auto &src = frames.slots[from];
    if (!inplace && !dst.pixels) dst.pixels = static_cast<uint8_t *>(IOMalloc(TVK_SIZE));
    if (!inplace && !dst.pixels) {
        IOLockLock(frames.lock);
        dst.writing = false;
        IOLockUnlock(frames.lock);
        dropped("stroke spare");
        return;
    }
    if (!inplace) for (unsigned y = 0; y < TVK_H; ++y)
        if (dst.missing.has(y)) __builtin_memcpy(dst.pixels + y * TVK_ROW, src.pixels + y * TVK_ROW, TVK_ROW);
    TVKDamage covered = {}, changed = {};
    unsigned total = 0, differ = 0;
    const bool count = __atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE) > 0;
    tvkStrokeRows(c.region, c.w, c.h, TVK_W, TVK_H, [&](unsigned at, unsigned first, unsigned n) {
        const unsigned y = at / TVK_W;
        covered.mark(y);
        if (frames.drawing == src.source) {
            if (!frames.replay.has(y)) {
                for (auto &word : frames.mask[y]) word = 0;
                frames.replay.mark(y);
            }
            for (unsigned x = at % TVK_W; x < at % TVK_W + n; ++x)
                frames.mask[y][x / 32] |= 1u << (x % 32);
        }
        auto below = reinterpret_cast<uint32_t *>(dst.pixels) + at;
        auto above = reinterpret_cast<const uint32_t *>(c.stroke) + first;
        for (unsigned i = 0; count && i < n; ++i) differ += ((below[i] ^ above[i]) & 0xffffff) != 0;
        total += n;
        if (__builtin_memcmp(below, above, 4 * n)) {
            changed.mark(y);
            __builtin_memcpy(below, above, 4 * n);
        }
    });
    IOLockLock(frames.lock);
    if (inplace) {
        frames.busy = false;
        if (to == frames.displayed) frames.edited = true;
    }
    dst.writing = false;
    dst.source = src.source;
    for (auto &s : frames.slots) s.missing.add(changed);
    dst.missing = {};
    frames.unpainted.add(covered);
    frames.outgoing.add(changed);
    frames.latest = to;
    frames.again = true;
    ++frames.swaps;
    IOLockUnlock(frames.lock);
    static TVKBurst burst;
    if (tvkBurst(&burst, 3))
        IOLog("TVKAccel stroke: %u points in %u parts, %u%s changed\n", total, c.region.count, differ, count ? "" : " (not counted)");
}

// A stroke swapped after this surface locked is absent from its snapshot.
// Replay only its pixels, leaving other edits on those same rows intact.
static void replayStroke(TVKSlot &s, const TVKSlot &base) {
    auto dst = reinterpret_cast<uint32_t *>(s.pixels);
    auto src = reinterpret_cast<const uint32_t *>(base.pixels);
    for (unsigned y = 0; y < TVK_H; ++y) if (frames.replay.has(y))
        for (unsigned x = 0; x < TVK_W; ++x)
            if (frames.mask[y][x / 32] & (1u << (x % 32))) dst[y * TVK_W + x] = src[y * TVK_W + x];
}

void tvkShow(TVKCapture &c) {
    if (!frames.lock || tvkPipeLevel < 2 || !tvkLive()) return;
    IOLockLock(frames.lock);
    task_t old = bindSurface(c, current_task());
    if (belongs(c) && !frames.locked) frames.again = true;
    if (belongs(c)) for (int i = 0; i < TVK_SLOTS; ++i) {
        auto &s = frames.slots[i];
        if (!s.pending || s.source != c.source) continue;
        s.pending = false;
        if (frames.drawing == c.source && frames.latest >= 0 && frames.slots[frames.latest].source == c.source) {
            const auto &base = frames.slots[frames.latest];
            s.writing = true;
            IOLockUnlock(frames.lock);
            replayStroke(s, base);
            IOLockLock(frames.lock);
            s.writing = false;
            frames.unpainted = frames.replay;
        } else frames.unpainted = {};
        frames.drawing = 0;
        frames.outgoing.all();
        for (auto &other : frames.slots) other.missing.all();
        s.missing = {};
        frames.latest = i;
        frames.locked = true;
        frames.again = true;
        ++frames.swaps;
        break;
    }
    const bool enter = frames.again && !frames.busy;
    IOLockUnlock(frames.lock);
    if (old) task_deallocate(old);
    if (enter) thread_call_enter(frames.worker);
}

// Swaps and transactions share the aperture. Check the pending bit and
// release ownership under one lock, including the last callback's exit.
static void finishDisplay() {
    IOLockLock(frames.lock);
    frames.busy = false;
    const bool enter = frames.again;
    IOLockUnlock(frames.lock);
    if (enter) thread_call_enter(frames.worker);
}

int tvkBeam;
static const volatile uint32_t *beamLine; // published last
static unsigned beamBlankEnd, beamTotal;

// Counts broken pictures with the wait on and off, so the two can be compared.
static void countScan(const TVKScan &scan, unsigned from, uint64_t start, uint64_t took) {
    static uint64_t since, before;
    static unsigned calls, torn, close, last, begun, longest;
    uint64_t gap, gone;
    absolutetime_to_nanoseconds(start - before, &gap);
    absolutetime_to_nanoseconds(start - since, &gone);
    ++calls;
    close += before && gap < 17000000ull; // less than a refresh after the last one
    before = start;
    if (scan.torn) { ++torn; last = scan.torn - 1; begun = from; }
    if (took / 1000 > longest) longest = unsigned(took / 1000);
    if (since && gone <= 5000000000ull) return;
    IOLog("TVKAccel scan: wait %d copies %u torn %u (last at row %u, panel was at %u) close %u longest %u us\n",
          tvkBeam, calls, torn, last, begun, close, longest);
    since = start;
    calls = torn = close = last = begun = longest = 0;
}

static void copyFrame(int from, int previous, const TVKDamage &dirty, bool compare) {
    const auto src = frames.slots[from].pixels;
    const auto old = previous < 0 ? nullptr : frames.slots[previous].pixels;
    panelTaken();
    const auto dst = reinterpret_cast<uint8_t *>(picture->getVirtualAddress());
    uint64_t start, end, elapsed;
    clock_get_uptime(&start);
    unsigned written = 0;
    const auto line = __atomic_load_n(&beamLine, __ATOMIC_ACQUIRE);
    TVKScan scan = {};
    const unsigned begun = line ? tvkBeamRow(*line & 0xffff, beamBlankEnd, beamTotal) : 0;
    unsigned bottom = 0;
    for (unsigned y = 0; y < TVK_H; ++y) {
        const unsigned at = y * TVK_ROW;
        if (old && !dirty.has(y)) continue;
        if (compare && old && !__builtin_memcmp(old + at, src + at, TVK_ROW)) continue;
        __builtin_memcpy(dst + y * frames.info.bytesPerRow, src + at, TVK_ROW);
        // Every eighth row: a register read costs about as much as a row.
        if (line && !(written % 8)) scan.at(y, tvkBeamRow(*line & 0xffff, beamBlankEnd, beamTotal), TVK_H);
        ++written;
        bottom = y;
    }
    if (line && written) scan.at(bottom, tvkBeamRow(*line & 0xffff, beamBlankEnd, beamTotal), TVK_H);
    clock_get_uptime(&end);
    absolutetime_to_nanoseconds(end - start, &elapsed);
    if (line && written) countScan(scan, begun, start, elapsed);
    static uint64_t since, cost, rows;
    static unsigned calls, unchanged;
    ++calls;
    cost += elapsed;
    rows += written;
    unchanged += !written;
    absolutetime_to_nanoseconds(end - since, &elapsed);
    if (!since || elapsed >= 5000000000ull) {
        IOLog("TVKAccel rows enabled %u calls %u unchanged %u written %llu/%llu us/call %llu\n",
              unsigned(tvkCompareRows), calls, unchanged, (unsigned long long)rows,
              TVK_H * (unsigned long long)calls, (unsigned long long)(cost / calls / 1000));
        since = end;
        cost = rows = calls = unchanged = 0;
    }
}

static struct {
    unsigned seen, copied, failed, resource, own, empty;
} transactions; // counts for the log only
static IOReturn stagePicture(IOSurface *, uint64_t, bool, unsigned active = 0);
extern "C" void *_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(void *root, unsigned int id, task_t task);
static IOService *surfaceRoot() {
    static IOService *root;
    if (!root) {
        OSDictionary *wanted = IOService::serviceMatching("IOSurfaceRoot");
        OSIterator *found = wanted ? IOService::getMatchingServices(wanted) : nullptr;
        if (wanted) wanted->release();
        root = found ? OSDynamicCast(IOService, found->getNextObject()) : nullptr;
        if (root) root->retain();
        if (found) found->release();
    }
    return root;
}

// The caller releases the result.
static IOSurface *surfaceNumber(unsigned id, task_t owner) {
    IOService *root = surfaceRoot();
    return root ? reinterpret_cast<IOSurface *>(_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(root, id, owner)) : nullptr;
}

// 1024 points spread over the picture, FNV-1a.
static unsigned long long samplePicture(IOSurface *s) {
    IOMemoryDescriptor *frame = s->getMemoryDescriptor();
    const unsigned long long w = s->getWidth(), h = s->getHeight(), pitch = s->getBytesPerRow();
    unsigned long long sum = 0xcbf29ce484222325ull;
    if (!frame || tvkFrameProblem(s->getPixelFormat(), w, h, pitch, frame->getLength(),
            TVK_W, TVK_H, TVK_ROW, 32, TVK_SIZE) || frame->prepare() != kIOReturnSuccess) return sum;
    for (unsigned y = 0; y < 32; ++y)
        for (unsigned x = 0; x < 32; ++x) {
            uint32_t v = 0;
            frame->readBytes((h * (2 * y + 1) / 64) * pitch + 4 * (w * (2 * x + 1) / 64), &v, 4);
            sum = (sum ^ v) * 0x100000001b3ull;
        }
    frame->complete();
    return sum;
}

// Startup fallback only. The single display writer owns the picker.
// A lookup is a hint. Revalidate and stage all rows before touching the aperture.
static void fallbackPicture(task_t owner, uint64_t epoch) {
    if (drainPresent() != kIOReturnSuccess) return;
    static TVKPick pick;
    static uint64_t previous;
    if (epoch != previous) {
        pick = {};
        previous = epoch;
    }
    unsigned id[TVK_PICTURES], n = 0;
    unsigned long long hash[TVK_PICTURES];
    for (unsigned i = 1; i <= 256 && n < TVK_PICTURES; ++i) {
        IOSurface *s = surfaceNumber(i, owner);
        if (!s) continue;
        if (s->getWidth() == TVK_W && s->getHeight() == TVK_H && s->getPixelFormat() == TVK_BGRA) {
            id[n] = i;
            hash[n++] = samplePicture(s);
        }
        reinterpret_cast<OSObject *>(s)->release();
    }
    const unsigned choice = tvkPick(&pick, id, hash, n);
    IOSurface *s = choice ? surfaceNumber(choice, owner) : nullptr;
    if (s) {
        IOReturn result = stagePicture(s, epoch, true);
        SCREENLOG("shared fallback 0x%x -> 0x%x", choice, result);
        if (result == kIOReturnSuccess && scanning()) scanPaid();
        reinterpret_cast<OSObject *>(s)->release();
    }
}

void tvkBeamStart(const volatile uint8_t *registers) {
    if (!registers || beamLine) return;
    auto word = [registers](unsigned at) { return *reinterpret_cast<const volatile uint32_t *>(registers + at); };
    for (unsigned head = 0; head < 2; ++head) {
        const unsigned at = 4 + head * 0x540; // the armed state
        const unsigned end = word(0x610ae8 + at) >> 16, start = word(0x610af0 + at) >> 16, total = word(0x610af8 + at) >> 16;
        IOLog("TVKAccel beam: head %u rows %u to %u of %u, now %u\n", head, end, start, total, word(0x616340 + head * 0x800) & 0xffff);
        if (beamLine || start <= end || start - end < TVK_H || start - end > TVK_H + 1 || total <= start || total > 2 * TVK_H) continue;
        beamBlankEnd = end;
        beamTotal = total;
        __atomic_store_n(&beamLine, reinterpret_cast<const volatile uint32_t *>(registers + 0x616340 + head * 0x800), __ATOMIC_RELEASE);
    }
}

// Runs on the worker, without a lock. Gives up after about a refresh, so a stopped panel costs time and never a picture.
static void waitForBeam(const TVKDamage &rows) {
    const auto line = __atomic_load_n(&beamLine, __ATOMIC_ACQUIRE);
    if (!line || !__atomic_load_n(&tvkBeam, __ATOMIC_ACQUIRE)) return;
    unsigned first = 0, last = TVK_H - 1, slept = 0;
    while (first < last && !rows.has(first)) ++first;
    while (last > first && !rows.has(last)) --last;
    while (slept < 18 && !tvkBeamClear(tvkBeamRow(*line & 0xffff, beamBlankEnd, beamTotal), first, last)) {
        IOSleep(1);
        ++slept;
    }
    static uint64_t since;
    static unsigned calls, waits, late;
    uint64_t now, gone;
    ++calls;
    waits += slept;
    late += slept == 18;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now - since, &gone);
    if (!since || gone > 5000000000ull) {
        IOLog("TVKAccel beam: %u copies, %u ms waited, %u gave up\n", calls, waits, late);
        since = now;
        calls = waits = late = 0;
    }
}

static void showWorker(thread_call_param_t, thread_call_param_t) {
    IOLockLock(frames.lock);
    if (frames.busy || frames.waiting) { IOLockUnlock(frames.lock); return; }
    if (frames.mapped && frames.again && frames.latest >= 0) {
        frames.waiting = true;
        // Rows can be added during the wait. Those above need the moment checked again.
        for (unsigned tries = 0; tries < 3; ++tries) {
            const auto rows = frames.outgoing;
            IOLockUnlock(frames.lock);
            waitForBeam(rows);
            IOLockLock(frames.lock);
            if (!__builtin_memcmp(&rows, &frames.outgoing, sizeof rows)) break;
        }
        frames.waiting = false;
        // Whoever took the display meanwhile calls the worker again when it is done.
        if (frames.busy) { IOLockUnlock(frames.lock); return; }
    }
    frames.busy = true;
    IOLockUnlock(frames.lock);
    if (!frames.mapped) {
        auto &i = frames.info;
        frames.mapped = screenInfo(&i) && mapScreen() == kIOReturnSuccess && picture->getVirtualAddress() &&
            !tvkFrameProblem(TVK_BGRA, TVK_W, TVK_H, TVK_ROW, TVK_SIZE, i.activeWidth, i.activeHeight,
                             i.bytesPerRow, i.bitsPerPixel, picture->getLength());
    }
    IOLockLock(frames.lock);
    const int from = frames.mapped && frames.again ? frames.latest : -1;
    const auto epoch = frames.epoch;
    task_t search = frames.mapped && frames.again && !frames.locked ? frames.owner : nullptr;
    if (search) task_reference(search);
    frames.reading = from;
    const auto history = frames.history;
    const int previous = frames.displayedHistory == history ? frames.displayed : -1;
    // An in-place stroke invalidates comparisons, but the damage union
    // still describes exactly which rows could differ from the aperture.
    const bool compare = tvkCompareRows && !frames.edited;
    const auto dirty = frames.outgoing;
    if (from >= 0) frames.outgoing = {};
    frames.again = false;
    IOLockUnlock(frames.lock);
    if (from >= 0) {
        if (drainPresent() != kIOReturnSuccess) {
            IOLockLock(frames.lock);
            frames.reading = -1;
            frames.displayed = -1;
            frames.outgoing.all();
            IOLockUnlock(frames.lock);
            dropped("display retirement");
            finishDisplay();
            return;
        }
        SCREENLOG("locked frame selected");
        copyFrame(from, previous, dirty, compare);
        IOLockLock(frames.lock);
        frames.displayed = from;
        frames.edited = false;
        frames.displayedHistory = history;
        frames.reading = -1;
        IOLockUnlock(frames.lock);
        if (scanning()) {
            scanPaid();
            if (transactions.copied) {
                static TVKBurst burst;
                if (tvkBurst(&burst, 2)) IOLog("TVKAccel scan: a locked picture was copied after transactions\n");
            }
        }
    } else if (search) {
        fallbackPicture(search, epoch);
        task_deallocate(search);
    } else if (!frames.mapped) dropped("screen unavailable");
    finishDisplay();
}

// The transaction supplies a live IOSurface, unlike the locked snapshot.
// Verify bottom-up before the first write. This catches changes, not a fence.
// While tvkTrace is on: one line a second about the pictures the chip put together, for speed tests.
static void pictureSpeed(uint64_t began, uint64_t staged, bool ok, unsigned rows) {
    static uint64_t since, read, write, worst, last;
    static unsigned count, bad, wrote, late;
    if (__atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE) <= 0) { since = 0; return; }
    const uint64_t end = nanoseconds();
    if (!since) { since = end; count = bad = wrote = late = 0; read = write = worst = 0; last = end; return; }
    ok ? ++count : ++bad;
    if (ok) { read += staged - began; write += end - staged; wrote += rows; }
    if (ok && end - last > worst) worst = end - last;
    if (ok && end - last > 25000000ull) ++late; // a refresh missed
    if (ok) last = end;
    if (end - since < 1000000000ull) return;
    const unsigned n = count ? count : 1;
    IOLog("TVKAccel speed: %u pictures %u refused in %llu ms, read %llu us write %llu us rows %u, longest gap %llu ms, late %u\n",
          count, bad, (end - since) / 1000000, read / n / 1000, write / n / 1000, wrote / n, worst / 1000000, late);
    switchCount();
    since = end; count = bad = wrote = late = 0; read = write = worst = 0;
}
// Recent IOSurface IDs guide Lazy.inc. TVKGPU checks descriptor identity independently.
// Published when a new one appears. Transactions come one at a time from the pipe's own thread.
IOService *tvkNode;
static void rememberShown(uint32_t number) {
    static uint32_t shown[8];
    static unsigned next;
    for (uint32_t one : shown) if (one == number) return;
    shown[next++ % 8] = number;
    if (tvkNode) tvkNode->setProperty("TVKShown", shown, sizeof(shown));
}
// answered: frames.swaps when macOS got its answer for this picture, or ~0 if it has none yet.
static IOReturn copyPicture(IOSurface *s, uint64_t answered = ~0ull) {
    if (!frames.lock) return kIOReturnNotReady;
    rememberShown(s->getSurfaceID());
    IOLockLock(frames.lock);
    // A composed frame is not thrown away because the other path is writing: that takes a few ms.
    for (unsigned waited = 0; (scanning() || tvkPresentMode) && frames.busy && waited < 40; ++waited) {
        IOLockUnlock(frames.lock);
        IOSleep(1);
        IOLockLock(frames.lock);
    }
    if (frames.busy) {
        frames.trial = 0;
        IOLockUnlock(frames.lock);
        dropped("collision");
        return kIOReturnBusy;
    }
    if (answered != ~0ull && answered != frames.swaps) { // a newer one was swapped since: its worker shows it
        IOLockUnlock(frames.lock);
        return kIOReturnSuccess;
    }
    frames.busy = true;
    if (frames.trial && trialExpired()) frames.trial = 0;
    const unsigned active = frames.answered ? frames.trial : 0;
    const auto epoch = frames.epoch;
    // A locked picture still waiting is older than this one and must not land on top of it. One that is
    // swapped during this copy is newer, and sets the flag again.
    const bool older = (scanning() || tvkPresentMode) && frames.again;
    if (older) frames.again = false;
    IOLockUnlock(frames.lock);
    struct Guard { ~Guard() { finishDisplay(); } } guard;
    const auto result = stagePicture(s, epoch, false, active);
    IOLockLock(frames.lock);
    frames.trial = 0;
    if (older && result != kIOReturnSuccess && !tvkPresentMode) frames.again = true;
    if ((scanning() || tvkPresentMode) && result == kIOReturnSuccess) frames.locked = true; // the startup search must not guess over it
    IOLockUnlock(frames.lock);
    static TVKBurst burst;
    if (active || (__atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE) > 0 && tvkBurst(&burst, 3)))
        IOLog("TVKAccel panel IOSurface %u pitch %llu trial %u result 0x%x\n",
              s->getSurfaceID(), (unsigned long long)s->getBytesPerRow(), active, result);
    return result;
}

static IOReturn stagePicture(IOSurface *s, uint64_t epoch, bool fallback, unsigned active) {
    if (!frames.mapped) {
        auto rc = drainPresent();
        return rc == kIOReturnSuccess ? kIOReturnNotReady : rc;
    }
    const auto &i = frames.info;
    auto frame = s->getMemoryDescriptor();
    const auto pitch = s->getBytesPerRow();
    if (!frame || tvkFrameProblem(s->getPixelFormat(), s->getWidth(), s->getHeight(), pitch, frame->getLength(),
        i.activeWidth, i.activeHeight, i.bytesPerRow, i.bitsPerPixel, picture->getLength())) {
        auto rc = drainPresent();
        return rc == kIOReturnSuccess ? kIOReturnUnsupported : rc;
    }
    static uint8_t *snapshot;
    const uint64_t began = nanoseconds();
    if (tvkPresentMode) {
        IOLockLock(frames.lock);
        bool current = frames.epoch == epoch;
        IOLockUnlock(frames.lock);
        if (!current) return kIOReturnBusy;
        auto rc = tryPresent(s, !fallback && !active && i.bytesPerRow == 8192);
        if (rc == kIOReturnSuccess) {
            IOLockLock(frames.lock);
            frames.displayed = -1; // next locked swap must redraw every row
            IOLockUnlock(frames.lock);
            pictureSpeed(began, nanoseconds(), true, TVK_H);
            return rc;
        }
        if (rc != kIOReturnUnsupported) return rc;
    }
    if (!snapshot) snapshot = static_cast<uint8_t *>(IOMalloc(TVK_SIZE + TVK_ROW));
    if (!snapshot) return kIOReturnNoMemory;
    if (frame->prepare() != kIOReturnSuccess) return kIOReturnVMError;
    IOReturn result = kIOReturnSuccess;
    if (pitch == TVK_ROW) {
        if (frame->readBytes(0, snapshot, TVK_SIZE) != TVK_SIZE) result = kIOReturnIOError;
    } else for (unsigned y = 0; y < TVK_H; ++y)
        if (frame->readBytes(y * pitch, snapshot + y * TVK_ROW, TVK_ROW) != TVK_ROW) {
            result = kIOReturnIOError;
            break;
        }
    // TVKMetal linearizes the image before publishing the store. The
    // reverse pass catches reuse during staging, not an unfinished fence.
    // Not for a picture the chip composed: its store is finished before the transaction, and reading twice cost
    // 2.6 ms of every frame (2026-12-30).
    const bool twice = fallback || active || scanning();
    bool hasColor = false;
    auto check = snapshot + TVK_SIZE;
    for (unsigned y = TVK_H; twice && result == kIOReturnSuccess && y--;) {
        if (frame->readBytes(y * pitch, check, TVK_ROW) != TVK_ROW) result = kIOReturnIOError;
        else if (!tvkSameRow(check, snapshot + y * TVK_ROW, TVK_ROW)) result = kIOReturnBusy;
        if (active && !hasColor) {
            const auto pixels = reinterpret_cast<const uint32_t *>(check);
            for (unsigned x = 0; x < TVK_W; ++x)
                if (pixels[x] & 0xffffff) { hasColor = true; break; }
        }
    }
    if (frame->complete() != kIOReturnSuccess) result = kIOReturnIOError;
    IOLockLock(frames.lock);
    if (frames.epoch != epoch || (fallback && frames.locked)) result = kIOReturnBusy;
    // An empty allocation can be stable across both reads. Preserve
    // intentional black outside the first experimental transaction.
    if (active && result == kIOReturnSuccess &&
        (!hasColor || active != frames.trial || trialExpired() || frames.again))
        result = kIOReturnNotReady;
    if (result == kIOReturnSuccess) frames.displayed = -1;
    IOLockUnlock(frames.lock);
    const uint64_t staged = nanoseconds();
    if (result != kIOReturnSuccess) { pictureSpeed(began, staged, false, 0); dropped("transaction"); return result; }
    if (!fallback && scanning()) {
        TVKDamage all = {};
        all.all();
        waitForBeam(all);
    }
    if (!pointerReady) {
        auto dst = reinterpret_cast<uint8_t *>(picture->getVirtualAddress());
        for (unsigned y = 0; y < TVK_H; ++y)
            __builtin_memcpy(dst + y * i.bytesPerRow, snapshot + y * TVK_ROW, TVK_ROW);
        return result;
    }
    IOLockLock(panelLock);
    auto old = shown;
    shown = snapshot;
    snapshot = old;
    IOLockLock(imageLock);
    const TVKPointerView v = pointerView();
    // Only what differs from what lies there: writing to the panel's memory is the slowest step. snapshot now holds the
    // picture before this one. Rows under the old and the new pointer are written again below.
    const TVKPart now = tvkPointerRect(v, TVK_W, TVK_H), before = pointerDrawn;
    unsigned rows = 0;
    for (int y = 0; y < TVK_H;) {
        const auto changed = [&](int at) {
            return !shownValid || !tvkSameRow(shown + at * TVK_ROW, snapshot + at * TVK_ROW, TVK_ROW);
        };
        if (!changed(y)) { ++y; continue; }
        const int from = y;
        while (y < TVK_H && changed(y)) ++y;
        paintPart({ 0, from, TVK_W, y }, v);
        rows += y - from;
    }
    if (!now.same(before) || pointerSeen != pointerImages) { paintPart(now, v); paintPart(before, v); }
    pointerDrawn = now;
    pointerSeen = pointerImages;
    shownValid = true;
    IOLockUnlock(imageLock);
    screenHome();
    IOLockUnlock(panelLock);
    pictureSpeed(began, staged, true, rows);
    return result;
}

// tvklater=1, or poke 8 and 9: macOS gets its answer before the picture is copied to the screen (2026-12-30). It starts its
// next picture only after the answer. With the 1.8 ms of the copy in front of it, a picture had to be ready 14.3 ms after
// the refresh, and those with effects were not. One picture at a time: the next transaction waits for the one before,
// so none overtakes another. A picture that was drawn over meanwhile is refused by TVKGPU, not shown half done.
int tvkLater;
static struct { IOLock *lock; thread_call_t call; IOSurface *picture; bool busy, wanted; uint64_t swaps; unsigned copied, failed; } later;
// wanted: someone waits for the copy to end, so a failing one is not tried again.
static bool laterWanted() {
    IOLockLock(later.lock);
    const bool wanted = later.wanted;
    IOLockUnlock(later.lock);
    return wanted;
}
static void laterWork(thread_call_param_t, thread_call_param_t) {
    IOLockLock(later.lock);
    IOSurface *s = later.picture;
    later.picture = nullptr;
    const uint64_t answered = later.swaps;
    IOLockUnlock(later.lock);
    if (!s) return;
    IOReturn rc = copyPicture(s, answered);
    // macOS was told it worked and may send nothing more: try again, unless the next picture is already here.
    for (unsigned i = 0; rc != kIOReturnSuccess && i < 8 && !laterWanted(); ++i) { IOSleep(16); rc = copyPicture(s, answered); }
    reinterpret_cast<OSObject *>(s)->release();
    IOLockLock(later.lock);
    ++(rc == kIOReturnSuccess ? later.copied : later.failed);
    if (rc != kIOReturnSuccess && later.failed <= 8) IOLog("TVKAccel later: a picture was not shown, 0x%x, %u of %u\n", rc, later.failed, later.copied + later.failed);
    later.busy = false;
    IOLockUnlock(later.lock);
}
// Also when it is off: a copy that has begun ends first.
static bool laterIdle() {
    if (!later.lock) return true;
    for (unsigned i = 0; ; ++i) {
        IOLockLock(later.lock);
        const bool busy = later.busy;
        if (busy) later.wanted = true;
        IOLockUnlock(later.lock);
        // One try can take 40 ms for the display and 150 for the chip, more than 200 with the sleeps' own lateness.
        if (!busy || i >= 600) return !busy;
        IOSleep(1);
    }
}
static IOReturn copyLater(IOSurface *s) { // transactions come one at a time
    if (!laterIdle()) return kIOReturnBusy;
    if (!__atomic_load_n(&tvkLater, __ATOMIC_ACQUIRE) || !tvkPresentReady()) return copyPicture(s);
    if (!later.lock) later.lock = IOLockAlloc();
    if (!later.call) later.call = thread_call_allocate(laterWork, nullptr);
    if (!later.lock || !later.call) return copyPicture(s);
    IOLockLock(frames.lock);
    const uint64_t swaps = frames.swaps;
    IOLockUnlock(frames.lock);
    IOLockLock(later.lock);
    later.swaps = swaps;
    later.wanted = false;
    reinterpret_cast<OSObject *>(s)->retain();
    later.picture = s;
    later.busy = true;
    IOLockUnlock(later.lock);
    thread_call_enter(later.call);
    return kIOReturnSuccess;
}

// A composed frame under tvkscan=1. A surface still changing is read again. Whatever fails is owed.
static IOReturn copyScanned(IOSurface *s) {
    if (!transactions.seen++)
        IOLog("TVKAccel scan: first transaction, surface %u %llux%llu row %llu format %08x\n", s->getSurfaceID(),
              (unsigned long long)s->getWidth(), (unsigned long long)s->getHeight(),
              (unsigned long long)s->getBytesPerRow(), s->getPixelFormat());
    IOReturn result = copyPicture(s);
    for (unsigned again = 0; result == kIOReturnBusy && again < 3; ++again) {
        IOSleep(2);
        result = copyPicture(s);
    }
    if (result == kIOReturnSuccess) {
        ++transactions.copied;
        scanPaid();
    } else {
        ++transactions.failed;
        scanOwes();
    }
    return result;
}
// A transaction without an IOSurface. A plane resource is a picture, not an empty update.
static IOReturn planeWithout(OSObject *resource) {
    if (!resource) {
        ++transactions.empty; // a gamma or options change
        return kIOReturnSuccess;
    }
    auto rc = drainPresent();
    if (rc != kIOReturnSuccess) return rc;
    if (tvkIsScanout(resource)) {
        ++transactions.own; // the screen's own picture: it is there already
        return kIOReturnSuccess;
    }
    ++transactions.resource;
    scanOwes();
    return kIOReturnUnsupported;
}
static void countTransactions() {
    static TVKBurst burst;
    if (tvkBurst(&burst, 1))
        IOLog("TVKAccel scan: transactions with a surface %u, copied %u, failed %u; plane resource %u, screen's own %u, empty %u\n",
              transactions.seen, transactions.copied, transactions.failed, transactions.resource,
              transactions.own, transactions.empty);
}

// Runs on the asking program's thread. Reading the panel's memory is slow and takes no lock, so a frame may change halfway.
IOReturn tvkPhoto(uint64_t address) {
    if (!address || address > ~0ull - TVK_SIZE) return kIOReturnBadArgument;
    if (!frames.lock) return kIOReturnNotReady;
    IOLockLock(frames.lock);
    const bool ready = frames.mapped;
    IOLockUnlock(frames.lock);
    if (!ready) return kIOReturnNotReady;
    auto row = static_cast<uint8_t *>(IOMalloc(TVK_ROW));
    if (!row) return kIOReturnNoMemory;
    const auto from = reinterpret_cast<const uint8_t *>(picture->getVirtualAddress());
    int bad = 0;
    for (unsigned y = 0; y < TVK_H && !bad; ++y) {
        const int place = __atomic_load_n(&away, __ATOMIC_ACQUIRE) ? newest : -1;
        if (place < 0) __builtin_memcpy(row, from + y * frames.info.bytesPerRow, TVK_ROW);
        else for (unsigned x = 0; x < TVK_W; ++x)
            reinterpret_cast<uint32_t *>(row)[x] = *reinterpret_cast<volatile uint32_t *>(placeBase(place) + tvkPlaceAt(x, y));
        bad = copyout(row, user_addr_t(address + y * TVK_ROW), TVK_ROW);
    }
    IOFree(row, TVK_ROW);
    return bad ? kIOReturnVMError : kIOReturnSuccess;
}

TVKDisplayPipe *tvkFirstPipe; // lives until a restart: the screen is never disconnected
bool TVKDisplayPipe::init(IOGraphicsAccelerator2 *accel, IOAccelDisplayMachine *machine,
                          IOFramebuffer *fb, unsigned int at) {
    if (at || (tvkFirstPipe && tvkFirstPipe != this)) tvkPresentOff();
    index = at;
    screen = fb;
    owner = accel;
    if (!at) { tvkScanService = accel; tvkFirstPipe = this; }
    TVKSTEP("pipe init: calling IOAccelLegacyDisplayPipe::init");
    bool ok = IOAccelLegacyDisplayPipe::init(accel, machine, fb, at);
    // A refused pipe goes away: nothing may reach it through this pointer (review 2027-01-01).
    if (!ok && tvkFirstPipe == this) tvkFirstPipe = nullptr;
    if (ok && !at) {
        tvkScreen = fb;
        if (tvkPipeLevel == 2 && frames.worker) thread_call_enter(frames.worker);
    }
    PIPELOG("init framebuffer %s -> %d", fb ? fb->getName() : "(none)", ok);
    tvkStartSee();
    return ok;
}

// Hand out the screen's memory. Without it the pipe never goes active and macOS answers kIOReturnNotReady to every
// picture the chip put together (2026-12-30 10:08). poke 7 turns it off.
int tvkGive = 1;
IOAccelMemory *TVKDisplayPipe::initFramebufferResource(unsigned int at, IOAccelResource2 *resource) {
    // nullptr is the family's own default: it gets no memory object for the
    // screen. The swap worker copies the locked picture.
    tvkStartSee();
    // frames.lock exists only at tvkaccelpipe=2 (tvkFramesStart). Since tvkGive defaults to 1 the first test no longer
    // stops level 1, and IOLockLock(nullptr) is a panic (review 2027-01-01).
    if ((!scanning() && !__atomic_load_n(&tvkGive, __ATOMIC_ACQUIRE)) || at || index || !resource || !frames.lock) {
        PIPELOG("framebuffer resource %u asked for, none given", at);
        return nullptr;
    }
    IOLockLock(frames.lock);
    const bool mapped = frames.mapped;
    const unsigned row = mapped ? frames.info.bytesPerRow : 0;
    IOLockUnlock(frames.lock);
    // The window the copy writes through, as the framebuffer driver describes it. Stolen memory behind it is
    // block-linear (display storage 0x8003 or 0x8000), so its own address is not a picture in rows.
    IOByteCount length = 0;
    const unsigned long long base = mapped ? picture->getPhysicalSegment(0, &length) : 0;
    const unsigned long long bytes = (unsigned long long)row * TVK_H;
    if (!base || !bytes || length < bytes || picture->getLength() < bytes) {
        IOLog("TVKAccel scan: framebuffer resource NOT given, mapped %d base 0x%llx contiguous %llu of %llu\n",
              mapped, base, (unsigned long long)length, bytes);
        return nullptr;
    }
    IOAccelMemory *memory = tvkScanoutMemory(owner, resource, base, bytes, row);
    IOLog("TVKAccel scan: framebuffer resource %s, window 0x%llx row %u bytes %llu\n",
          memory ? "GIVEN" : "could not be made", base, row, bytes);
    if (memory) scanOwes();
    return memory;
}

// Log only. The two flags NullMoth prints when a pipe takes no pictures (nvrm-accel.cpp:632), at the offsets it uses.
// They come from newer macOS versions, so the values are a hint here, not proof.
void TVKDisplayPipe::report(const char *when) {
    if (OSTypeID(IOAccelLegacyDisplayPipe)->getClassSize() <= 0x298) return;
    auto p = reinterpret_cast<const volatile uint8_t *>(this);
    IOLog("TVKAccel gates %s: pipe %u active %u, defer %u\n", when, index, p[0x298], p[0x282]);
}

IOReturn TVKDisplayPipe::validateTransaction(IOAccelDisplayPipeTransaction2 *txn) {
    PIPELOG("validate");
    STARTLOG(6, "pipe %u validate, transaction given %d", index, txn != nullptr);
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::validateTransaction(txn);
    return kIOReturnSuccess;
}

bool TVKDisplayPipe::isTransactionComplete(IOAccelDisplayPipeTransaction2 *txn) {
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::isTransactionComplete(txn);
    return true; // the copy is finished before performTransaction returns
}

IOReturn TVKDisplayPipe::performTransaction(IOAccelDisplayPipeTransaction2 *txn) {
    PIPELOG("perform");
    STARTLOG(6, "pipe %u perform, transaction given %d", index, txn != nullptr);
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::performTransaction(txn);
    return copyFrame(txn);
}

IOReturn TVKDisplayPipe::copyFrame(IOAccelDisplayPipeTransaction2 *txn) {
    if (!txn || !screen) return kIOReturnBadArgument;
    if (index && tvkPresentMode) {
        auto rc = tvkPresentOff();
        if (rc != kIOReturnSuccess) return rc;
    }
    IOSurface *s = txn->getPlaneIOSurface(0, 0);
    if (!scanning()) return s ? copyLater(s) : kIOReturnSuccess; // a gamma or options change carries no picture
    const IOReturn result = s ? copyScanned(s) : planeWithout(txn->getPlaneResource(0, 0));
    countTransactions();
    return result;
}

void TVKDisplayPipe::free() {
    tvkPresentOff();
    IOAccelLegacyDisplayPipe::free();
}
OSDefineMetaClassAndStructors(TVKDisplayPipe, IOAccelLegacyDisplayPipe)

void tvkOfferFramebuffers(IOService *card, IOAccelDisplayMachine *machine) {
    if (!card || !machine) return;
    OSDictionary *wanted = IOService::serviceMatching("IOFramebuffer");
    if (!wanted) return;
    OSIterator *found = IOService::getMatchingServices(wanted);
    wanted->release();
    if (!found) return;
    while (OSObject *object = found->getNextObject()) {
        IOFramebuffer *fb = OSDynamicCast(IOFramebuffer, object);
        if (!fb) continue;
        // Only framebuffers below our own card in the registry.
        IORegistryEntry *up = fb->getProvider();
        for (int step = 0; up && up != card && step < 8; ++step) up = up->getParentEntry(gIOServicePlane);
        if (up != card) continue;
        IOLog("TVKAccel offering framebuffer %s\n", fb->getName());
        TVKSTEP("calling found_framebuffer");
        machine->found_framebuffer(fb);
        IOLog("TVKAccel framebuffer count now %u\n", machine->getFramebufferCount());
    }
    found->release();
}

// Logged first and called last, because the kit calls some of these void that
// return a result; a tail call leaves it alone.
void TVKDisplayPipe::enableVBLInterrupt() { PIPELOG("wants the vertical blank"); STARTLOG(4, "pipe %u enable vertical blank", index); IOAccelLegacyDisplayPipe::enableVBLInterrupt(); }
void TVKDisplayPipe::enableTransactionInterrupt() { PIPELOG("wants the transaction interrupt"); STARTLOG(4, "pipe %u enable transaction interrupt", index); IOAccelLegacyDisplayPipe::enableTransactionInterrupt(); }
OSObject *TVKDisplayPipe::newDisplayPipeTransaction() {
    PIPELOG("new transaction");
    OSObject *made = IOAccelLegacyDisplayPipe::newDisplayPipeTransaction();
    STARTLOG(4, "pipe %u new transaction, given %d", index, made != nullptr);
    return made;
}
void TVKDisplayPipe::submitTransaction(IOAccelDisplayPipeTransaction2 *txn) { PIPELOG("submit"); STARTLOG(4, "pipe %u submit, given %d", index, txn != nullptr); IOAccelLegacyDisplayPipe::submitTransaction(txn); }
void TVKDisplayPipe::beginTransaction(IOAccelEvent *event) { PIPELOG("begin"); STARTLOG(4, "pipe %u begin transaction", index); IOAccelLegacyDisplayPipe::beginTransaction(event); }
void TVKDisplayPipe::signalTransactionComplete(IOAccelEvent *event) { PIPELOG("complete"); STARTLOG(4, "pipe %u signal transaction complete", index); IOAccelLegacyDisplayPipe::signalTransactionComplete(event); }
void TVKDisplayPipe::submitScanoutFlipBuffer(IOAccelEvent *event, unsigned int at, IOAccelResource2 *a, IOAccelResource2 *b) {
    PIPELOG("scanout flip %u, %d %d", at, a != nullptr, b != nullptr);
    STARTLOG(4, "pipe %u scanout flip %u, given %d %d", index, at, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::submitScanoutFlipBuffer(event, at, a, b);
}
void TVKDisplayPipe::submitFlipBuffer(IOAccelEvent *event, unsigned int at, IOAccelResource2 *a, IOAccelResource2 *b) {
    PIPELOG("flip %u, %d %d", at, a != nullptr, b != nullptr);
    STARTLOG(4, "pipe %u flip %u, given %d %d", index, at, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::submitFlipBuffer(event, at, a, b);
}
void TVKDisplayPipe::setupFullScreen(IOAccelResource2 *a, IOAccelResource2 *b) { PIPELOG("set up full screen"); STARTLOG(4, "pipe %u set up full screen, given %d %d", index, a != nullptr, b != nullptr); IOAccelLegacyDisplayPipe::setupFullScreen(a, b); }
void TVKDisplayPipe::setupScanout(IOAccelResource2 *a, IOAccelResource2 *b) { PIPELOG("set up scanout"); STARTLOG(4, "pipe %u set up scanout, given %d %d", index, a != nullptr, b != nullptr); IOAccelLegacyDisplayPipe::setupScanout(a, b); }
bool TVKDisplayPipe::isCurrentModeAcceleratorBacked() {
    const bool backed = IOAccelLegacyDisplayPipe::isCurrentModeAcceleratorBacked();
    PIPELOG("mode backed by the accelerator: %d", backed);
    const bool answer = tvkPanelAnswer(1, index, backed);
    tvkStartSee();
    STARTLOG(8, "pipe %u mode backed: %d -> %d", index, backed, answer);
    return answer;
}
void TVKDisplayPipe::destroyFramebufferResource(unsigned int at, IOAccelResource2 *res) {
    STARTLOG(4, "pipe %u destroy framebuffer resource %u, given %d", index, at, res != nullptr);
    IOAccelLegacyDisplayPipe::destroyFramebufferResource(at, res);
}
void TVKDisplayPipe::displayModeWillChange() {
    tvkPresentOff();
    tvkStartSee();
    STARTLOG(4, "pipe %u displayModeWillChange", index);
    IOAccelLegacyDisplayPipe::displayModeWillChange();
}
void TVKDisplayPipe::displayModeDidChange() {
    tvkStartSee();
    STARTLOG(4, "pipe %u displayModeDidChange", index);
    IOAccelLegacyDisplayPipe::displayModeDidChange();
}
void TVKDisplayPipe::disableVBLInterrupt() {
    STARTLOG(4, "pipe %u disableVBLInterrupt", index);
    IOAccelLegacyDisplayPipe::disableVBLInterrupt();
}
void TVKDisplayPipe::disableTransactionInterrupt() {
    STARTLOG(4, "pipe %u disableTransactionInterrupt", index);
    IOAccelLegacyDisplayPipe::disableTransactionInterrupt();
}
void TVKDisplayPipe::framebufferTerminated() {
    tvkPresentOff();
    STARTLOG(4, "pipe %u framebufferTerminated", index);
    IOAccelLegacyDisplayPipe::framebufferTerminated();
}
void TVKDisplayPipe::willPowerOff() {
    tvkPresentOff();
    STARTLOG(4, "pipe %u willPowerOff", index);
    IOAccelLegacyDisplayPipe::willPowerOff();
}
void TVKDisplayPipe::didPowerOn() {
    STARTLOG(4, "pipe %u didPowerOn", index);
    IOAccelLegacyDisplayPipe::didPowerOn();
}
void TVKDisplayPipe::framebuffer_will_power_off() {
    tvkPresentOff();
    STARTLOG(4, "pipe %u framebuffer_will_power_off", index);
    IOAccelLegacyDisplayPipe::framebuffer_will_power_off();
}
void TVKDisplayPipe::framebuffer_did_power_on() {
    STARTLOG(4, "pipe %u framebuffer_did_power_on", index);
    IOAccelLegacyDisplayPipe::framebuffer_did_power_on();
}
void TVKDisplayPipe::framebuffer_terminated() {
    tvkPresentOff();
    STARTLOG(4, "pipe %u framebuffer_terminated", index);
    IOAccelLegacyDisplayPipe::framebuffer_terminated();
}
void TVKDisplayPipe::copyCapabilities() {
    STARTLOG(4, "pipe %u copyCapabilities", index);
    IOAccelLegacyDisplayPipe::copyCapabilities();
}
void TVKDisplayPipe::wsaaEnterDefer(int v) {
    STARTLOG(4, "pipe %u wsaaEnterDefer %d", index, v);
    IOAccelLegacyDisplayPipe::wsaaEnterDefer(v);
}
void TVKDisplayPipe::wsaaWillExitDefer(int v) {
    STARTLOG(4, "pipe %u wsaaWillExitDefer %d", index, v);
    IOAccelLegacyDisplayPipe::wsaaWillExitDefer(v);
}
void TVKDisplayPipe::wsaaDidExitDefer(int v) {
    STARTLOG(4, "pipe %u wsaaDidExitDefer %d", index, v);
    IOAccelLegacyDisplayPipe::wsaaDidExitDefer(v);
}
void TVKDisplayPipe::wsaaWillEnterDefer(int v) {
    STARTLOG(4, "pipe %u wsaaWillEnterDefer %d", index, v);
    IOAccelLegacyDisplayPipe::wsaaWillEnterDefer(v);
}
void TVKDisplayPipe::wsaaDidEnterDefer(int v) {
    STARTLOG(4, "pipe %u wsaaDidEnterDefer %d", index, v);
    IOAccelLegacyDisplayPipe::wsaaDidEnterDefer(v);
}
void TVKDisplayPipe::getDisplayModePipeScalerSetup(IOAccelDisplayPipeScaler *s) {
    STARTLOG(4, "pipe %u scaler setup, given %d", index, s != nullptr);
    IOAccelLegacyDisplayPipe::getDisplayModePipeScalerSetup(s);
}
void TVKDisplayPipe::getStampIndex() const {
    STARTLOG(4, "pipe %u stamp index", index);
    IOAccelLegacyDisplayPipe::getStampIndex();
}
OSObject *TVKDisplayPipe::createWorkLoop() {
    OSObject *loop = IOAccelLegacyDisplayPipe::createWorkLoop();
    STARTLOG(4, "pipe %u work loop, given %d", index, loop != nullptr);
    return loop;
}
bool TVKDisplayPipe::initScanoutResource(unsigned int at, IOAccelResource2 *res) {
    const auto r = IOAccelLegacyDisplayPipe::initScanoutResource(at, res);
    STARTLOG(4, "pipe %u scanout resource %u, given %d -> %d", index, at, res != nullptr, r);
    return r;
}
void TVKDisplayPipe::destroyScanoutResource(unsigned int at, IOAccelResource2 *res) {
    STARTLOG(4, "pipe %u destroy scanout resource %u, given %d", index, at, res != nullptr);
    IOAccelLegacyDisplayPipe::destroyScanoutResource(at, res);
}
void TVKDisplayPipe::setStereo(IOAccelStereoMode mode) {
    STARTLOG(4, "pipe %u stereo mode", index);
    IOAccelLegacyDisplayPipe::setStereo(mode);
}
void TVKDisplayPipe::needsSecondaryFramebufferResources() {
    STARTLOG(4, "pipe %u asks for secondary framebuffer resources", index);
    IOAccelLegacyDisplayPipe::needsSecondaryFramebufferResources();
}
bool TVKDisplayPipe::isHardwareMirrorOfPipe(IOAccelLegacyDisplayPipe *other) {
    const auto r = IOAccelLegacyDisplayPipe::isHardwareMirrorOfPipe(other);
    STARTLOG(4, "pipe %u hardware mirror, other given %d -> %d", index, other != nullptr, r);
    return r;
}
void TVKDisplayPipe::resetFullScreen(IOAccelEvent *e, IOAccelResource2 *a, IOAccelResource2 *b) {
    STARTLOG(4, "pipe %u resetFullScreen, given %d %d", index, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::resetFullScreen(e, a, b);
}
void TVKDisplayPipe::resetScanout(IOAccelEvent *e, IOAccelResource2 *a, IOAccelResource2 *b) {
    STARTLOG(4, "pipe %u resetScanout, given %d %d", index, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::resetScanout(e, a, b);
}

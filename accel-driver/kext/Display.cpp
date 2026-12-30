// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Copies WindowServer's finished frames onto the picture the firmware set up.
// The copy is done by the CPU. That is slow, but it touches no display register,
// no screen mode and no clock.
// Adapted from NullMoth Systems' NVDisplayPipe::performTransaction
// (nvrm-accel.cpp:1491 at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread_call.h>
#include <kern/task.h>
#include <sys/systm.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include "Display.h"
#include "Frame.h"
#include "Rows.h"
#include "Pick.h"
#include "Strokes.h"
#include "Beam.h"

int tvkPipeLevel = 0;
int tvkConnected = 0;
IOFramebuffer *tvkScreen = nullptr;

void tvkStep(const char *what) {
    static unsigned step;
    IOLog("TVKAccel step %u: %s\n", __atomic_add_fetch(&step, 1u, __ATOMIC_RELAXED), what);
    IOSleep(300);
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

static void showWorker(thread_call_param_t, thread_call_param_t);
bool tvkFramesStart() {
    if (tvkPipeLevel != 2) return true;
    if (!frames.lock) frames.lock = IOLockAlloc();
    if (!frames.worker) frames.worker = thread_call_allocate(showWorker, nullptr);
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
    task_t fallback = frames.mapped && frames.again && !frames.locked ? frames.owner : nullptr;
    if (fallback) task_reference(fallback);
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
        SCREENLOG("locked frame selected");
        copyFrame(from, previous, dirty, compare);
        IOLockLock(frames.lock);
        frames.displayed = from;
        frames.edited = false;
        frames.displayedHistory = history;
        frames.reading = -1;
        IOLockUnlock(frames.lock);
    } else if (fallback) {
        fallbackPicture(fallback, epoch);
        task_deallocate(fallback);
    } else if (!frames.mapped) dropped("screen unavailable");
    finishDisplay();
}

// The transaction supplies a live IOSurface, unlike the locked snapshot.
// Verify bottom-up before the first write. This catches changes, not a fence.
static IOReturn copyPicture(IOSurface *s) {
    if (!frames.lock) return kIOReturnNotReady;
    IOLockLock(frames.lock);
    if (frames.busy) {
        frames.trial = 0;
        IOLockUnlock(frames.lock);
        dropped("collision");
        return kIOReturnBusy;
    }
    frames.busy = true;
    if (frames.trial && trialExpired()) frames.trial = 0;
    const unsigned active = frames.answered ? frames.trial : 0;
    const auto epoch = frames.epoch;
    IOLockUnlock(frames.lock);
    struct Guard { ~Guard() { finishDisplay(); } } guard;
    const auto result = stagePicture(s, epoch, false, active);
    IOLockLock(frames.lock);
    frames.trial = 0;
    IOLockUnlock(frames.lock);
    static TVKBurst burst;
    if (active || (__atomic_load_n(&tvkTrace, __ATOMIC_ACQUIRE) > 0 && tvkBurst(&burst, 3)))
        IOLog("TVKAccel panel IOSurface %u pitch %llu trial %u result 0x%x\n",
              s->getSurfaceID(), (unsigned long long)s->getBytesPerRow(), active, result);
    return result;
}

static IOReturn stagePicture(IOSurface *s, uint64_t epoch, bool fallback, unsigned active) {
    if (!frames.mapped) return kIOReturnNotReady;
    const auto &i = frames.info;
    auto frame = s->getMemoryDescriptor();
    const auto pitch = s->getBytesPerRow();
    if (!frame || tvkFrameProblem(s->getPixelFormat(), s->getWidth(), s->getHeight(), pitch, frame->getLength(),
        i.activeWidth, i.activeHeight, i.bytesPerRow, i.bitsPerPixel, picture->getLength())) return kIOReturnUnsupported;
    static uint8_t *snapshot;
    if (!snapshot) snapshot = static_cast<uint8_t *>(IOMalloc(TVK_SIZE + TVK_ROW));
    if (!snapshot) return kIOReturnNoMemory;
    if (frame->prepare() != kIOReturnSuccess) return kIOReturnVMError;
    IOReturn result = kIOReturnSuccess;
    for (unsigned y = 0; y < TVK_H; ++y)
        if (frame->readBytes(y * pitch, snapshot + y * TVK_ROW, TVK_ROW) != TVK_ROW) {
            result = kIOReturnIOError;
            break;
        }
    // TVKMetal linearizes the image before publishing the store. The
    // reverse pass catches reuse during staging, not an unfinished fence.
    bool hasColor = false;
    auto check = snapshot + TVK_SIZE;
    for (unsigned y = TVK_H; result == kIOReturnSuccess && y--;) {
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
    if (result != kIOReturnSuccess) { dropped("transaction"); return result; }
    auto dst = reinterpret_cast<uint8_t *>(picture->getVirtualAddress());
    for (unsigned y = 0; y < TVK_H; ++y)
        __builtin_memcpy(dst + y * i.bytesPerRow, snapshot + y * TVK_ROW, TVK_ROW);
    return result;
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
        __builtin_memcpy(row, from + y * frames.info.bytesPerRow, TVK_ROW);
        bad = copyout(row, user_addr_t(address + y * TVK_ROW), TVK_ROW);
    }
    IOFree(row, TVK_ROW);
    return bad ? kIOReturnVMError : kIOReturnSuccess;
}

bool TVKDisplayPipe::init(IOGraphicsAccelerator2 *accel, IOAccelDisplayMachine *machine,
                          IOFramebuffer *fb, unsigned int at) {
    index = at;
    screen = fb;
    TVKSTEP("pipe init: calling IOAccelLegacyDisplayPipe::init");
    bool ok = IOAccelLegacyDisplayPipe::init(accel, machine, fb, at);
    if (ok && !at) {
        tvkScreen = fb;
        if (tvkPipeLevel == 2 && frames.worker) thread_call_enter(frames.worker);
    }
    PIPELOG("init framebuffer %s -> %d", fb ? fb->getName() : "(none)", ok);
    return ok;
}

IOAccelMemory *TVKDisplayPipe::initFramebufferResource(unsigned int at, IOAccelResource2 *) {
    // nullptr is the family's own default: it gets no memory object for the
    // screen. The swap worker copies the locked picture.
    PIPELOG("framebuffer resource %u asked for, none given", at);
    return nullptr;
}

IOReturn TVKDisplayPipe::validateTransaction(IOAccelDisplayPipeTransaction2 *txn) {
    PIPELOG("validate");
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::validateTransaction(txn);
    return kIOReturnSuccess;
}

bool TVKDisplayPipe::isTransactionComplete(IOAccelDisplayPipeTransaction2 *txn) {
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::isTransactionComplete(txn);
    return true; // the copy is finished before performTransaction returns
}

IOReturn TVKDisplayPipe::performTransaction(IOAccelDisplayPipeTransaction2 *txn) {
    PIPELOG("perform");
    if (tvkPipeLevel < 2) return IOAccelLegacyDisplayPipe::performTransaction(txn);
    return copyFrame(txn);
}

IOReturn TVKDisplayPipe::copyFrame(IOAccelDisplayPipeTransaction2 *txn) {
    if (!txn || !screen) return kIOReturnBadArgument;
    IOSurface *s = txn->getPlaneIOSurface(0, 0);
    return s ? copyPicture(s) : kIOReturnSuccess; // a gamma or options change carries no picture
}

void TVKDisplayPipe::free() {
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
void TVKDisplayPipe::enableVBLInterrupt() { PIPELOG("wants the vertical blank"); IOAccelLegacyDisplayPipe::enableVBLInterrupt(); }
void TVKDisplayPipe::enableTransactionInterrupt() { PIPELOG("wants the transaction interrupt"); IOAccelLegacyDisplayPipe::enableTransactionInterrupt(); }
OSObject *TVKDisplayPipe::newDisplayPipeTransaction() { PIPELOG("new transaction"); return IOAccelLegacyDisplayPipe::newDisplayPipeTransaction(); }
void TVKDisplayPipe::submitTransaction(IOAccelDisplayPipeTransaction2 *txn) { PIPELOG("submit"); IOAccelLegacyDisplayPipe::submitTransaction(txn); }
void TVKDisplayPipe::beginTransaction(IOAccelEvent *event) { PIPELOG("begin"); IOAccelLegacyDisplayPipe::beginTransaction(event); }
void TVKDisplayPipe::signalTransactionComplete(IOAccelEvent *event) { PIPELOG("complete"); IOAccelLegacyDisplayPipe::signalTransactionComplete(event); }
void TVKDisplayPipe::submitScanoutFlipBuffer(IOAccelEvent *event, unsigned int at, IOAccelResource2 *a, IOAccelResource2 *b) {
    PIPELOG("scanout flip %u, %d %d", at, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::submitScanoutFlipBuffer(event, at, a, b);
}
void TVKDisplayPipe::submitFlipBuffer(IOAccelEvent *event, unsigned int at, IOAccelResource2 *a, IOAccelResource2 *b) {
    PIPELOG("flip %u, %d %d", at, a != nullptr, b != nullptr);
    IOAccelLegacyDisplayPipe::submitFlipBuffer(event, at, a, b);
}
void TVKDisplayPipe::setupFullScreen(IOAccelResource2 *a, IOAccelResource2 *b) { PIPELOG("set up full screen"); IOAccelLegacyDisplayPipe::setupFullScreen(a, b); }
void TVKDisplayPipe::setupScanout(IOAccelResource2 *a, IOAccelResource2 *b) { PIPELOG("set up scanout"); IOAccelLegacyDisplayPipe::setupScanout(a, b); }
bool TVKDisplayPipe::isCurrentModeAcceleratorBacked() {
    const bool backed = IOAccelLegacyDisplayPipe::isCurrentModeAcceleratorBacked();
    PIPELOG("mode backed by the accelerator: %d", backed);
    return tvkPanelAnswer(1, index, backed);
}

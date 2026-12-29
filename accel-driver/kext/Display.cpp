// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Copies WindowServer's finished frames onto the picture the firmware set up.
// The copy is done by the CPU. That is slow, but it touches no display register,
// no screen mode and no clock.
// Adapted from NullMoth Systems' NVDisplayPipe::performTransaction
// (nvrm-accel.cpp:1491 at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread_call.h>
#include <kern/task.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include "Display.h"
#include "Frame.h"

int tvkPipeLevel = 0;
int tvkConnected = 0;
IOFramebuffer *tvkScreen = nullptr;

void tvkStep(const char *what) {
    static unsigned step;
    IOLog("TVKAccel step %u: %s\n", __atomic_add_fetch(&step, 1u, __ATOMIC_RELAXED), what);
    IOSleep(300);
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

static IOReturn copyPicture(IOSurface *s) {
    IOPixelInformation info;
    if (!screenInfo(&info)) {
        SCREENLOG("framebuffer would not describe its screen");
        return kIOReturnNotReady;
    }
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
    IOMemoryDescriptor *frame = s->getMemoryDescriptor();
    if (!frame) return kIOReturnNoMemory;

    const unsigned long long w = s->getWidth(), h = s->getHeight(), pitch = s->getBytesPerRow();
    const char *problem = tvkFrameProblem(s->getPixelFormat(), w, h, pitch, frame->getLength(),
        info.activeWidth, info.activeHeight, info.bytesPerRow, info.bitsPerPixel, picture->getLength());
    if (problem) {
        SCREENLOG("surface 0x%x %llux%llu format 0x%08x refused: %s",
                s->getSurfaceID(), w, h, s->getPixelFormat(), problem);
        return kIOReturnUnsupported;
    }
    if (frame->prepare() != kIOReturnSuccess) return kIOReturnVMError;
    uint8_t *to = reinterpret_cast<uint8_t *>(picture->getVirtualAddress());
    IOReturn result = kIOReturnSuccess;
    for (unsigned long long y = 0; y < h; ++y) {
        if (frame->readBytes(y * pitch, to + y * info.bytesPerRow, 4 * w) != 4 * w) {
            result = kIOReturnIOError;
            break;
        }
    }
    frame->complete();
    static unsigned frames;
    const unsigned n = __atomic_add_fetch(&frames, 1u, __ATOMIC_RELAXED);
    if (n <= 6 || n % 256 == 0) { // enough to tell a picture from one flat colour
        unsigned drawn = 0, varied = 0;
        const uint32_t first = *reinterpret_cast<uint32_t *>(to) & 0xffffff;
        for (unsigned i = 0; i < 256; ++i) {
            const uint32_t v = *reinterpret_cast<uint32_t *>(to + (h * (i / 16) / 16) * info.bytesPerRow +
                                                             4 * (w * (i % 16) / 16)) & 0xffffff;
            drawn += v != 0;
            varied += v != first;
        }
        IOLog("TVKAccel screen: frame %u, surface 0x%x copied -> 0x%x, of 256 points %u drawn, %u varied\n",
              n, s->getSurfaceID(), result, drawn, varied);
    }
    return result;
}

// WindowServer swaps its surface's buffers without sending the pipe a
// transaction (run 51), and the family only keeps books about those buffers. The
// pixels are in the shared picture it draws into. The surface's own number is
// unrelated (run 53), and WindowServer's sandbox lets it tell us nothing (run 54),
// so we look for the picture of exactly the screen's size and format. Done on a
// separate thread: the swap holds the accelerator's lock, and IOSurface has its own.
extern "C" void *_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(void *root, unsigned int id, task_t task);
static struct {
    thread_call_t worker;
    task_t owner; // WindowServer, with a reference held so the pointer stays good
    bool fresh;   // owner changed: search again
    IOSurface *surface;
    unsigned misses;
} shown;

static IOSurface *findPicture(task_t owner) {
    static IOService *root;
    if (!root) {
        OSDictionary *wanted = IOService::serviceMatching("IOSurfaceRoot");
        OSIterator *found = wanted ? IOService::getMatchingServices(wanted) : nullptr;
        if (wanted) wanted->release();
        root = found ? OSDynamicCast(IOService, found->getNextObject()) : nullptr;
        if (root) root->retain();
        if (found) found->release();
        if (!root) return nullptr;
    }
    IOPixelInformation info;
    if (!screenInfo(&info)) return nullptr;
    // Low numbers only: the picture is made as WindowServer starts (0x2 in every run).
    IOSurface *best = nullptr;
    unsigned fitting = 0;
    for (unsigned id = 1; id <= 64; ++id) {
        auto s = reinterpret_cast<IOSurface *>(_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(root, id, owner));
        if (!s) continue; // otherwise retained for us
        const bool fits = s->getWidth() == info.activeWidth && s->getHeight() == info.activeHeight &&
                          s->getPixelFormat() == TVK_BGRA;
        if (fits) SCREENLOG("picture 0x%x fits the screen", id);
        fitting += fits;
        if (fits && !best) best = s;
        else reinterpret_cast<OSObject *>(s)->release();
    }
    SCREENLOG("%u pictures fit the screen", fitting);
    return best;
}

static void showWorker(thread_call_param_t, thread_call_param_t) {
    if (__atomic_exchange_n(&shown.fresh, false, __ATOMIC_ACQ_REL)) {
        if (shown.surface) reinterpret_cast<OSObject *>(shown.surface)->release();
        shown.surface = nullptr;
        shown.misses = 0;
    }
    if (!shown.surface && shown.misses < 64) {
        shown.surface = findPicture(shown.owner);
        if (!shown.surface) ++shown.misses;
    }
    if (shown.surface) copyPicture(shown.surface);
}

// Called with the accelerator's lock held, so only one swap at a time.
void tvkShow() {
    if (tvkPipeLevel < 2 || !tvkLive()) return;
    if (!shown.worker) shown.worker = thread_call_allocate(showWorker, nullptr);
    if (!shown.worker) return;
    if (shown.owner != current_task()) {
        // The old owner's reference is kept on purpose: the worker may still be
        // using it. One small leak per WindowServer restart.
        task_reference(current_task());
        shown.owner = current_task();
        __atomic_store_n(&shown.fresh, true, __ATOMIC_RELEASE);
    }
    thread_call_enter(shown.worker);
}

bool TVKDisplayPipe::init(IOGraphicsAccelerator2 *accel, IOAccelDisplayMachine *machine,
                          IOFramebuffer *fb, unsigned int at) {
    index = at;
    screen = fb;
    TVKSTEP("pipe init: calling IOAccelLegacyDisplayPipe::init");
    bool ok = IOAccelLegacyDisplayPipe::init(accel, machine, fb, at);
    if (ok && !at) tvkScreen = fb;
    PIPELOG("init framebuffer %s -> %d", fb ? fb->getName() : "(none)", ok);
    return ok;
}

IOAccelMemory *TVKDisplayPipe::initFramebufferResource(unsigned int at, IOAccelResource2 *) {
    // nullptr is the family's own default: it gets no memory object for the
    // screen, and frames reach it through performTransaction's copy.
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
    return backed;
}

// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// The path from WindowServer to the screen: a display pipe for the boot
// framebuffer. Off unless tvkaccelpipe is set, because WindowServer behaves
// differently the moment a pipe exists.
// The class shape follows NullMoth Systems' NVDisplayPipe (nvaccel_stubs.h and
// nvrm-accel.cpp at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Strokes.h"
#include "re/IOGraphicsAccelerator2.h"
#include "iofam/IOAccelLegacyDisplayPipe.h"
#include "iofam/IOAccelDisplayMachine.h"

// 0 off, 1 the pipe exists and every transaction is left to Apple's base class,
// 2 finished frames are copied to the screen. Written once at module load.
extern int tvkPipeLevel;
extern bool tvkCompareRows;
IOReturn tvkPanelTrial(uint64_t which);
bool tvkPanelAnswer(unsigned which, unsigned index, bool base);

// Set once, by root, after boot. Until then the family gets the same answers as
// with the screen path off, whatever the boot argument says.
extern int tvkConnected;
static inline bool tvkLive() {
    return tvkPipeLevel && __atomic_load_n(&tvkConnected, __ATOMIC_ACQUIRE);
}

// A numbered log line before a family call, then a short wait so a log stream on
// another computer receives it before a panic can stop this one.
void tvkStep(const char *what);
// The first four times at each place, so per-frame calls don't flood or stall.
#define TVKSTEP(what) do { static unsigned times; \
    if (__atomic_fetch_add(&times, 1u, __ATOMIC_RELAXED) < 4) tvkStep(what); } while (0)

// True for the first `most` calls of each five seconds. Counting from the start
// let the login screen use up every line before the desktop came (2026-12-29).
struct TVKBurst { uint64_t since; unsigned said; };
bool tvkBurst(TVKBurst *b, unsigned most);

class IOFramebuffer;
class IOMemoryMap;

class TVKDisplayPipe : public IOAccelLegacyDisplayPipe {
    OSDeclareDefaultStructors(TVKDisplayPipe)
public:
    bool init(IOGraphicsAccelerator2 *accel, IOAccelDisplayMachine *machine,
              IOFramebuffer *fb, unsigned int index) APPLE_KEXT_OVERRIDE;
    IOAccelMemory *initFramebufferResource(unsigned int index, IOAccelResource2 *res) APPLE_KEXT_OVERRIDE;
    IOReturn validateTransaction(IOAccelDisplayPipeTransaction2 *txn) APPLE_KEXT_OVERRIDE;
    IOReturn performTransaction(IOAccelDisplayPipeTransaction2 *txn) APPLE_KEXT_OVERRIDE;
    bool isTransactionComplete(IOAccelDisplayPipeTransaction2 *txn) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    // Passed on unchanged and only logged: which way frames try to leave.
    void enableVBLInterrupt() APPLE_KEXT_OVERRIDE;
    void enableTransactionInterrupt() APPLE_KEXT_OVERRIDE;
    OSObject *newDisplayPipeTransaction() APPLE_KEXT_OVERRIDE;
    void submitTransaction(IOAccelDisplayPipeTransaction2 *txn) APPLE_KEXT_OVERRIDE;
    void beginTransaction(IOAccelEvent *event) APPLE_KEXT_OVERRIDE;
    void signalTransactionComplete(IOAccelEvent *event) APPLE_KEXT_OVERRIDE;
    void submitScanoutFlipBuffer(IOAccelEvent *, unsigned int, IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void submitFlipBuffer(IOAccelEvent *, unsigned int, IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void setupFullScreen(IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void setupScanout(IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    bool isCurrentModeAcceleratorBacked() APPLE_KEXT_OVERRIDE;
private:
    // Belongs to the boot display. We never release or reconfigure it.
    IOFramebuffer *screen;
    unsigned index;
    IOReturn copyFrame(IOAccelDisplayPipeTransaction2 *txn);
};

// Hands every framebuffer on our own graphics card to the display machine. Used
// when the family's sweep at start found none.
void tvkOfferFramebuffers(IOService *card, IOAccelDisplayMachine *machine);

// The framebuffer the first pipe was made for, nullptr until there is one.
extern IOFramebuffer *tvkScreen;
// Agdc.cpp: answers WindowServer's question about which framebuffer is ours.
bool tvkStartDeviceControl(IOService *card, IOFramebuffer *screen);
// Per-surface history. Family calls serialize this object's lock/unlock pairs.
struct TVKCapture {
    uint64_t source, epoch, address, since;
    uint64_t known[4]; // diagnostic IDs only, scoped to this surface
    unsigned pitch, depth, w, h;
    TVKRegion region;
    uint8_t *stroke;
    unsigned bytes;
    bool ready;
    bool whole; // the buffer is the whole screen, not a stroke
    int staging;
};
void tvkShow(TVKCapture &c);
void tvkBeginFrame(TVKCapture &c);
void tvkTakeStroke(TVKCapture &c);
void tvkPaintStroke(TVKCapture &c);
void tvkSetRow(IOAccelResource2 *resource, unsigned bytes); // Objects.h
bool tvkGiveFrame(TVKCapture &c);
extern int tvkForward;
extern int tvkTrace;
bool tvkFramesStart();
void tvkTakeFrame(TVKCapture &c, unsigned long long spent);
void tvkFinishFrame(TVKCapture &c, bool success);
void tvkForgetFrame(TVKCapture &c);
void tvkInvalidateRows();
// Lets each copy wait, at most one refresh, until it can't be seen halfway. Only reads the card's registers. Off until root asks.
extern int tvkBeam;
void tvkBeamStart(const volatile uint8_t *registers);
// Copies what the panel shows to the caller's memory, 1280x800 BGRA. For our own checks: macOS's screenshots never see it.
IOReturn tvkPhoto(uint64_t address);
// Surface.cpp: nullptr until the screen is connected.
OSObject *tvkMakeSurface();
OSObject *tvkMake2DContext();

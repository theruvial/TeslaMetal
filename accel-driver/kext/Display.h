// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// The path from WindowServer to the screen: a display pipe for the boot
// framebuffer. Off unless tvkaccelpipe is set, because WindowServer behaves
// differently the moment a pipe exists.
// The class shape follows NullMoth Systems' NVDisplayPipe (nvaccel_stubs.h and
// nvrm-accel.cpp at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <sys/proc.h>
#include "Strokes.h"
#include "re/IOGraphicsAccelerator2.h"
#include "iofam/IOAccelLegacyDisplayPipe.h"
#include "iofam/IOAccelDisplayMachine.h"

// 0 off, 1 the pipe exists and every transaction is left to Apple's base class,
// 2 finished frames are copied to the screen. Written once at module load.
extern int tvkPipeLevel;
extern int tvkPresentMode;
void tvkPresentConnect(IOService *card);
IOReturn tvkPresentOff();
IOReturn tvkPresentStop();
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
extern int tvkDirect; // tvkboot=1: no wait, WindowServer is about to come
// The first four times at each place, so per-frame calls don't flood or stall.
#define TVKSTEP(what) do { static unsigned times; \
    if (__atomic_fetch_add(&times, 1u, __ATOMIC_RELAXED) < 4) tvkStep(what); } while (0)

// True for the first `most` calls of each five seconds. Counting from the start
// let the login screen use up every line before the desktop came (2026-12-29).
struct TVKBurst { uint64_t since; unsigned said; };
bool tvkBurst(TVKBurst *b, unsigned most);

// The start log (Start.cpp). A line from any place in the 20 s after a new WindowServer first calls us, at most
// `most` from each place. It takes no lock and never sleeps.
void tvkStartReady();
void tvkStartSee(); // is this a new WindowServer?
bool tvkStartLine(unsigned long long *site, unsigned most, unsigned *start, unsigned *number, unsigned *ms);
#define STARTLOG(most, fmt, ...) do { static unsigned long long site; unsigned s_, n_, ms_; \
    if (tvkStartLine(&site, most, &s_, &n_, &ms_)) \
        IOLog("TVKAccel start %u #%u +%u ms pid %d: " fmt "\n", s_, n_, ms_, proc_selfpid(), ##__VA_ARGS__); } while (0)

class IOFramebuffer;
class IOMemoryMap;

// tvkscan=1, off by default: the pipe gives the family a resource for the picture on the screen.
extern int tvkScan;
// A WindowServer opened the accelerator. Two restarts within a minute end tvkscan for this boot.
void tvkScanServer(int pid);
// Objects.h: a video memory over the screen's picture, which nothing allocates, clears or gives back.
IOAccelMemory *tvkScanoutMemory(IOGraphicsAccelerator2 *accel, IOAccelResource2 *resource,
                                unsigned long long address, unsigned long long bytes, unsigned row);
bool tvkIsScanout(OSObject *object);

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
    // The rest of the two pipe classes, only for the start log: each is passed on to Apple's class unchanged.
    void destroyFramebufferResource(unsigned int, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void displayModeWillChange() APPLE_KEXT_OVERRIDE;
    void displayModeDidChange() APPLE_KEXT_OVERRIDE;
    void disableVBLInterrupt() APPLE_KEXT_OVERRIDE;
    void disableTransactionInterrupt() APPLE_KEXT_OVERRIDE;
    void getDisplayModePipeScalerSetup(IOAccelDisplayPipeScaler *) APPLE_KEXT_OVERRIDE;
    OSObject *createWorkLoop() APPLE_KEXT_OVERRIDE;
    void copyCapabilities() APPLE_KEXT_OVERRIDE;
    void framebufferTerminated() APPLE_KEXT_OVERRIDE;
    void wsaaEnterDefer(int) APPLE_KEXT_OVERRIDE;
    void wsaaWillExitDefer(int) APPLE_KEXT_OVERRIDE;
    void wsaaDidExitDefer(int) APPLE_KEXT_OVERRIDE;
    void wsaaWillEnterDefer(int) APPLE_KEXT_OVERRIDE;
    void wsaaDidEnterDefer(int) APPLE_KEXT_OVERRIDE;
    void willPowerOff() APPLE_KEXT_OVERRIDE;
    void didPowerOn() APPLE_KEXT_OVERRIDE;
    void getStampIndex() const APPLE_KEXT_OVERRIDE;
    void framebuffer_will_power_off() APPLE_KEXT_OVERRIDE;
    void framebuffer_did_power_on() APPLE_KEXT_OVERRIDE;
    void framebuffer_terminated() APPLE_KEXT_OVERRIDE;
    bool initScanoutResource(unsigned int, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void destroyScanoutResource(unsigned int, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void setStereo(IOAccelStereoMode) APPLE_KEXT_OVERRIDE;
    void needsSecondaryFramebufferResources() APPLE_KEXT_OVERRIDE;
    bool isHardwareMirrorOfPipe(IOAccelLegacyDisplayPipe *) APPLE_KEXT_OVERRIDE;
    void resetFullScreen(IOAccelEvent *, IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
    void resetScanout(IOAccelEvent *, IOAccelResource2 *, IOAccelResource2 *) APPLE_KEXT_OVERRIDE;
private:
    // Belongs to the boot display. We never release or reconfigure it.
    IOFramebuffer *screen;
    unsigned index;
    IOGraphicsAccelerator2 *owner;
    IOReturn copyFrame(IOAccelDisplayPipeTransaction2 *txn);
public:
    void report(const char *when);
private:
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
extern int tvkGive;
extern int tvkLater;
extern TVKDisplayPipe *tvkFirstPipe;
void tvkPointerConnect(bool on); // the screen driver hands the pointer over, or not any more
void tvkPanelPower(bool on); // the light behind the panel, any thread
void tvkPanelForget(); // stop listening to the GPU driver
void tvkPanelBrightness(uint32_t slider); // 0..1024, any thread

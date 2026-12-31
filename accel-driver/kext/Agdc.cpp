// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Tells WindowServer which framebuffer belongs to our card.
// Why (2026-12-28, runs 41 and 43): IOPresentment logged "Unable to get AGDC
// information", "Unable to locate service dependencies" and "Unable to acquire
// map"; 3 ms later CoreDisplay failed to make its display pipe, and every frame
// after that said "Unable to find display pipe". Nothing answered for our card.
// WindowServer asks command 0x980 when it starts and builds one display pipe per
// framebuffer in the answer (NullMoth, nvrm-agdc.cpp:120).
// Adapted from NullMoth Systems' NVDADeviceControl (kexts/NVRMAGDC/nvrm-agdc.cpp
// at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include <sys/kauth.h>
#include <pexpert/pexpert.h>
#include "agdc/AppleGraphicsDeviceControl_re.h"
#include "agdc/nvrm-agdc-k5.h"
#include "agdc/Timing.h"
#include "Display.h"
#include "Refusals.h"

#pragma pack(push, 1)
struct TVKVendorInfo {
    uint32_t version;
    char     vendor[0x20];
    uint32_t vendorID;
    uint32_t vendorClass;
};
struct TVKCapability {
    uint64_t portMask, portFeatureA, portFeatureB, portFeatureC;
    uint32_t countA, countB, countC, countD;
    uint32_t maxFramebuffers;
    IOService *pciDevice;
    IOService *framebuffer[20];
};
#pragma pack(pop)
static_assert(sizeof(TVKVendorInfo) == 0x2c, "vendor reply is 0x2c bytes");
static_assert(sizeof(TVKCapability) == 0xdc, "capability reply is 0xdc bytes");

class TVKDeviceControl : public AppleGraphicsDeviceControl {
    OSDeclareDefaultStructors(TVKDeviceControl)
public:
    // Both outlive this object: nothing here is ever torn down before a restart.
    IOService *card;
    IOService *screen;
    uint32_t timing[NVK5_TIMING_WORDS]; // written before start, read only afterwards
    using AppleGraphicsDeviceControl::vendor_doDeviceAttribute;
    IOReturn vendor_doDeviceAttribute(unsigned int cmd, unsigned long *in, unsigned long inSize,
                                      unsigned long *out, unsigned long *outSize,
                                      IOExternalMethodArguments *args) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(TVKDeviceControl, AppleGraphicsDeviceControl)

IOReturn TVKDeviceControl::vendor_doDeviceAttribute(unsigned int cmd, unsigned long *in, unsigned long inSize,
                                                    unsigned long *out, unsigned long *outSize,
                                                    IOExternalMethodArguments *) {
    static unsigned logged;
    const bool say = __atomic_fetch_add(&logged, 1u, __ATOMIC_RELAXED) < 48;
    tvkStartSee();
    {
        // The first words of a short question, to tell what the refused ones are about.
        uint32_t word[3] = {};
        if (in && inSize <= sizeof word) __builtin_memcpy(word, in, inSize);
        STARTLOG(48, "device control 0x%x, %lu in %lu out, uid %u, input %08x %08x %08x", cmd, inSize,
                 outSize ? *outSize : 0, unsigned(kauth_getuid()), word[0], word[1], word[2]);
    }
    if (cmd == 1) {
        if (!out || !outSize || *outSize != sizeof(TVKVendorInfo)) return kIOReturnBadArgument;
        auto v = reinterpret_cast<TVKVendorInfo *>(out);
        bzero(v, sizeof *v);
        v->version = 0x30000;
        const char name[] = "NVIDIA";
        for (unsigned i = 0; i < sizeof name; ++i) v->vendor[i] = name[i];
        v->vendorID = 0x10de;
        v->vendorClass = 2;
        if (say) IOLog("TVKAccel agdc: vendor asked for\n");
        return kIOReturnSuccess;
    }
    if (cmd == 0x980) {
        if (!out || !outSize || *outSize != sizeof(TVKCapability)) return kIOReturnBadArgument;
        auto c = reinterpret_cast<TVKCapability *>(out);
        bzero(c, sizeof *c);
        c->portMask = 1ull << 1;
        c->countA = c->countB = c->countC = c->countD = 1;
        c->maxFramebuffers = 1;
        // The reply carries kernel addresses. Only root and WindowServer (uid 88)
        // get them, everyone else gets zeros, as in NullMoth's.
        const unsigned uid = unsigned(kauth_getuid());
        if (uid == 0 || uid == 88) {
            c->pciDevice = card;
            c->framebuffer[0] = screen;
        }
        if (say) IOLog("TVKAccel agdc: framebuffers asked for by uid %u\n", uid);
        return kIOReturnSuccess;
    }
    // NullMoth's driver always answers these two as well (NVRM.cpp:1184). Without
    // them IOPresentment said "Unable to acquire capabilities ... 0x80e" (run 46).
    if (cmd == NVK5_CMD_LINKCONFIG || cmd == NVK5_CMD_FBCAPEX) {
        int why = 0;
        const int r = nvk5_answer(cmd, in, inSize, out, outSize ? *outSize : 0, timing, sizeof timing, &why);
        if (say) IOLog("TVKAccel agdc: command 0x%x answered %d (why 0x%x)\n", cmd, r, why);
        STARTLOG(16, "device control 0x%x answered %d", cmd, r);
        if (r == NVK5_R_LINK || r == NVK5_R_CAPS) return kIOReturnSuccess;
        if (r == NVK5_R_BADARG) return kIOReturnBadArgument;
        if (r == NVK5_R_NOTFOUND) return kIOReturnNotFound;
        return kIOReturnUnsupported;
    }
    // Past the 48 lines above: each refused command the first time, then its 10th, 100th and so on.
    static unsigned refused[16], times[16];
    if (const unsigned count = tvkRefused(refused, times, 16, cmd)) {
        uint32_t word[4] = {};
        if (in) __builtin_memcpy(word, in, inSize < sizeof word ? inSize : sizeof word);
        IOLog("TVKAccel agdc: refusal %u of 0x%x, %lu in %lu out, uid %u, input %08x %08x %08x %08x\n",
              count, cmd, inSize, outSize ? *outSize : 0, unsigned(kauth_getuid()), word[0], word[1], word[2], word[3]);
    }
    if (say) IOLog("TVKAccel agdc: command 0x%x (%lu bytes in, %lu out) unsupported\n",
                   cmd, inSize, outSize ? *outSize : 0);
    STARTLOG(16, "device control 0x%x unsupported", cmd);
    return kIOReturnUnsupported;
}

bool tvkStartDeviceControl(IOService *card, IOFramebuffer *screen) {
    if (!card || !screen) {
        IOLog("TVKAccel agdc: no %s, not started\n", card ? "framebuffer" : "card");
        return false;
    }
    const OSMetaClass *parent = OSTypeID(AppleGraphicsDeviceControl);
    const unsigned actual = parent ? parent->getClassSize() : 0;
    if (actual != sizeof(AppleGraphicsDeviceControl)) {
        IOLog("TVKAccel AppleGraphicsDeviceControl runtime=%u header=%u refused\n",
              actual, unsigned(sizeof(AppleGraphicsDeviceControl)));
        return false;
    }
    auto control = OSTypeAlloc(TVKDeviceControl);
    if (!control) return false;
    if (!control->init(nullptr)) { control->release(); return false; }
    control->card = card;
    control->screen = screen;
    IODisplayModeID mode = 0;
    IOIndex depth = 0;
    IOPixelInformation info;
    bzero(&info, sizeof info);
    if (screen->getCurrentDisplayMode(&mode, &depth) != kIOReturnSuccess ||
        screen->getPixelInformation(mode, depth, kIOFBSystemAperture, &info) != kIOReturnSuccess)
        IOLog("TVKAccel agdc: framebuffer would not describe its screen, link questions stay unanswered\n");
    tvkTiming(control->timing, info.activeWidth, info.activeHeight);
    if (!control->attach(card)) { control->release(); return false; }
    TVKSTEP("agdc: calling AppleGraphicsDeviceControl::start");
    if (!control->start(card)) {
        IOLog("TVKAccel agdc: start refused\n");
        control->detach(card);
        control->release();
        return false;
    }
    IOLog("TVKAccel agdc: up for framebuffer %s\n", screen->getName());
    return true; // kept for good; only a restart takes it away
}

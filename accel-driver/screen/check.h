// The decisions TVKScreen makes, kept free of I/O so the PC tests run what the kext runs.
// Why (2026-12-30): a refusal must happen in probe, where the boot framebuffer still gets the screen.
#pragma once
#include <stdint.h>

enum : uint32_t { TVKS_W = 1280, TVKS_H = 800, TVKS_ROW = 8192, TVKS_OFFSET = 0x10000,
                  TVKS_STOLEN = 0xaf000000u, TVKS_VRAM = TVKS_ROW * TVKS_H,
                  TVKS_APERTURE = TVKS_VRAM + 128 }; // the boot framebuffer's own length, recorded on the test Mac
enum { TVKS_MODE = 100, TVKS_BARS = 2 };              // kIOBootNDRVDisplayMode

struct TVKScreenFacts {
    uint32_t card;            // vendor | device << 16
    bool bootDisplay;         // the nub carries AAPL,boot-display
    bool hasDependent;        // the nub carries IOFBDependentID and IOFBDependentIndex
    uint32_t dependentIndex;
    uint64_t base, width, height, rowBytes, depth; // the console
    uint64_t bar[TVKS_BARS], barLength[TVKS_BARS]; // the card's large memory windows
};

// nullptr when the screen may be adopted, else why not.
static inline const char *tvkScreenRefusal(const TVKScreenFacts &f) {
    if (f.card != 0x08a010deu) return "not the 320M";
    if (!f.bootDisplay) return "not the boot display";
    if (!f.hasDependent || f.dependentIndex != 0) return "not head 0 of the card";
    if (f.width != TVKS_W || f.height != TVKS_H) return "mode is not 1280x800";
    if (f.depth != 32) return "not 32 bits";
    if (f.rowBytes != TVKS_ROW) return "unexpected pitch";
    if (f.base == uint64_t(TVKS_STOLEN) + TVKS_OFFSET) return nullptr;
    // Added, not subtracted: a window shorter than the offset made the subtraction wrap and pass (review 2027-01-01).
    for (unsigned i = 0; i < TVKS_BARS; ++i)
        if (f.bar[i] && f.base == f.bar[i] + TVKS_OFFSET && TVKS_OFFSET + TVKS_APERTURE <= f.barLength[i])
            return nullptr;
    return "console is not at a known address";
}

struct TVKTiming {
    uint64_t clock;
    uint32_t hActive, hBlank, hFront, hSync, vActive, vBlank, vFront, vSync;
    bool hPositive, vPositive;
    uint32_t refresh; // 16.16
};

// The first detailed timing of the panel's own EDID. False unless it describes the running mode.
static inline bool tvkPanelTiming(const uint8_t *e, unsigned length, TVKTiming *t) {
    static const uint8_t head[8] = {0, 255, 255, 255, 255, 255, 255, 0};
    if (!e || length < 128) return false;
    for (unsigned i = 0; i < 8; ++i) if (e[i] != head[i]) return false;
    const uint8_t *d = e + 54;
    t->clock = uint64_t(d[0] | d[1] << 8) * 10000;
    t->hActive = d[2] | (d[4] & 0xf0) << 4;
    t->hBlank = d[3] | (d[4] & 0x0f) << 8;
    t->vActive = d[5] | (d[7] & 0xf0) << 4;
    t->vBlank = d[6] | (d[7] & 0x0f) << 8;
    t->hFront = d[8] | (d[11] & 0xc0) << 2;
    t->hSync = d[9] | (d[11] & 0x30) << 4;
    t->vFront = d[10] >> 4 | (d[11] & 0x0c) << 2;
    t->vSync = (d[10] & 0x0f) | (d[11] & 0x03) << 4;
    const bool separate = (d[17] & 0x18) == 0x18;
    t->vPositive = separate && (d[17] & 4);
    t->hPositive = separate && (d[17] & 2);
    if (!t->clock || t->hActive != TVKS_W || t->vActive != TVKS_H) return false;
    t->refresh = uint32_t((t->clock << 16) / (uint64_t(t->hActive + t->hBlank) * (t->vActive + t->vBlank)));
    return true;
}

// What to tell IOGraphics around a power change. States: 0 sleep, 1 doze, 2 wake. -1 means nothing.
// Same order as IONDRVFramebuffer::ndrvSetPowerState.
enum TVKPowerEvent { TVKP_NONE = -1, TVKP_WILL_OFF, TVKP_DID_OFF, TVKP_WILL_ON, TVKP_DID_ON,
                     TVKP_WILL_SLEEP, TVKP_DID_WAKE };
static inline void tvkPowerEvents(unsigned from, unsigned to, TVKPowerEvent out[4]) {
    for (unsigned i = 0; i < 4; ++i) out[i] = TVKP_NONE;
    if (from == to) return;
    unsigned n = 0;
    if (from == 2) out[n++] = TVKP_WILL_OFF;
    if (to == 2) out[n++] = TVKP_WILL_ON;
    if (to == 0) out[n++] = TVKP_WILL_SLEEP;
    if (from == 0) out[n++] = TVKP_DID_WAKE;
    if (from == 2) out[n++] = TVKP_DID_OFF;
    if (to == 2) out[n++] = TVKP_DID_ON;
}

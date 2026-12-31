// The kernel's side of TVKBoot.h: the boot arguments and the count of bad starts in NVRAM.
// Only our own variable is written, and only with tvkboot=1. Only TVKAccel has this file.
// The idea of a guard in NVRAM and of one answer for all kexts: NullMoth's nvrm_off.h. SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "TVKBoot.h"
#define TVK_BAD_NAME "tvk-boot-starts" // to try again after a fallback: sudo nvram -d tvk-boot-starts

static inline int tvkBootNumber(const char *name) {
    int value = 0;
    return PE_parse_boot_argn(name, &value, sizeof value) ? value : 0;
}

static inline IORegistryEntry *tvkOptions() { return IORegistryEntry::fromPath("/options", gIODTPlane); }

// False when nothing readable is there, which counts as no bad start.
static inline bool tvkBadCount(unsigned *bad) {
    *bad = 0;
    IORegistryEntry *nvram = tvkOptions();
    OSObject *value = nvram ? nvram->copyProperty(TVK_BAD_NAME) : nullptr;
    OSData *data = OSDynamicCast(OSData, value);
    if (data) *bad = tvkBadRead(data->getBytesNoCopy(), data->getLength());
    const bool there = data != nullptr;
    if (value) value->release();
    if (nvram) nvram->release();
    return there;
}

// One answer a boot, left in the registry root as "TVKBootWay": TVKGPU reads it there, and a reloaded TVKAccel must not
// take the count it raised itself for one more bad start. The count is read before the answer is looked for: a raised
// count then always comes with an answer.
static inline enum TVKWay tvkBootDecide() {
    const int boot = tvkBootNumber("tvkboot"), script = tvkBootNumber("tvkscript"), off = tvkBootNumber("tvkoff");
    if (tvkBootWay(boot, script, off, 0) != TVKWayDirect) return tvkBootWay(boot, script, off, 0);
    unsigned bad = 0;
    tvkBadCount(&bad);
    IORegistryEntry *root = IORegistryEntry::getRegistryRoot();
    OSObject *said = root ? root->copyProperty("TVKBootWay") : nullptr;
    OSNumber *number = OSDynamicCast(OSNumber, said);
    const enum TVKWay way = number ? (number->unsigned32BitValue() == TVKWayDirect ? TVKWayDirect : TVKWayFellBack)
                                   : tvkBootWay(boot, script, off, bad);
    if (said) said->release();
    else if (root) root->setProperty("TVKBootWay", (unsigned long long)way, 32);
    return way;
}

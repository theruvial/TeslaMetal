// Shared with a fake metaclass registry to exercise every mismatch path.
#pragma once
#include "Size.h"

// Checked apart from the rest: a wrong size here only keeps the screen path off.
static bool pipeParentsMatch() {
    bool ok = true;
    TVK_CHECK_SIZE(IOAccelDisplayPipe);
    TVK_CHECK_SIZE(IOAccelLegacyDisplayPipe);
    TVK_CHECK_SIZE(IOAccelResource2);
    TVK_CHECK_SIZE(IOAccelMemory);
    TVK_CHECK_SIZE(IOAccelSysMemory);
    TVK_CHECK_SIZE(IOAccelVidMemory);
    TVK_CHECK_SIZE(IOAccelMemoryMap);
    return ok;
}

static bool parentsMatch() {
    bool ok = true;
#define CHECK(T) do { \
    const OSMetaClass *mc = OSTypeID(T); \
    unsigned actual = mc ? mc->getClassSize() : 0; \
    if (actual != sizeof(T)) { \
        IOLog("TVKAccel " #T " runtime=%u header=%u refused\n", actual, unsigned(sizeof(T))); \
        ok = false; \
    } \
} while (0)
    CHECK(OSObject);
    CHECK(IORegistryEntry);
    CHECK(IOService);
    CHECK(IOAccelerator);
    CHECK(IOGraphicsAccelerator2);
    CHECK(IOAccelEventMachine2);
    CHECK(IOAccelEventMachineFast2);
    CHECK(IOAccelDisplayMachine);
    CHECK(IOAccelLegacyDisplayMachine);
    CHECK(IOAccelTask);
#undef CHECK
    return ok;
}

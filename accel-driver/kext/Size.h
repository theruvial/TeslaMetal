// Refuses a parent class whose real size differs from our header.
#pragma once
#define TVK_CHECK_SIZE(T) do { \
    const OSMetaClass *mc = OSTypeID(T); \
    unsigned actual = mc ? mc->getClassSize() : 0; \
    if (actual != sizeof(T)) { \
        IOLog("TVKAccel " #T " runtime=%u header=%u refused\n", actual, unsigned(sizeof(T))); \
        ok = false; \
    } \
} while (0)

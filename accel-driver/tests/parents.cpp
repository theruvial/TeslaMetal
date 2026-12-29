// Model the public size query, substituting one bad parent at a time.
struct OSMetaClass {
    unsigned size;
    unsigned getClassSize() const { return size; }
};
#define PARENT(T, n) struct T { enum { index = n }; char bytes[8 + n]; }
PARENT(OSObject, 0);
PARENT(IORegistryEntry, 1);
PARENT(IOService, 2);
PARENT(IOAccelerator, 3);
PARENT(IOGraphicsAccelerator2, 4);
PARENT(IOAccelEventMachine2, 5);
PARENT(IOAccelEventMachineFast2, 6);
PARENT(IOAccelDisplayMachine, 7);
PARENT(IOAccelLegacyDisplayMachine, 8);
PARENT(IOAccelTask, 9);
PARENT(IOAccelDisplayPipe, 10);
PARENT(IOAccelLegacyDisplayPipe, 11);
PARENT(IOAccelResource2, 12);
PARENT(IOAccelMemory, 13);
PARENT(IOAccelSysMemory, 14);
PARENT(IOAccelVidMemory, 15);
PARENT(IOAccelMemoryMap, 16);
static OSMetaClass classes[17];
#define OSTypeID(T) (&classes[T::index])
static unsigned logged, expected, observed;
static void IOLog(const char *, unsigned actual, unsigned header) {
    ++logged;
    observed = actual;
    expected = header;
}
#include "kext/Parents.h"

extern "C" __declspec(dllexport) int checkParents(int bad) {
    logged = 0;
    for (int i = 0; i < 10; ++i) classes[i].size = 8 + i + (i == bad);
    bool match = parentsMatch();
    if (bad < 0) return match && !logged;
    if (logged != 1 || expected != unsigned(8 + bad) || observed != expected + 1) return -1;
    return match;
}

// bad is 10 to 16 for one of the screen-path classes, anything else for none.
extern "C" __declspec(dllexport) int checkPipeParents(int bad) {
    for (int i = 10; i < 17; ++i) classes[i].size = 8 + i + (i == bad);
    return pipeParentsMatch();
}

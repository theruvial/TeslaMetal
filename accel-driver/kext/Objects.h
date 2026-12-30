// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// What the family gets when it asks for a resource or for memory. A nullptr here
// panicked the test Mac on 2026-12-28: a page fault writing to 0xc inside
// IOAccelDisplayPipe::init (tvkaccelpipe=2), most likely from a null object the
// family used unchecked. These are real objects of the right size that still
// hand out no memory. Class shapes follow NullMoth Systems' NVResource,
// NVSysMemory, NVVidMemory and NVMemoryMap (nvaccel_stubs.h and nvrm-accel.cpp
// at 9b26f256, 2026-12-18). SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "iofam/IOAccelResource2.h"
#include "iofam/IOAccelSysMemory.h"
#include "iofam/IOAccelVidMemory.h"
#include "iofam/IOAccelMemoryMap.h"

class TVKResource : public IOAccelResource2 {
    OSDeclareDefaultStructors(TVKResource)
public:
    void rebuildPagingBuffer() override {}
    uint64_t getLevelOffset(unsigned char, unsigned char, int *pitch) override {
        if (pitch) *pitch = rowBytes;
        return 0;
    }
    uint64_t getBackingLevelOffset(unsigned char, unsigned char, int *pitch) override {
        if (pitch) *pitch = rowBytes;
        return 0;
    }
    uint64_t calculateIOSurfaceDeviceCacheVRAMBytes(unsigned long long *bytes,
                                                    unsigned long long *count) override {
        if (bytes) *bytes = 0;
        if (count) *count = 1;
        return 0;
    }
    bool addToAperture() override { return false; }
    void removeFromAperture() override {}
    void *getApertureMemoryDescriptor(unsigned long long *offset) override {
        if (offset) *offset = 0;
        return nullptr;
    }
    // A surface buffer's row length, else 0. The family hands it to whoever locks the surface. While it was 0
    // WindowServer wrote all 800 rows of its screen on top of each other (2026-12-29 17:18).
    int rowBytes;
};
OSDefineMetaClassAndStructors(TVKResource, IOAccelResource2)

class TVKSysMemory : public IOAccelSysMemory {
    OSDeclareDefaultStructors(TVKSysMemory)
};
OSDefineMetaClassAndStructors(TVKSysMemory, IOAccelSysMemory)

class TVKVidMemory : public IOAccelVidMemory {
    OSDeclareDefaultStructors(TVKVidMemory)
public:
    // Ordinary memory standing in for video memory: a 320M has none of its own.
    // WindowServer's pixels are in the IOSurface, which is what gets copied to the
    // screen, so this only has to exist. Real memory, so a stray access is harmless.
    bool allocPhysical() override {
        const unsigned long long bytes = getLength();
        static unsigned said;
        const bool say = __atomic_fetch_add(&said, 1u, __ATOMIC_RELAXED) < 8;
        if (backing || !bytes || bytes > 64ull << 20) return false;
        backing = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
            kIODirectionInOut | kIOMemoryPhysicallyContiguous, unsigned(bytes), 4096);
        if (say) IOLog("TVKAccel video memory, %llu bytes: %s\n", bytes, backing ? "given" : "none free");
        if (!backing) return false;
        if (backing->prepare() != kIOReturnSuccess) {
            backing->release();
            backing = nullptr;
            return false;
        }
        address() = backing->getPhysicalAddress();
        return true;
    }
    void deallocPhysical() override {
        if (!backing) return;
        address() = 0;
        backing->complete();
        backing->release();
        backing = nullptr;
    }
    uint64_t getPhysicalSegment(unsigned long long at, unsigned long long *length) override {
        const unsigned long long bytes = getLength();
        const bool ok = backing && at < bytes;
        if (length) *length = ok ? bytes - at : 0;
        return ok ? address() + at : 0;
    }
    void free() override {
        deallocPhysical();
        IOAccelVidMemory::free();
    }
private:
    IOBufferMemoryDescriptor *backing;
    // Where the family keeps a video memory's address (NullMoth's kNvVidMemPhysOff).
    uint64_t &address() { return *reinterpret_cast<uint64_t *>(reinterpret_cast<uint8_t *>(this) + 0xc8); }
};
OSDefineMetaClassAndStructors(TVKVidMemory, IOAccelVidMemory)

class TVKMemoryMap : public IOAccelMemoryMap {
    OSDeclareDefaultStructors(TVKMemoryMap)
public:
    // Nothing to map, see paperAddresses.
    bool commitIntoGPUPageTable() override { return tvkLive(); }
    void releaseFromGPUPageTable() override {}
    bool updateGPUPageTable() override { return tvkLive(); }
};
OSDefineMetaClassAndStructors(TVKMemoryMap, IOAccelMemoryMap)

void tvkSetRow(IOAccelResource2 *resource, unsigned bytes) {
    if (auto ours = OSDynamicCast(TVKResource, resource)) ours->rowBytes = int(bytes);
}

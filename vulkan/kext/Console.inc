// tvkboot=1 only (2026-12-30): the firmware's console as the proof that safe() otherwise waits for a changing picture
// to give. At the first start of WindowServer the picture may stand still. Included once by TVKGPU.cpp, reads only.
// Every other refusal in safe() stays, the display registers are checked there each time.

// Through a window of the card: is what it shows really the stolen memory the display is pointed at?
static bool windowShowsFront(uint64_t base, uint32_t storage, TVKLook *look) {
    auto front = physical(TVK_CONSOLE_OFFSET, TVK_CONSOLE_BYTES, false);
    auto range = IODeviceMemory::withRange(base, TVK_CONSOLE_BYTES);
    auto window = mapping(range, false, TVK_CONSOLE_BYTES);
    if (range) range->release();
    if (front && window && tvkStorageFits(storage)) { // otherwise no pixel is looked at, which proves nothing
        unsigned first = 0;
        for (unsigned i = 0; i < TVK_LOOKS; ++i) {
            const unsigned x = tvkLookX(i), y = tvkLookY(i);
            volatile uint32_t *memory = words(front) + tvkBlockAt(x, y, storage) / 4;
            const uint32_t before = *memory, shown = words(window)[y * 2048 + x];
            tvkLookAt(look, &first, before, shown, *memory);
        }
    }
    if (window) window->release();
    if (front) front->release();
    return tvkLookFits(look);
}

static bool consoleProof(IOPCIDevice *pci, uint32_t storage) {
    PE_Video v = {};
    auto platform = IOService::getPlatform();
    if (!platform || platform->getConsoleInfo(&v) != kIOReturnSuccess) {
        IOLog("TVKGPU: console proof: no, there is no console\n");
        return false;
    }
    // The two low bits of the address are flags.
    TVKConsole c = {uint64_t(v.v_baseAddr) & ~3ull, v.v_width, v.v_height, v.v_rowBytes, v.v_depth, {}, {}};
    const int registers[] = {kIOPCIConfigBaseAddress1, kIOPCIConfigBaseAddress3};
    for (unsigned i = 0; i < 2; ++i)
        if (auto m = pci->getDeviceMemoryWithRegister(registers[i])) {
            c.bar[i] = m->getPhysicalAddress();
            c.barLength[i] = m->getLength();
        }
    const char *why;
    const int at = tvkConsoleAt(&c, &why);
    TVKLook look = {};
    bool good = at != TVK_AT_NOWHERE;
    if (at > TVK_AT_STOLEN && !windowShowsFront(c.base, storage, &look)) {
        good = false;
        why = "the window shows something else than stolen memory";
    }
    IOLog("TVKGPU: console proof: %s, base 0x%llx %llux%llu pitch %llu depth %llu, bars 0x%llx 0x%llx, "
          "place %d, pixels %u steady %u same %s, storage 0x%x\n", good ? "yes" : why, c.base, c.width, c.height, c.row,
          c.depth, c.bar[0], c.bar[1], at, look.steady, look.same, look.colours > 1 ? "colours" : "one colour", storage);
    return good;
}

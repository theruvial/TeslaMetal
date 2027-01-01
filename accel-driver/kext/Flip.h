// The display engine shows a finished picture by itself: first tries (2026-12-30). GPL-3.0-only.
// Facts from nouveau (MIT): nouveau_reg.h NV50_PDISPLAY_* names the core channel's command registers PIO_CTRL (0x610300: PENDING,
// MTHD, ENABLED) and PIO_DATA (0x610304); cl507d/head507d.c the methods (0x860 surface offset in 256 bytes, 0x80 UPDATE);
// nvkm/engine/disp/nv50.c the supervisor's acknowledge (0x610024, 0x610030). the test Mac's firmware left the core channel on without DMA.
// Only the picture's address is ever changed: no mode, clock, output or backlight.
#pragma once
#include "Feed.h"
struct TVKFlip {
    enum : uint32_t { Control = 0x610300, Data = 0x610304, Pending = 1u << 31, Enabled = 1, Unknown16 = 0x10000 /* set in what the firmware left there: 0x10080 */, Offset = 0x860, Update = 0x80,
        Boot = 0x10000, Size = 0x640000, Spare = 0x1000000 /* 16 MiB: below our arena, checked unused by step 21 */ };
    volatile uint8_t *bar{};
    IOMemoryMap *map{}, *page{}; // page: the engine's list, used after a system sleep
    volatile uint32_t *words{};
    uint32_t rd(uint32_t a) const { return *reinterpret_cast<volatile uint32_t *>(bar + a); }
    void wr(uint32_t a, uint32_t v) const { *reinterpret_cast<volatile uint32_t *>(bar + a) = v; OSSynchronizeIO(); }

    bool open(IOPCIDevice *pci) {
        if (bar) return true;
        if (!pci) return false;
        map = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
        if (!map || map->getLength() < 0x648000) { OSSafeReleaseNULL(map); return false; }
        bar = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
        // Another chip keeps nothing: a kept bar made the next call answer yes (review 2027-01-01).
        if (((rd(0) >> 20) & 511) != 0xaf) { bar = nullptr; OSSafeReleaseNULL(map); return false; }
        page = stolen(TVKFeed::Place, 2 * TVKFeed::Bytes, true); // the list and TVKGPU's word after it
        if (page) words = reinterpret_cast<volatile uint32_t *>(page->getVirtualAddress());
        return true;
    }
    // For Feed.h, after a system sleep.
    uint32_t state() const { return words ? words[TVKFeed::State] : 0; }
    bool busy() { return TVKFeed::busy(*this); }
    void list(uint32_t at, uint32_t v) { words[at] = v; }
    void flush(uint32_t at) { OSSynchronizeIO(); (void)words[at]; }
    void wait() const { IODelay(25); }
    void refused(uint32_t what, uint32_t data) const { IOLog("TVKFlip: the screen refused %x with %x\n", what, data); }
    // While waiting for the screen: a list needs its steps acknowledged, the port gets that in send().
    void attend() { if (TVKFeed::on(*this)) TVKFeed::attend(*this); }
    // The port as the firmware left it. A list does not use it.
    void park(uint32_t old) { if (!TVKFeed::on(*this)) wr(Control, old & ~Pending); }
    static IOMemoryMap *stolen(uint32_t at, uint32_t bytes, bool write, IOOptionBits cache = kIOMapInhibitCache) {
        auto d = IOMemoryDescriptor::withAddressRange(0xaf000000ull + at, bytes, write ? kIODirectionInOut : kIODirectionOut, nullptr);
        auto m = d ? d->map(cache | (write ? 0 : kIOMapReadOnly)) : nullptr;
        if (d) d->release();
        return m;
    }
    void state(const char *when) const {
        IOLog("TVKFlip %s: inst %x intr %x %x en %x %x sup %x core %x %x %x %x pio %x %x\n", when, rd(0x610010), rd(0x610020),
            rd(0x610024), rd(0x610028), rd(0x61002c), rd(0x610030), rd(0x610200), rd(0x610204), rd(0x610208), rd(0x61020c),
            rd(Control), rd(Data));
        IOLog("TVKFlip %s: offset %x/%x size %x storage %x format %x iso %x cursor %x put %x get %x trap %x beam %x\n", when, rd(0x610a84),
            rd(0x610a88), rd(0x610b1c), rd(0x610b24), rd(0x610acc), rd(0x610a3c), rd(0x610270), rd(0x640000), rd(0x640004),
            rd(0x610080), rd(0x616340));
    }
    // The object that says which memory the display may read.
    void memory() const {
        auto m = stolen(0, 0x10000, false);
        if (!m) return;
        auto w = reinterpret_cast<const volatile uint32_t *>(m->getVirtualAddress());
        for (unsigned i = 0; i < 0x4000; i += 2)
            if (w[i] == 0x636f7265) {
                const uint32_t o = ((w[i + 1] >> 10) & 0x3ffff) / 4;
                if (o && o < 0x3ffa) IOLog("TVKFlip iso entry %x: %x %x %x %x %x %x\n", w[i + 1], w[o], w[o + 1], w[o + 2], w[o + 3], w[o + 4], w[o + 5]);
            }
        m->release();
    }
    // Is a part of the memory below our arena free? Read twice, two seconds apart.
    static void spare() {
        for (uint32_t at = 0x650000; at < 0x4000000; at = at < 0x1000000 ? 0x1000000 : at + 0x1000000) {
            const uint32_t bytes = (at < 0x1000000 ? 0x1000000 : at + 0x1000000) - at;
            auto m = stolen(at, bytes, false);
            if (!m) { IOLog("TVKFlip spare %x: no map\n", at); continue; }
            auto p = reinterpret_cast<const volatile uint64_t *>(m->getVirtualAddress());
            uint64_t hash[2], used = 0;
            for (auto &h : hash) {
                h = 14695981039346656037ull; used = 0;
                for (uint32_t i = 0; i < bytes / 8; i += 32) { const uint64_t v = p[i]; h = (h ^ v) * 1099511628211ull; used += v != 0; }
                if (&h == hash) IOSleep(2000);
            }
            IOLog("TVKFlip spare %x: %s, %llu of %u samples not zero\n", at, hash[0] == hash[1] ? "still" : "CHANGES", used, bytes / 256);
            m->release();
        }
    }
    bool send(uint32_t method, uint32_t value) {
        if (TVKFeed::on(*this)) return TVKFeed::send(*this, method, value);
        wr(Data, value);
        wr(Control, Pending | Unknown16 | method | Enabled);
        for (unsigned i = 0; i < 4000; ++i) { // 100 ms, about six refreshes
            if (!(rd(Control) & Pending)) return true;
            const uint32_t super = rd(0x610024) & 0x70;
            if (super) { // the engine waits for its supervisor; no clock or output changes here, so only let it go on
                IOLog("TVKFlip supervisor %x at method %x\n", super, method);
                wr(0x610024, super);
                wr(0x610030, 0x80000000);
            }
            IODelay(25);
        }
        return false;
    }
    // One switch while the panel is between two pictures.
    bool quick(uint32_t at) {
        const uint32_t old = rd(Control);
        const bool ok = send(Offset, at >> 8) && send(Update, 0);
        for (unsigned i = 0; ok && i < 1000 && rd(0x610a88) != at >> 8; ++i) { attend(); IODelay(20); }
        park(old);
        return ok && rd(0x610a88) == at >> 8;
    }
    bool show(uint32_t at) {
        const uint32_t old = rd(Control);
        uint64_t start, end, ns;
        clock_get_uptime(&start);
        const uint32_t line = rd(0x616340) & 0xffff;
        const bool sent = send(Offset, at >> 8) && send(Update, 0);
        unsigned i = 0;
        while (i < 4000 && rd(0x610a88) != at >> 8) { attend(); IODelay(25); ++i; }
        clock_get_uptime(&end);
        absolutetime_to_nanoseconds(end - start, &ns);
        const bool ok = sent && rd(0x610a88) == at >> 8;
        IOLog("TVKFlip show %x: sent %d shown %d after %llu us, beam %u to %u\n", at, sent, ok, ns / 1000, line, rd(0x616340) & 0xffff);
        park(old);
        return ok;
    }
    IOReturn step(unsigned n, IOPCIDevice *pci) {
        if (!open(pci)) return kIOReturnNoDevice;
        state("before");
        bool ok = true;
        if (n == 20) memory();
        if (n == 21) spare();
        if (n >= 22 && (rd(0x610a88) != Boot >> 8 || (rd(0x610200) & 0x10))) return kIOReturnNotReady;
        if (n == 22) ok = show(Boot);
        if (n >= 23) { // 23: the same picture. 24: its colours turned round, so that a person can see the switch
            auto from = stolen(Boot, Size, false), to = stolen(Spare, Size, true);
            ok = from && to;
            if (ok) {
                auto a = reinterpret_cast<const volatile uint64_t *>(from->getVirtualAddress());
                auto b = reinterpret_cast<volatile uint64_t *>(to->getVirtualAddress());
                uint32_t differ = 0;
                const uint64_t turn = n == 24 ? 0x00ffffff00ffffffull : 0;
                for (uint32_t i = 0; i < Size / 8; ++i) b[i] = a[i] ^ turn;
                OSSynchronizeIO();
                for (uint32_t i = 0; i < Size / 8; ++i) differ += b[i] != (a[i] ^ turn);
                IOLog("TVKFlip copy: %u words differ\n", differ);
                ok = show(Spare);
                state("switched");
                IOSleep(3000);
                const bool back = show(Boot);
                IOLog("TVKFlip there %d and back %d\n", ok, back);
                ok = ok && back;
            }
            OSSafeReleaseNULL(from); OSSafeReleaseNULL(to);
        }
        state("after");
        return ok ? kIOReturnSuccess : kIOReturnTimeout;
    }
};

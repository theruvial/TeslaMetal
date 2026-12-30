// Runs the kext's own code against the stand-ins. Returns 0, or the line that failed.
#define TVK_HOST 1
#include "TVKScreen.cpp"
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

// The detailed timing of the panel on the test Mac (LP133WX2), from its EDID in the registry.
static const uint8_t dtd[18] = {0x52, 0x1c, 0x00, 0x8f, 0x50, 0x20, 0x2e, 0x30, 0x30, 0x20, 0x36, 0x00,
                                0x1e, 0xb3, 0x10, 0x00, 0x00, 0x18};
static uint8_t panel[128] = {0, 255, 255, 255, 255, 255, 255, 0};
static uint32_t registers[0x1000000 / 4];
static int blanks;
static void blank(OSObject *, void *) { ++blanks; }

static struct { int images, x, y; unsigned w, h; uint32_t second; bool visible; } sunk;
static void sinkImage(const uint32_t *p, unsigned w, unsigned h) { ++sunk.images; sunk.w = w; sunk.h = h; sunk.second = p ? p[1] : 0; }
static void sinkMove(int x, int y, bool visible) { sunk.x = x; sunk.y = y; sunk.visible = visible; }

static IOPCIDevice card; static IOService nub; static OSNumber dependent, head; static OSData edidData;
static OSObject marker; static IODeviceMemory bar0, bar1, bar3;

static void machine() {
    bar0.words = registers; bar0.len = 0x1000000; bar0.phys = 0xd2000000;
    bar1.phys = 0xf80000000ull; bar1.len = 0x10000000; bar3.phys = 0xf90000000ull; bar3.len = 0x2000000;
    card.bars[0] = &bar0; card.bars[1] = &bar1; card.bars[2] = &bar3;
    card.config[0] = 0x10de; card.config[1] = 0x08a0; card.config[2] = 2;
    nub.parent = &card;
    dependent.v = 0x1d8; head.v = 0;
    for (unsigned i = 0; i < 18; ++i) panel[54 + i] = dtd[i];
    edidData.p = panel; edidData.n = 128;
    nub.setProperty("AAPL,boot-display", &marker);
    nub.setProperty("IOFBDependentID", &dependent);
    nub.setProperty("IOFBDependentIndex", &head);
    nub.setProperty("EDID", &edidData);
    console = {0xf80010000ull, 1280, 800, 8192, 32};
    // The firmware's display state: the only shapes display.h accepts, one instance object named "core".
    auto set = [](uint32_t a, uint32_t v) { registers[a / 4] = v; registers[(a - 4) / 4] = v; };
    registers[0] = 0x0af000a2;
    registers[0x100e10 / 4] = 0xaf000000u >> 12; registers[0x100e14 / 4] = 0x10000000u >> 12;
    registers[0x610010 / 4] = 9;
    set(0x610a3c, 0x636f7265); set(0x610acc, 0xcf00); set(0x610b1c, 0x03200500); set(0x610b24, 0x8003); set(0x610a88, 0x100);
    instanceWords[0] = 0x636f7265; instanceWords[1] = 0x100 << 10;
    instanceWords[0x100 / 4] = 0x0010002; instanceWords[0x100 / 4 + 1] = 0x0fffffff;
}

extern "C" __declspec(dllexport) int check() {
    static_assert(sizeof(unsigned long) == 4, "host");
    TVKScreenFacts f = {0x08a010de, true, true, 0, 0xf80010000ull, 1280, 800, 8192, 32,
                        {0xf80000000ull, 0}, {0x10000000, 0}};
    CHECK(!tvkScreenRefusal(f));
    auto g = f; g.base = 0xaf010000u; CHECK(!tvkScreenRefusal(g));
    g = f; g.base += 0x1000; CHECK(tvkScreenRefusal(g));
    g = f; g.card = 0x08a310de; CHECK(tvkScreenRefusal(g));
    g = f; g.bootDisplay = false; CHECK(tvkScreenRefusal(g));
    g = f; g.dependentIndex = 1; CHECK(tvkScreenRefusal(g)); // Display-B
    g = f; g.rowBytes = 5120; CHECK(tvkScreenRefusal(g));
    g = f; g.width = 1920; CHECK(tvkScreenRefusal(g));
    g = f; g.depth = 16; CHECK(tvkScreenRefusal(g));
    g = f; g.barLength[0] = 0x100000; CHECK(tvkScreenRefusal(g));

    machine();
    TVKTiming t;
    CHECK(tvkPanelTiming(panel, 128, &t));
    CHECK(t.clock == 72500000 && t.hBlank == 143 && t.vBlank == 46 && t.hFront == 48 && t.hSync == 32);
    CHECK(t.vFront == 3 && t.vSync == 6 && !t.hPositive && !t.vPositive);
    CHECK(t.refresh >> 16 == 60 && (t.refresh & 0xffff) > 14000 && (t.refresh & 0xffff) < 15000);
    CHECK(!tvkPanelTiming(panel, 100, &t));

    TVKPowerEvent e[4];
    tvkPowerEvents(2, 0, e); CHECK(e[0] == TVKP_WILL_OFF && e[1] == TVKP_WILL_SLEEP && e[2] == TVKP_DID_OFF);
    tvkPowerEvents(0, 2, e); CHECK(e[0] == TVKP_WILL_ON && e[1] == TVKP_DID_WAKE && e[2] == TVKP_DID_ON);
    tvkPowerEvents(1, 1, e); CHECK(e[0] == TVKP_NONE);

    SInt32 score = 0;
    static NVDA s;
    CHECK(!s.probe(&nub, &score));               // off without the argument
    argScreen = 1; argOff = 1; CHECK(!s.probe(&nub, &score)); // tvkoff wins
    argOff = 0; card.config[1] = 0x1234; CHECK(!s.probe(&nub, &score)); card.config[1] = 0x08a0;
    card.config[2] = 0; CHECK(!s.probe(&nub, &score)); card.config[2] = 2;
    registers[0x610b1c / 4] = 1; CHECK(!s.probe(&nub, &score)); registers[0x610b1c / 4] = 0x03200500; // a queued flip
    CHECK(!s.getApertureRange(kIOFBSystemAperture) || !s.getApertureRange(kIOFBSystemAperture)->phys);
    CHECK(s.probe(&nub, &score) == &s);
    CHECK(used == 0 && bar0.asked == (kIOMapInhibitCache | kIOMapReadOnly));
    IOFramebuffer::startFails = true; CHECK(!s.start(&nub)); IOFramebuffer::startFails = false;
    CHECK(s.start(&nub));
    CHECK(s.getProperty("IOFBDependentID") == &dependent && s.getProperty("IOFBDependentIndex") == &head);

    IODeviceMemory *m = s.getApertureRange(kIOFBSystemAperture);
    CHECK(m->phys == 0xf80010000ull && m->len == 6553728);
    m = s.getVRAMRange(); CHECK(m->phys == 0xf80010000ull && m->len == 6553600);
    IOPixelInformation p;
    CHECK(s.getPixelInformation(100, 0, 0, &p) == 0 && p.bytesPerRow == 8192 && p.activeHeight == 800);
    CHECK(s.getPixelInformation(1, 0, 0, &p) != 0);
    IODisplayModeInformation info;
    CHECK(s.getInformationForDisplayMode(100, &info) == 0 && info.refreshRate >> 16 == 60 && info.flags == 0xb);
    IOTimingInformation ti;
    CHECK(s.getTimingInfoForDisplayMode(100, &ti) == 0 && ti.flags && ti.detailedInfo.v2.pixelClock == 72500000);
    CHECK(s.setDisplayMode(100, 0) == 0 && s.setDisplayMode(101, 0) != 0 && s.setDisplayMode(100, 1) != 0);
    uintptr_t v = 0;
    CHECK(s.getAttributeForConnection(0, kConnectionFlags, &v) == 0 && v == kIOConnectionBuiltIn);
    CHECK(s.getAttributeForConnection(1, kConnectionFlags, &v) != 0);
    CHECK(s.setGammaTable(3, 256, 8, nullptr) == 0);
    const IOSelect scales[] = { kIOFBRedGammaScaleAttribute, kIOFBGreenGammaScaleAttribute, kIOFBBlueGammaScaleAttribute };
    for (IOSelect a : scales)
        CHECK(s.getAttribute(a, &v) == 0 && v == 0x10000); // without an answer macOS made an empty colour table
    CHECK(s.setAttribute(kIOFBRedGammaScaleAttribute, 0x8000) == 0 && s.getAttribute(kIOFBRedGammaScaleAttribute, &v) == 0 && v == 0x8000);
    CHECK(s.getAttribute(kIOFBGreenGammaScaleAttribute, &v) == 0 && v == 0x10000);
    CHECK(s.getAttributeForConnection(0, kConnectionColorDepthsSupported, &v) == 0 && v == 2);

    CHECK(s.enableController() == 0 && s.enableController() == 0 && s.registered == 1 && s.state == 1);
    for (unsigned i = 0; i < 3; ++i) CHECK(s.states[i].v[1] & kIOPMPreventSystemSleep); // as the boot framebuffer
    CHECK(s.setAttribute(kIOPowerStateAttribute, 1) == 0 && s.eventCount == 2 && s.events[0] == kIOFBNotifyWillPowerOff);
    CHECK(s.superAttributes == 0 && s.setAttribute(5, 0) != 0 && s.superAttributes == 1);

    // The pointer: macOS is always told yes, but images are refused until the accelerator takes them.
    static uint32_t arrow[6] = {2, 2, 0xff000000, 0xffffffff, 0x80000000, 0}, none[2] = {};
    static const OSSymbol other("other"), pointerName("TVKPointerSink");
    CHECK(s.getAttribute(kIOHardwareCursorAttribute, &v) == 0 && v == 1);
    CHECK(s.setCursorImage(arrow) != 0 && s.setCursorState(5, 6, true) != 0 && !sunk.images);
    TVKPointerSink to = { sinkImage, sinkMove };
    CHECK(s.callPlatformFunction(&other, false, &to, nullptr, nullptr, nullptr) != 0 && s.setCursorImage(arrow) != 0);
    CHECK(s.callPlatformFunction(&pointerName, false, &to, nullptr, nullptr, nullptr) == 0);
    CHECK(s.setCursorImage(arrow) == 0 && sunk.images == 1 && sunk.w == 2 && sunk.h == 2 && sunk.second == 0xffffffff);
    CHECK(s.setCursorState(5, 6, true) == 0 && sunk.x == 5 && sunk.y == 6 && sunk.visible);
    CHECK(s.setCursorImage(none) != 0 && sunk.images == 2 && !sunk.w); // can't be converted: the old one goes away
    CHECK(s.callPlatformFunction(&pointerName, false, nullptr, nullptr, nullptr, nullptr) == 0);
    CHECK(s.setCursorImage(arrow) != 0 && sunk.images == 2);

    void *ref = nullptr;
    CHECK(s.registerForInterruptType(5, blank, nullptr, nullptr, &ref) != 0);
    CHECK(s.registerForInterruptType(kIOFBVBLInterruptType, blank, nullptr, nullptr, &ref) == 0 && ref);
    Call *c = &calls[callCount - 1];
    CHECK(c->entered == 1);
    c->fn(c->arg, nullptr); CHECK(blanks == 1 && c->entered == 2);
    CHECK(s.setInterruptState(ref, 0) == 0); c->fn(c->arg, nullptr); CHECK(blanks == 1);
    CHECK(s.unregisterInterrupt(ref) == 0); c->fn(c->arg, nullptr); CHECK(c->entered == 3);

    static TVKScreenAsk a;
    a.provider_ = &s;
    const int before = callCount;
    CHECK(!a.start(&s) && callCount == before); // off without tvkscreenask
    argAsk = 120; CHECK(a.start(&s));
    calls[callCount - 1].fn(&a, nullptr);
    return 0;
}

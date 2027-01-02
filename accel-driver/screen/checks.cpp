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
static int lit = 1;
static void setLight(bool on) { lit = on; }
static uint32_t applied = 9999;
static void setSlider(uint32_t v) { applied = v; }
static struct { int tables, none, unlocked; uint32_t blue; } coloured;
// The table must be handed over under the driver's one lock, so that it cannot change half way.
static void setColour(const uint16_t *t) { coloured.unlocked += !IOLockAlloc()->held; if (t) { ++coloured.tables; coloured.blue = t[255 * 4 + 2]; } else ++coloured.none; }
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
    g = f; g.barLength[0] = TVKS_OFFSET / 2; CHECK(tvkScreenRefusal(g)); // shorter than the console's offset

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
    argColour = 1;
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
    // Only with tvkbright=1 does it say "LCD panel", which gives macOS's built-in kind of display and its brightness keys.
    UInt32 sense[4] = { 9, 9, 9, 9 };
    CHECK(s.getAppleSense(0, sense, sense + 1, sense + 2, sense + 3) != 0 && sense[3] == 9);
    argBright = 1;
    CHECK(s.getAppleSense(1, sense, sense + 1, sense + 2, sense + 3) != 0);
    CHECK(s.getAppleSense(0, sense, sense + 1, sense + 2, sense + 3) == 0 && !sense[0] && sense[3] == kPanelTFTConnect);
    argBright = 0;
    CHECK(s.setGammaTable(3, 256, 8, nullptr) == 0);
    // Colour tables: kept until the accelerator comes, handed on after, and a black one changes nothing.
    static const OSSymbol colourName("TVKColourSink");
    static uint16_t warm[768], black[768];
    for (unsigned c = 0; c < 3; ++c) for (unsigned i = 0; i < 256; ++i) warm[c * 256 + i] = uint16_t((i * 257) >> (c == 2 ? 6 : 5));
    CHECK(s.setGammaTable(3, 256, 11, warm) == 0 && !coloured.tables);
    CHECK(s.callPlatformFunction(&colourName, false, reinterpret_cast<void *>(&setColour), nullptr, nullptr, nullptr) == 0);
    CHECK(coloured.tables == 1 && coloured.blue == 1023u << 3);
    CHECK(!coloured.unlocked);
    CHECK(s.setGammaTable(3, 256, 11, black, false) == 0 && coloured.tables == 1 && !coloured.none);
    for (unsigned c = 0; c < 3; ++c) for (unsigned i = 0; i < 256; ++i) warm[c * 256 + i] = uint16_t((i * 257) >> 5);
    CHECK(s.setGammaTable(3, 256, 11, warm) == 0 && coloured.tables == 1 && coloured.none == 1);
    CHECK(s.callPlatformFunction(&colourName, false, nullptr, nullptr, nullptr, nullptr) == 0);
    CHECK(s.setGammaTable(3, 256, 11, warm) == 0 && coloured.none == 1);
    // The login program's way in (colour/follow.c): refused without tvkcolour=1, then the same path as macOS's own table.
    static uint16_t full[768];
    for (unsigned c = 0; c < 3; ++c) for (unsigned i = 0; i < 256; ++i) full[c * 256 + i] = uint16_t((i * 16383 + 127) / 255 / (c == 2 ? 2 : 1));
    static OSData values; values.p = reinterpret_cast<const uint8_t *>(full); values.n = sizeof full;
    static OSDictionary asked; asked.values = &values;
    CHECK(s.callPlatformFunction(&colourName, false, reinterpret_cast<void *>(&setColour), nullptr, nullptr, nullptr) == 0);
    const int sent = coloured.tables;
    CHECK(s.setProperties(&asked) == kIOReturnSuccess && coloured.tables == sent + 1 && coloured.blue == 1023u << 3);
    values.n = 100; CHECK(s.setProperties(&asked) != kIOReturnSuccess && coloured.tables == sent + 1);
    values.n = sizeof full;
    static NVDA without; // tvkcolour was not read as 1
    CHECK(without.setProperties(&asked) != kIOReturnSuccess);
    CHECK(s.callPlatformFunction(&colourName, false, nullptr, nullptr, nullptr, nullptr) == 0);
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

    // The panel's light follows macOS's power state once the accelerator is there, also when it comes late.
    static const OSSymbol lightName("TVKPanelPower");
    CHECK(s.callPlatformFunction(&lightName, false, reinterpret_cast<void *>(&setLight), nullptr, nullptr, nullptr) == 0 && !lit);
    CHECK(s.setAttribute(kIOPowerStateAttribute, 2) == 0 && lit);
    CHECK(s.setAttribute(kIOPowerStateAttribute, 1) == 0 && !lit && s.setAttribute(kIOPowerStateAttribute, 0) == 0 && !lit);
    CHECK(s.setAttribute(kIOPowerStateAttribute, 2) == 0 && lit);
    CHECK(s.callPlatformFunction(&lightName, false, nullptr, nullptr, nullptr, nullptr) == 0);
    CHECK(s.setAttribute(kIOPowerStateAttribute, 1) == 0 && lit); // no accelerator: nothing is called

    // Brightness: nothing without tvkbright=1; with it macOS's value reaches the accelerator, also when that comes late.
    static const OSSymbol levelName("TVKPanelLevel"), brightKey("brightness"), otherKey("commit"),
        linearKey("linear-brightness");
    CHECK(s.callPlatformFunction(&levelName, false, reinterpret_cast<void *>(&setSlider), nullptr, nullptr, nullptr) != 0);
    registers[0x61c080 / 4] = 0xb98; registers[0x61c084 / 4] = 0xb98 / 4;
    static NVDA lit2; argBright = 1;
    CHECK(lit2.probe(&nub, &score) && lit2.start(&nub));
    TVKBrightness *b = lit2.brightness;
    CHECK(b);
    static IODisplay display;
    CHECK(b->setDisplay(&display) && b->doUpdate() && display.kept.has && display.kept.max == 255);
    CHECK(display.kept.value == 127); // a quarter of the duty is half the slider
    CHECK(lit2.callPlatformFunction(&levelName, false, reinterpret_cast<void *>(&setSlider), nullptr, nullptr, nullptr) == 0);
    CHECK(applied == 9999); // the accelerator coming does not change what nobody chose
    CHECK(!b->doIntegerSet(nullptr, &otherKey, 3) && b->doIntegerSet(nullptr, &brightKey, 200) && applied == 200);
    applied = 0; b->write(setSlider); CHECK(applied == 200);
    CHECK(b->doIntegerSet(nullptr, &brightKey, 5000) && applied == 255);
    // The linear entry is the light itself: a quarter of it is half the slider, and the two entries stay together.
    CHECK(display.kept.linearMax == 1024);
    CHECK(b->doIntegerSet(nullptr, &linearKey, 260) && applied == 128 && display.kept.value == 128);
    CHECK(b->doIntegerSet(nullptr, &linearKey, 1024) && applied == 255 && b->doIntegerSet(nullptr, &linearKey, 0) && !applied);
    CHECK(b->doIntegerSet(nullptr, &brightKey, 128) && display.kept.linear == 258);
    CHECK(b->doIntegerSet(nullptr, &brightKey, 0) && !applied && display.kept.linear == 258); // switched off: not forgotten
    // What macOS reads back after a sleep is the person's brightness, never the 1 and 0 of switching off.
    CHECK(b->doUpdate() && display.kept.value == 128 && display.kept.linear == 258 && !applied);
    CHECK(b->doIntegerSet(nullptr, &brightKey, 1) && applied == 1 && display.kept.linear == 258);
    CHECK(b->doUpdate() && display.kept.value == 128);
    CHECK(b->doIntegerSet(nullptr, &linearKey, 0) && !applied && display.kept.value == 128 && b->doUpdate() && display.kept.value == 128);
    lit2.stop(&nub); CHECK(!lit2.brightness);
    argBright = 0;

    void *ref = nullptr;
    CHECK(s.registerForInterruptType(5, blank, nullptr, nullptr, &ref) != 0);
    CHECK(s.registerForInterruptType(kIOFBVBLInterruptType, blank, nullptr, nullptr, &ref) == 0 && ref);
    Call *c = &calls[callCount - 1];
    CHECK(c->entered == 1);
    fire(c); CHECK(blanks == 1 && c->entered == 2);
    CHECK(s.setInterruptState(ref, 0) == 0); fire(c); CHECK(blanks == 1);
    c->waiting = false; // on its way already, too late to cancel
    CHECK(s.unregisterInterrupt(ref) == 0); c->fn(c->arg, nullptr); CHECK(c->entered == 3);

    // stop() waits for a vblank that has left the queue but not begun, also when it arms itself again on the way.
    {
        static TVKFlight f; static thread_call_t t; static int ran; static bool again;
        t = thread_call_allocate([](thread_call_param_t, thread_call_param_t) {
            TVKFlight::Run run(f); ++ran; if (again) { again = false; f.arm(t, 1); } }, nullptr);
        CHECK(f.finish(t) && f.finish(nullptr) && !slept);      // never armed: nothing to wait for
        f.arm(t, 1); CHECK(f.finish(t) && !ran && !slept);      // still waiting: taken out, never runs
        f.arm(t, 1); f.arm(t, 1); CHECK(f.finish(t) && !ran && !slept); // armed twice while queued: one call
        f.arm(t, 1); t->waiting = false; flying = t; again = true;
        CHECK(f.finish(t) && ran == 1 && slept == 1 && !t->waiting); // it armed itself: that one is cancelled
        // One on its way and a second queued behind it: cancelling the second must not forget the first
        // (review 2027-01-02).
        ran = slept = 0;
        f.arm(t, 1); t->waiting = false; flying = t;
        f.arm(t, 1); CHECK(t->waiting);
        CHECK(f.finish(t) && ran == 1 && slept == 1 && !t->waiting);
        slept = 0;
        f.arm(t, 1); t->waiting = false;                        // one that never ends is not waited for for ever
        CHECK(!f.finish(t) && slept == 2000);
    }

    // Real sleep, only with tvkscreensleep=1: macOS is allowed to sleep, and a wake reports what the chip lost.
    static NVDA z;
    argSleep = 1;
    // tvkscreensleep=1 alone is not enough: no GPU driver, or one that cannot restore the screen, keeps the Mac awake.
    static NVDA alone, unready;
    static IOService gpu;
    CHECK(alone.probe(&nub, &score) && alone.start(&nub) && alone.enableController() == 0);
    for (unsigned i = 0; i < 3; ++i) CHECK(alone.states[i].v[1] & kIOPMPreventSystemSleep);
    IOService::matched = &gpu;
    CHECK(unready.probe(&nub, &score) && unready.start(&nub) && unready.enableController() == 0);
    for (unsigned i = 0; i < 3; ++i) CHECK(unready.states[i].v[1] & kIOPMPreventSystemSleep);
    static OSObject yes;
    gpu.setProperty("TVKWakeReady", &yes);
    CHECK(z.probe(&nub, &score) == &z && z.start(&nub) && z.enableController() == 0);
    for (unsigned i = 0; i < 3; ++i) CHECK(!(z.states[i].v[1] & kIOPMPreventSystemSleep));
    registers[0x610b24 / 4] = 0x8003; registers[0x61c004 / 4] = 1;
    CHECK(z.setAttribute(kIOPowerStateAttribute, 0) == 0);
    TVKSleepRecord r = z.asleep;
    CHECK(r.taken);
    registers[0x610b24 / 4] = 0; registers[0x61c004 / 4] = 0;
    CHECK(z.setAttribute(kIOPowerStateAttribute, 2) == 0 && z.lost == 2 && !z.asleep.taken);
    CHECK(z.setAttribute(kIOPowerStateAttribute, 0) == 0 && z.setAttribute(kIOPowerStateAttribute, 2) == 0 && z.lost == 0);
    CHECK(z.setAttribute(kIOPowerStateAttribute, 1) == 0 && !z.asleep.taken); // a dark screen is not sleep
    registers[0x610b24 / 4] = 0x8003;

    // The lid: nothing without tvklid=1. With it macOS is told after a start and again after each wake, never asleep.
    const int timers = callCount;
    static NVDA lidOff, lid;
    CHECK(lidOff.probe(&nub, &score) && lidOff.start(&nub) && callCount == timers && !lidOff.lidTimer);
    argLid = 1;
    CHECK(lid.probe(&nub, &score) && lid.start(&nub) && callCount == timers + 1);
    Call *l = &calls[timers];
    CHECK(l->entered == 1 && l->when == 15 && !rootDomain.got);
    fire(l); CHECK(rootDomain.got == 1 && rootDomain.last == kIOPMEnableClamshell);
    lid.lidSoon(); // the next one
    l->waiting = false; // on its way already
    const int stopped = cancelled;
    CHECK(lid.setAttribute(kIOPowerStateAttribute, 0) == 0 && cancelled == stopped + 1);
    l->fn(l->arg, nullptr); CHECK(rootDomain.got == 1); // too late to cancel: still nothing
    CHECK(lid.setAttribute(kIOPowerStateAttribute, 1) == 0 && lid.setAttribute(kIOPowerStateAttribute, 2) == 0);
    CHECK(l->entered == 3); fire(l); CHECK(rootDomain.got == 2);
    argLid = 0; argSleep = 0;

    // Without tvkvblidle=1 the timer keeps running while macOS has the interrupt off (checked above: entered 3).
    // With it, the timer stops there and starts again with the interrupt.
    argVblIdle = 1; blanks = 0; c->entered = 0;
    CHECK(s.registerForInterruptType(kIOFBVBLInterruptType, blank, nullptr, nullptr, &ref) == 0 && c->entered == 1);
    fire(c); CHECK(blanks == 1 && c->entered == 2);
    CHECK(s.setInterruptState(ref, 0) == 0 && c->entered == 2);
    fire(c); CHECK(blanks == 1 && c->entered == 2);   // stopped: nothing wakes the processor
    CHECK(s.setInterruptState(ref, 1) == 0 && c->entered == 3);      // started again
    CHECK(s.setInterruptState(ref, 1) == 0 && c->entered == 3);      // only once
    fire(c); CHECK(blanks == 2 && c->entered == 4);
    CHECK(s.setInterruptState(ref, 0) == 0 && s.setInterruptState(ref, 1) == 0 && c->entered == 4); // never stopped
    CHECK(s.setInterruptState(ref, 0) == 0); fire(c); CHECK(c->entered == 4);
    CHECK(s.unregisterInterrupt(ref) == 0);
    CHECK(s.registerForInterruptType(kIOFBVBLInterruptType, blank, nullptr, nullptr, &ref) == 0 && c->entered == 5);
    fire(c); CHECK(blanks == 3 && c->entered == 6);
    CHECK(s.unregisterInterrupt(ref) == 0);
    argVblIdle = 0;
    // The gap: macOS switches the interrupt on after the timer call has seen it off.
    TVKVblIdle vi; vi.begin(true); int on = 1;
    CHECK(!vi.mayStop(&on) && vi.running == 1 && !vi.stops);

    static TVKScreenAsk a;
    a.provider_ = &s;
    const int before = callCount;
    CHECK(!a.start(&s) && callCount == before); // off without tvkscreenask
    argAsk = 120; CHECK(a.start(&s));
    fire(&calls[callCount - 1]);
    return 0;
}

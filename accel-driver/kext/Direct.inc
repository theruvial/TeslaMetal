// SPDX-License-Identifier: GPL-3.0-only
// tvkboot=1 (2026-12-30), a part of class TVKAccel: what tvkacceldesktop pipe, on and beam did from the start script, done
// by a thread of ours before WindowServer asks. Decisions: TVKBoot.h. Without tvkboot=1 bootState stays Idle and nothing
// here runs.
// The desktop goes on when two things have happened, in either order: the screen is connected, and /etc/rc.server has said
// (tvkacceldesktop rules) that the sandbox lets WindowServer reach TVKGPU. launchd runs rc.server before any daemon, so a
// WindowServer that comes without the word would only crash.
//   TVKBoot  "direct", "script", "connecting, desktop off", "connected, waiting for the sandbox line, desktop off", or
//            "fell back: <reason>, desktop off". The start script reads it.
    enum { Idle, Connecting, Running, Failed };
    int bootState = Idle; // Running: the screen is connected and nobody gave up
    IOLock *bootLock = nullptr; // guards every change of these, loop and serving. Nothing else is called while it is held.
    bool rules = false;         // the word has come
    bool noLine = false;        // a WindowServer came before it
    bool threadDone = false;
    int badBefore = -1;         // the count before this start raised it, -1 until then
    TVKLoop loop = {};
    int serving = 0; // the WindowServer the good-start clock runs for
    thread_call_t goodCall = nullptr, syncCall = nullptr, undoCall = nullptr;
    TVKFlight goodFlight, syncFlight, undoFlight; // one per timer, so that stop() can wait for it (screen/Flight.h)

    int bootNow() { return __atomic_load_n(&bootState, __ATOMIC_ACQUIRE); }
    static unsigned long long bootClock() {
        uint64_t at, ns;
        clock_get_uptime(&at);
        absolutetime_to_nanoseconds(at, &ns);
        return ns;
    }
    void bootFell(const char *why) {
        char text[128];
        snprintf(text, sizeof text, "fell back: %s, desktop off", why);
        setProperty("TVKBoot", text);
        IOLog("TVKAccel boot: %s\n", text);
    }

    // The count of bad starts, in kernel_task: NVRAM refuses other writers. The sync key is the one the nvram tool uses.
    // The open kernel source limits it to one in 15 minutes, the first is free.
    static bool bootCount(unsigned char bad) {
        IORegistryEntry *nvram = tvkOptions();
        if (!nvram) return false;
        OSData *data = OSData::withBytes(&bad, 1);
        OSString *sync = OSString::withCString("IONVRAM-SYNCNOW-PROPERTY");
        const bool written = data && nvram->setProperty(TVK_BAD_NAME, data);
        const bool synced = written && sync && nvram->setProperty("IONVRAM-SYNCNOW-PROPERTY", sync);
        if (sync) sync->release();
        if (data) data->release();
        nvram->release();
        unsigned back;
        const bool kept = tvkBadCount(&back) && back == bad;
        IOLog("TVKAccel boot: bad starts now %u, written %d, read back %d, sync asked %d\n", bad, written, kept, synced);
        return written && kept;
    }
    void bootCountUp() {
        // The kernel publishes this once NVRAM can be written.
        IOService *resources = IOService::getResourceService();
        for (unsigned n = 0; n < 100; ++n) {
            OSObject *ready = resources ? resources->copyProperty("IONVRAM") : nullptr;
            if (ready) { ready->release(); break; }
            IOSleep(20);
        }
        unsigned bad;
        tvkBadCount(&bad);
        badBefore = int(bad);
        const bool kept = bootCount(tvkBadRaise(bad));
        setProperty("TVKBootCounted", kept);
        if (!kept) IOLog("TVKAccel boot: the count of bad starts could not be kept, only the start script can count\n");
    }

    // Is a registered service of this class on our card?
    bool bootPresent(const char *name) {
        OSDictionary *wanted = IOService::serviceMatching(name);
        OSIterator *found = wanted ? IOService::getMatchingServices(wanted) : nullptr;
        if (wanted) wanted->release();
        bool ours = false;
        while (OSObject *object = found && !ours ? found->getNextObject() : nullptr) {
            IORegistryEntry *up = OSDynamicCast(IOService, object);
            for (int step = 0; up && up != card && step < 8; ++step) up = up->getParentEntry(gIOServicePlane);
            ours = up == card;
        }
        if (found) found->release();
        return ours;
    }
    bool bootComes(const char *name, unsigned seconds) {
        for (unsigned n = 0; n < seconds * 50; ++n) {
            if (bootPresent(name)) return true;
            if (bootNow() != Connecting) return false;
            IOSleep(20);
        }
        return false;
    }

    // nullptr when the screen is connected.
    const char *bootSteps() {
        if (argument("tvkscreen") != 1) return "tvkscreen=1 is missing";
        bootCountUp(); // before anything that could panic
        if (!bootComes("NVDA", 10)) return "our framebuffer did not come";
        if (!bootComes("TVKGPU", 5)) return "TVKGPU did not come";
        // IOGraphics asks the accelerator to look at the screen once per card, holding its own locks (IOFramebuffer.cpp,
        // probeAccelerator). Let that pass first: our sweep takes the locks in the other order.
        auto display = static_cast<TVKDisplay *>(machine);
        for (unsigned n = 0; n < 50 && !display->wasAsked(); ++n) IOSleep(20);
        if (bootNow() != Connecting) return "WindowServer did not wait";
        if (connectScreen() != kIOReturnSuccess) return "the display machine did not start";
        if (machine->getFramebufferCount() != 1 || !tvkScreen) return "there is no display pipe";
        if (switchBeam(true) != kIOReturnSuccess) IOLog("TVKAccel boot: no beam, copies may be seen halfway\n");
        return nullptr;
    }
    static void bootThread(void *me, wait_result_t) {
        auto self = static_cast<TVKAccel *>(me);
        const unsigned long long began = bootClock();
        const char *why = self->bootSteps();
        if (!why) {
            tvkPointerConnect(true);
            // Before the lock: the word may come right after it and must have the last say.
            self->setProperty("TVKBoot", "connected, waiting for the sandbox line, desktop off");
        }
        IOLockLock(self->bootLock);
        const bool waited = self->bootState == Connecting;
        const bool good = waited && !why, on = good && self->rules;
        if (on) __atomic_store_n(&self->desktop, 1, __ATOMIC_RELEASE);
        if (waited) __atomic_store_n(&self->bootState, good ? Running : Failed, __ATOMIC_RELEASE);
        const bool noLine = self->noLine;
        self->threadDone = true;
        IOLockUnlock(self->bootLock);
        IOLog("TVKAccel boot: screen %s after %llu ms\n", why ? "not connected" : "connected", (bootClock() - began) / 1000000);
        if (on) self->bootOn();
        else if (!good) {
            if (!why) self->bootTakeBack(); // connected, but WindowServer has gone on without us
            if (!waited) why = "WindowServer did not wait";
            self->bootFell(noLine ? "no sandbox line" : why);
        }
        if (noLine) self->bootUncount(); // not bootUndo: this is no timer call (review 2027-01-02)
        self->release();
        thread_terminate(current_thread());
    }

    void bootOn() { // whoever stored desktop = 1
        setProperty("TVKDesktop", true);
        setProperty("TVKBoot", "direct");
        IOLog("TVKAccel boot: direct, desktop on\n");
    }
    void bootTakeBack() {
        tvkPresentOff();
        tvkPointerConnect(false);
    }
    // A start without the sandbox line is no crash and doesn't count as a bad one.
    void bootUncount() {
        if (badBefore >= 0) bootCount((unsigned char)badBefore);
    }
    static void bootUndo(thread_call_param_t me, thread_call_param_t) {
        auto self = static_cast<TVKAccel *>(me);
        TVKFlight::Run run(self->undoFlight);
        self->bootUncount();
    }

    // Root says that the sandbox line is in place. Refused unless this start can still use it.
    IOReturn bootRules() {
        const int state = bootNow();
        if (state != Connecting && state != Running) return kIOReturnUnsupported;
        IOLockLock(bootLock);
        const bool open = bootState != Failed, first = open && !rules, on = first && bootState == Running;
        if (first) rules = true;
        if (on) __atomic_store_n(&desktop, 1, __ATOMIC_RELEASE);
        IOLockUnlock(bootLock);
        if (first) IOLog("TVKAccel boot: the sandbox line is there\n");
        if (first) setProperty("TVKRules", true);
        if (on) bootOn();
        return open ? kIOReturnSuccess : kIOReturnUnsupported;
    }

    // From start(), before registerService: whoever finds us must also find that there is something to wait for.
    void bootPrepare(bool metal) {
        const TVKWay way = tvkBootDecide();
        if (way == TVKWayNone) return;
        if (way == TVKWayScript) {
            setProperty("TVKBoot", "script");
            IOLog("TVKAccel boot: script\n");
            return;
        }
        if (way == TVKWayFellBack) return bootFell("the last starts were bad");
        if (!metal || tvkPipeLevel != 2) return bootFell("tvkaccelmetal=1 and tvkaccelpipe=2 are needed");
        bootLock = IOLockAlloc();
        goodCall = thread_call_allocate(bootGood, this);
        syncCall = thread_call_allocate(bootSync, this);
        undoCall = thread_call_allocate(bootUndo, this);
        if (!bootLock || !goodCall || !syncCall || !undoCall) return bootFell("no memory");
        tvkDirect = 1;
        setProperty("TVKBoot", "connecting, desktop off");
        __atomic_store_n(&bootState, Connecting, __ATOMIC_RELEASE);
    }
    void bootBegin() {
        if (bootNow() != Connecting) return;
        thread_t thread = nullptr;
        retain(); // the thread's own
        if (kernel_thread_start(bootThread, this, &thread) == KERN_SUCCESS) { thread_deallocate(thread); return; }
        __atomic_store_n(&bootState, Failed, __ATOMIC_RELEASE);
        bootFell("no thread");
        release();
    }

    void bootStop() {
        if (!bootLock) return;
        IOLockLock(bootLock);
        if (bootState == Connecting) __atomic_store_n(&bootState, Failed, __ATOMIC_RELEASE);
        IOLockUnlock(bootLock);
    }

    // WindowServer opens the accelerator: wait until the screen is connected or won't be, at most 6 s. Without the word
    // there is nothing to wait for.
    void bootWait() {
        if (bootNow() != Connecting && bootNow() != Running) return;
        IOLockLock(bootLock);
        const bool lost = !rules && bootState != Failed, connected = bootState == Running, undo = lost && threadDone;
        if (lost) {
            noLine = true;
            __atomic_store_n(&bootState, Failed, __ATOMIC_RELEASE);
        }
        IOLockUnlock(bootLock);
        if (lost) {
            if (connected) bootTakeBack();
            bootFell("no sandbox line");
            if (undo) bootLater(undoFlight, undoCall, 0); // not here: this is WindowServer's own thread, NVRAM would refuse it
            return;
        }
        if (bootNow() != Connecting) return;
        const unsigned long long began = bootClock();
        while (bootNow() == Connecting && bootClock() - began < 6000000000ull) IOSleep(20);
        IOLockLock(bootLock);
        const bool late = bootState == Connecting;
        if (late) __atomic_store_n(&bootState, Failed, __ATOMIC_RELEASE);
        IOLockUnlock(bootLock);
        IOLog("TVKAccel boot: WindowServer pid %d waited %llu ms%s\n", proc_selfpid(), (bootClock() - began) / 1000000,
              late ? ", too long" : "");
    }
    void bootServer(int pid) {
        if (bootNow() != Running || !__atomic_load_n(&desktop, __ATOMIC_ACQUIRE)) return;
        IOLockLock(bootLock);
        const bool over = tvkLoopSaw(&loop, pid, bootClock());
        IOLockUnlock(bootLock);
        if (!over) return;
        __atomic_store_n(&desktop, 0, __ATOMIC_RELEASE);
        setProperty("TVKDesktop", false);
        bootTakeBack();
        bootFell("WindowServer kept restarting");
    }
    // It has its user client. A minute from now it should still be the same one.
    void bootServed(int pid) {
        if (bootNow() != Running) return;
        IOLockLock(bootLock);
        const bool fresh = loop.pid[0] == pid && serving != pid;
        if (fresh) serving = pid;
        IOLockUnlock(bootLock);
        if (fresh) bootLater(goodFlight, goodCall, 61);
    }
    static void bootLater(TVKFlight &flight, thread_call_t call, unsigned seconds) {
        uint64_t when;
        clock_interval_to_deadline(seconds, kSecondScale, &when);
        flight.arm(call, when); // a call that is still waiting gets the new time
    }
    static void bootGood(thread_call_param_t me, thread_call_param_t) {
        auto self = static_cast<TVKAccel *>(me);
        TVKFlight::Run run(self->goodFlight);
        IOLockLock(self->bootLock);
        const int pid = self->serving;
        const bool good = tvkGoodStart(&self->loop, pid, bootClock());
        IOLockUnlock(self->bootLock);
        if (!good || !__atomic_load_n(&self->desktop, __ATOMIC_ACQUIRE)) return;
        proc_t alive = proc_find(pid);
        if (!alive) return;
        proc_rele(alive);
        self->setProperty("TVKBootGood", true);
        IOLog("TVKAccel boot: good, WindowServer pid %d has run for a minute\n", pid);
        bootCount(0);
        bootLater(self->syncFlight, self->syncCall, 16 * 60); // the first sync of this boot was spent on raising the count
    }
    static void bootSync(thread_call_param_t me, thread_call_param_t) {
        TVKFlight::Run run(static_cast<TVKAccel *>(me)->syncFlight);
        bootCount(0);
    }

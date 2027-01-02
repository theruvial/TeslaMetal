"""Exercise production gates offline with PC clang, without an SDK."""
import _ctypes
import ctypes as c
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

def tool(name):
    """A clang tool from the folder in CLANG_BIN, or from PATH."""
    found = shutil.which(name, path=os.environ.get("CLANG_BIN") or None)
    if not found:
        raise SystemExit(f"{name} not found: set CLANG_BIN to the folder of a clang build")
    return found


class Host(unittest.TestCase):
    def test_personality_matches_only_our_card_and_never_publishes_metal_by_default(self):
        info = plistlib.loads((ROOT/"kext/Info.plist").read_bytes())
        row, = info["IOKitPersonalities"].values()
        self.assertEqual(row["IOPCIPrimaryMatch"], "0x08a010de")
        self.assertEqual(row["IOMatchCategory"], "org.thea.TVKAccel")
        self.assertFalse(any("Metal" in key for key in row))
        plugin = plistlib.loads((ROOT/"plugin/Info.plist").read_bytes())
        self.assertEqual(plugin["NSPrincipalClass"], "TVKAccelDevice")

    def test_every_pre_super_refusal_retains_the_uninitialized_device(self):
        text = (ROOT/"plugin/Device.m").read_text()
        before = text.split("@implementation TVKAccelDevice")[1].split("self = [super initWithAcceleratorPort:port]")[0]
        self.assertEqual(before.count("return refuse(self)"), 3)
        # Only the initializer matters; the forwarding method above it may answer nil.
        self.assertNotIn("return nil", before[before.index("initWithAcceleratorPort"):])
        self.assertIn("(void)CFBridgingRetain(obj);", text)


def body(path, start):
    """The text of one function, from its opening line to its closing brace."""
    text = (ROOT/path).read_text()
    at = text.index(start)
    depth = 0
    for end in range(text.index("{", at), len(text)):
        depth += {"{": 1, "}": -1}.get(text[end], 0)
        if not depth:
            return text[at:end+1]
    raise AssertionError("unclosed " + start)


class Ownership(unittest.TestCase):
    def test_a_function_from_the_layer_is_not_claimed_as_already_retained(self):
        # ARC hands over ownership only from alloc, new, copy, mutableCopy and init methods.
        text = (ROOT/"plugin/Constants.m").read_text()
        call = text[:text.index('sel_registerName("tvkFunctionWithName:constants:")')]
        cast = re.findall(r"\(\((\w+)\)objc_msgSend\)", call)[-1]
        typedef, = [line for line in text.splitlines() if line.startswith(f"typedef id (*{cast})")]
        self.assertNotIn("RETAINED", typedef)


class Screen(unittest.TestCase):
    def test_the_screen_resource_is_given_from_level_2_on_and_never_without_the_frame_lock(self):
        # Runs the real tvkFramesStart and initFramebufferResource at both levels. Until 2027-01-01 this only read
        # the text, and still passed after the resource stopped needing tvkscan (tvkGive is on by default).
        display = (ROOT/"kext/Display.cpp").read_text()
        give, = re.findall(r"^int tvkGive = \d;$", display, re.M)
        scanning, = re.findall(r"^static inline bool scanning\(\) .*$", display, re.M)
        source = """
#define IOLog(...) ((void)0)
#define PIPELOG(...) ((void)0)
#define TVK_H 800
typedef unsigned long long IOByteCount; typedef void *thread_call_t; typedef int IOLock;
static int tvkPipeLevel, tvkScan, nullLocks, lockThere, given;
static void IOLockLock(IOLock *l) { if (!l) ++nullLocks; } static void IOLockUnlock(IOLock *l) { if (!l) ++nullLocks; }
static IOLock *IOLockAlloc() { return &lockThere; }
static thread_call_t thread_call_allocate(void *, void *) { return &lockThere; }
static void pointerStart() {} static void tvkStartReady() {} static void tvkStartSee() {} static void scanOwes() {}
static void *showWorker, *scanTimeout; static thread_call_t scanTimer;
static struct { IOLock *lock; thread_call_t worker; bool mapped; struct { unsigned bytesPerRow; } info; } frames;
struct IOAccelMemory {}; struct IOAccelResource2 {};
struct Picture { unsigned long long getPhysicalSegment(int, IOByteCount *n) { *n = 5120ull * TVK_H; return 0x1000; }
    unsigned long long getLength() { return 5120ull * TVK_H; } };
static Picture framebuffer;
static IOAccelMemory *tvkScanoutMemory(void *, IOAccelResource2 *, unsigned long long, unsigned long long, unsigned) {
    static IOAccelMemory m; ++given; return &m; }
struct TVKDisplayPipe { void *owner; unsigned index; Picture *picture;
    IOAccelMemory *initFramebufferResource(unsigned int, IOAccelResource2 *); };
""" + "\n".join([give, scanning, body("kext/Display.cpp", "bool tvkFramesStart("),
                    body("kext/Display.cpp", "IOAccelMemory *TVKDisplayPipe::initFramebufferResource(")]) + """
// 0: nothing given. 1: given. -1: a lock that does not exist was taken.
extern "C" __declspec(dllexport) int ask(int level, int giving, int scan, unsigned at, unsigned index, int mapped) {
    frames.lock = nullptr; frames.worker = nullptr; nullLocks = 0;
    tvkPipeLevel = level; tvkGive = giving; tvkScan = scan;
    if (!tvkFramesStart()) return -2;
    frames.mapped = mapped; frames.info.bytesPerRow = 5120;
    IOAccelResource2 resource; TVKDisplayPipe pipe = { nullptr, index, &framebuffer };
    const bool got = pipe.initFramebufferResource(at, &resource) != nullptr;
    return nullLocks ? -1 : got;
}
extern "C" __declspec(dllexport) int giving_at_boot() { return tvkGive; }
"""
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            def run(name, *args):
                subprocess.run([tool(name), *args], check=True, cwd=tmp, env=dict(os.environ, TEMP=tmp, TMP=tmp))
            Path(tmp, "r.cpp").write_text(source)
            run("clang", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-c", "r.cpp", "-o", "r.obj")
            run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:r.dll", "r.obj")
            dll = c.CDLL(str(Path(tmp, "r.dll")))
            try:
                self.assertEqual(dll.giving_at_boot(), 1)
                #         level, tvkGive, tvkscan, at, index, mapped
                self.assertEqual(dll.ask(2, 1, 0, 0, 0, 1), 1)  # by default, with no tvkscan
                self.assertEqual(dll.ask(2, 0, 1, 0, 0, 1), 1)
                self.assertEqual(dll.ask(2, 0, 0, 0, 0, 1), 0)
                self.assertEqual(dll.ask(2, 1, 0, 1, 0, 1), 0)
                self.assertEqual(dll.ask(2, 1, 0, 0, 1, 1), 0)
                self.assertEqual(dll.ask(2, 1, 0, 0, 0, 0), 0)
                for giving, scan in ((1, 0), (0, 1), (1, 2)):
                    self.assertEqual(dll.ask(1, giving, scan, 0, 0, 1), 0)  # level 1 has no lock
            finally:
                _ctypes.FreeLibrary(dll._handle)

    def test_nothing_gives_the_screen_resources_memory_back(self):
        boot = body("kext/TVKAccel.cpp", "static kern_return_t validateParents(")
        self.assertIn('tvkScan = tvkPipeLevel == 2 && (scan == 1 || scan == 2) ? scan : 0;', boot)
        ask = body("kext/Display.cpp", "IOAccelMemory *TVKDisplayPipe::initFramebufferResource(")
        self.assertNotRegex(ask, r"screenInfo|mapScreen|tvkScreen")
        text = (ROOT/"kext/Objects.h").read_text()
        self.assertIn("if (screenAt || !backing) return;", text)
        self.assertLess(text.index("if (screenAt) { address() = screenAt; return true; }"),
                        text.index("backing = IOBufferMemoryDescriptor::inTaskWithOptions"))

    def test_the_screen_resource_is_refused_while_the_frame_lock_does_not_exist(self):
        # The lock is made only at tvkaccelpipe=2; at level 1 the family's request met IOLockLock(nullptr).
        start = body("kext/Display.cpp", "bool tvkFramesStart(")
        self.assertLess(start.index("if (tvkPipeLevel != 2) return true;"), start.index("frames.lock = IOLockAlloc()"))
        ask = body("kext/Display.cpp", "IOAccelMemory *TVKDisplayPipe::initFramebufferResource(")
        refusal = ask[:ask.index("return nullptr;")]
        self.assertIn("!frames.lock", refusal)
        self.assertLess(ask.index("return nullptr;"), ask.index("IOLockLock(frames.lock)"))

    def test_staged_screen_pictures_hold_back_scheduling_only_under_tvkscan(self):
        boot = body("kext/TVKAccel.cpp", "bool start(IOService *provider) override")
        self.assertIn('__atomic_load_n(&tvkScan, __ATOMIC_ACQUIRE)) setProperty("TVKPanelStore", true)', boot)
        plugin = (ROOT/"plugin/Device.m").read_text()
        self.assertIn('self && tvkEqual(getprogname(), "WindowServer")', plugin)
        self.assertIn("if (panelStore) panelStore()", plugin)
        metal = (ROOT.parent/"metal/TVKMetal.m").read_text()
        delay = metal[metal.index("- (void)scheduleAfterSubmit:"):metal.index("- (void)completeStores:")]
        for guard in ("fence&&!started", "__atomic_load_n(&delayPanel", "t->w==1280&&t->h==800", "delayedSchedule=YES"):
            self.assertIn(guard, delay)

    # Source checks: the PC cannot run these kernel paths.
    def test_factories_the_pipe_may_use_hand_back_real_objects(self):
        for name in ("Resource", "SysMemory", "VidMemory", "MemoryMap"):
            text = body("kext/TVKAccel.cpp", f"OSObject *new{name}() override")
            self.assertIn(f"OSTypeAlloc(TVK{name})", text)

    def test_nothing_connects_the_screen_until_root_asks(self):
        family = (ROOT/"kext/Family.h").read_text()
        display = family[family.index("class TVKDisplay :"):]
        start = display[display.index("bool start(IOPCIDevice *pci) override"):display.index("void stop() override")]
        self.assertIn("!tvkLive()", start)
        self.assertLess(start.index("!tvkLive()"), start.index("IOAccelLegacyDisplayMachine::start"))
        boot = body("kext/TVKAccel.cpp", "bool start(IOService *provider) override")
        self.assertNotIn("tvkConnected", boot)
        self.assertNotIn("publishPipeCapabilities", boot)
        ask = body("kext/TVKAccel.cpp", "IOReturn setProperties(OSObject *props) override")
        self.assertLess(ask.index("kIOClientPrivilegeAdministrator"), ask.index("connectScreen()"))


    def test_kernel_addresses_go_only_to_root_and_the_window_server(self):
        answer = body("kext/Agdc.cpp", "IOReturn TVKDeviceControl::vendor_doDeviceAttribute")
        guard = answer.index("if (uid == 0 || uid == 88)")
        for field in ("c->pciDevice =", "c->framebuffer[0] ="):
            self.assertEqual(answer.count(field), 1)
            self.assertGreater(answer.index(field), guard)

    def test_every_refusal_is_counted_even_after_the_line_budget(self):
        answer = body("kext/Agdc.cpp", "IOReturn TVKDeviceControl::vendor_doDeviceAttribute")
        self.assertIn("if (const unsigned count = tvkRefused(refused, times, 16, cmd))", answer)

    def test_device_control_checks_the_parent_size_before_making_one(self):
        start = body("kext/Agdc.cpp", "bool tvkStartDeviceControl")
        self.assertLess(start.index("getClassSize"), start.index("OSTypeAlloc"))
        ask = body("kext/TVKAccel.cpp", "IOReturn connectScreen()")
        self.assertIn("tvkStartDeviceControl(card, tvkScreen)", ask)


class Locks(unittest.TestCase):
    def test_the_framebuffer_is_never_asked_inside_the_familys_calls(self):
        for name in ("void tvkTakeFrame(", "void tvkShow("):
            self.assertNotRegex(body("kext/Display.cpp", name), r"tvkScreen|screenInfo|mapScreen", name)

    def test_a_surface_buffer_reports_its_real_row_length(self):
        self.assertIn("tvkSetRow(resource, pitch)", body("kext/Surface.cpp", "void shapeSurface("))
        self.assertEqual((ROOT / "kext/Objects.h").read_text().count("*pitch = rowBytes;"), 2)

    def test_a_locked_buffer_gets_the_newest_frame_before_window_server_draws(self):
        text = body("kext/Surface.cpp", "void surface_lock_options(")
        self.assertLess(text.index("IOAccelLegacySurface::surface_lock_options("), text.index("tvkGiveFrame("))
        self.assertLess(text.index("tvkGiveFrame("), text.index("PASS_RESULT("))

    def test_a_stroke_is_read_before_the_unlock_and_painted_at_its_swap(self):
        text = body("kext/Surface.cpp", "void surface_unlock_options(")
        self.assertLess(text.index("tvkTakeStroke("), text.index("IOAccelLegacySurface::surface_unlock_options("))
        text = body("kext/Surface.cpp", "void didSubmitSwap(")
        self.assertLess(text.index("tvkPaintStroke("), text.index("tvkShow(capture)"))

    def test_the_panel_light_is_taken_over_only_with_the_display_registers_open(self):
        text = (ROOT/"kext/Display.cpp").read_text()
        connect = text[text.index("void tvkPointerConnect("):text.index("static void panelTaken(")]
        self.assertIn("const bool can = on && panelCall && screenSwitch.bar;", connect)
        self.assertNotIn("on && panelCall ?", connect)
        self.assertEqual(connect.count("can ? reinterpret_cast<void *>(&tvkPanel"), 2)

    def test_only_root_can_read_the_panel(self):
        text = body("kext/TVKAccel.cpp", "IOReturn setProperties(")
        self.assertLess(text.index("kIOClientPrivilegeAdministrator"), text.index("tvkPhoto("))

    def test_frames_and_strokes_reach_the_simulated_panel(self):
        done = subprocess.run([sys.executable, "-B", ROOT/"tests/frames/run.py", ROOT], capture_output=True, text=True,
                              env=dict(os.environ, CLANG_BIN=str(Path(tool("clang")).parent)))
        self.assertEqual(done.returncode, 0, done.stdout[-3000:] + done.stderr[-3000:])

    def test_panel_trials_require_admin_before_either_answer_can_change(self):
        text = body("kext/TVKAccel.cpp", "IOReturn setProperties(")
        self.assertIn('getObject("TVKPanelTrial")', text)
        self.assertLess(text.index("kIOClientPrivilegeAdministrator"), text.index("tvkPanelTrial("))
        self.assertIn("tvkPanelAnswer(1, index, backed)", (ROOT/"kext/Display.cpp").read_text())
        self.assertIn("tvkPanelAnswer(2, at, base)", (ROOT/"kext/Family.h").read_text())

    def test_only_root_can_switch_the_filling_off(self):
        text = body("kext/TVKAccel.cpp", "IOReturn setProperties(")
        self.assertLess(text.index("kIOClientPrivilegeAdministrator"), text.index("tvkForward"))

    def test_the_locked_pixels_are_copied_before_the_unlock_can_take_them_away(self):
        text = body("kext/Surface.cpp", "void surface_unlock_options(")
        self.assertLess(text.index("tvkTakeFrame("), text.index("IOAccelLegacySurface::surface_unlock_options("))


class Scripts(unittest.TestCase):
    def test_the_screen_driver_and_colour_follower_checks_run_with_the_suite(self):
        # Discovery only finds tests/test_*.py, so these two ran only when somebody named them.
        for script in ("screen/test.py", "colour/test.py"):
            with self.subTest(script):
                done = subprocess.run([sys.executable, "-B", ROOT/script], capture_output=True, text=True, timeout=120,
                                      env=dict(os.environ, CLANG_BIN=str(Path(tool("clang")).parent)))
                self.assertEqual(done.returncode, 0, done.stdout[-3000:] + done.stderr[-3000:])


class Timers(unittest.TestCase):
    def test_the_screen_driver_waits_for_its_timers_before_it_goes_away(self):
        text = (ROOT/"screen/TVKScreen.cpp").read_text()
        stop = text[text.index("void stop(IOService *provider) override {"):]
        stop = stop[:stop.index("IOFramebuffer::stop(provider)")]
        self.assertIn("lidFlight.finish(lidTimer)", stop)
        self.assertIn("vblFlight.finish(vblTimer)", stop)
        ask = text[text.index("class TVKScreenAsk"):]
        self.assertIn("flight.finish(later)", ask[ask.index("void stop("):])

    def test_no_kext_asks_for_the_wait_macos_offers_nobody(self):
        # kmutil refused the screen driver for it (2027-01-01): "could not find a kext which exports this symbol".
        sources = [p for folder in ("kext", "screen") for p in (ROOT/folder).rglob("*")
                   if p.suffix in (".c", ".cpp", ".h", ".inc", ".m") and p.name not in ("standins.h", "checks.cpp")]
        self.assertTrue({"TVKAccel.cpp", "Direct.inc", "Flight.h"} <= {p.name for p in sources})
        for path in sources:
            code = re.sub(r"//[^\n]*|/\*.*?\*/", "", path.read_text(encoding="utf8"), flags=re.S)
            self.assertNotRegex(code, r"\bthread_call_cancel_wait\b", path.name)

    def test_the_accelerator_waits_for_its_timers_and_forgets_itself_when_stopped(self):
        stop = body("kext/TVKAccel.cpp", "void stop(IOService *provider) override")
        before = stop[:stop.index("IOGraphicsAccelerator2::stop(provider)")]
        waits = [before.index(f"{name}Flight.finish({name}Call)") for name in ("good", "sync", "undo")]
        self.assertEqual(waits, sorted(waits))  # a running goodCall arms syncCall, so it is waited for first
        self.assertIn("if (tvkNode == this) tvkNode = nullptr;", before)
        self.assertIn("if (tvkScanService == this) tvkScanService = nullptr;", before)
        # A timer the helper did not arm, or a call whose first line does not tell it, is not waited for.
        direct = (ROOT/"kext/Direct.inc").read_text()
        self.assertNotIn("thread_call_enter", direct)
        for name in ("good", "sync", "undo"):
            call = body("kext/Direct.inc", f"static void boot{name.title()}(")
            self.assertRegex(call, rf"TVKFlight::Run run\([^;]*{name}Flight\);")


class Pipes(unittest.TestCase):
    def test_a_pipe_the_family_refused_is_not_kept_as_the_first(self):
        init = body("kext/Display.cpp", "bool TVKDisplayPipe::init(")
        after = init[init.index("IOAccelLegacyDisplayPipe::init(accel, machine, fb, at);"):]
        self.assertIn("if (!ok && tvkFirstPipe == this) tvkFirstPipe = nullptr;", after)


class Logs(unittest.TestCase):
    def test_the_familys_config_memory_is_not_written_to_the_log(self):
        # It holds kernel pointers, and anyone can read the log.
        fill = body("kext/TVKAccel.cpp", "void populateAccelConfig(")
        self.assertNotIn("reinterpret_cast<uint64_t *>(p + i)", fill)


class Switches(unittest.TestCase):
    def test_the_root_picture_tests_are_refused_while_pictures_are_switched(self):
        poke = body("kext/TVKAccel.cpp", "IOReturn pokeMachine(unsigned step)")
        refusal = "if (step >= 22 && step < 25 && tvkPresentMode) return kIOReturnBusy;"
        self.assertIn(refusal, poke)
        self.assertLess(poke.index(refusal), poke.index("flip.step("))

    def test_a_failed_return_to_the_firmware_picture_is_tried_again(self):
        text = (ROOT/"kext/Present.inc").read_text()
        work = text[text.index("static void flipWork("):text.index("static void switchTo(")]
        failed = work[work.index('screenSwitch.state("failed")'):]
        self.assertIn("if (to == FirmwarePicture && queued == Nothing && homeTries < HomeTries)", failed)
        self.assertLess(failed.index("queued = to;"), failed.index("thread_call_enter_delayed(flipCall, when)"))
        self.assertIn("homeTries = 0;", work[:work.index("else {")].split("screenSwitch.quick(at)")[1])


class FlipOpen(unittest.TestCase):
    def test_a_chip_that_failed_the_check_still_fails_the_next_time(self):
        source = """
#include <stdint.h>
typedef unsigned IOOptionBits; typedef int IOReturn;
enum { kIOPCIConfigBaseAddress0 = 0x10, kIOMapInhibitCache = 1, kIOMapReadOnly = 2, kIODirectionInOut = 3,
       kIODirectionOut = 1, kIOReturnSuccess = 0, kIOReturnNoDevice = 1, kIOReturnNotReady = 2, kIOReturnTimeout = 3 };
#define IOLog(...) ((void)0)
#define OSSafeReleaseNULL(p) do { if (p) (p)->release(); (p) = nullptr; } while (0)
static void OSSynchronizeIO() {} static void IODelay(unsigned) {} static void IOSleep(unsigned) {}
static void clock_get_uptime(uint64_t *t) { *t = 0; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *n) { *n = t; }
static uint32_t chip;
struct IOMemoryMap { uint64_t getLength() { return 0x1000000; } uintptr_t getVirtualAddress() { return (uintptr_t)&chip; }
    void release() {} };
struct IOPCIDevice { IOMemoryMap *mapDeviceMemoryWithRegister(int, int) { static IOMemoryMap m; return &m; } };
struct IOMemoryDescriptor { static IOMemoryDescriptor *withAddressRange(uint64_t, uint32_t, int, void *) { return nullptr; }
    IOMemoryMap *map(IOOptionBits) { return nullptr; } void release() {} };
#include "kext/Flip.h"
extern "C" __declspec(dllexport) int open_twice(unsigned id) {
    chip = id;
    TVKFlip flip; IOPCIDevice pci;
    const int first = flip.open(&pci), second = flip.open(&pci);
    return first * 10 + second;
}
extern "C" void *memset(void *p, int v, __SIZE_TYPE__ n) { for (__SIZE_TYPE__ i = 0; i < n; ++i) ((volatile char *)p)[i] = (char)v; return p; }
"""
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            def run(name, *args):
                subprocess.run([tool(name), *args], check=True, cwd=tmp, env=dict(os.environ, TEMP=tmp, TMP=tmp))
            Path(tmp, "f.cpp").write_text(source)
            run("clang", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-I", ROOT, "-c", "f.cpp", "-o", "f.obj")
            run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:f.dll", "f.obj")
            dll = c.CDLL(str(Path(tmp, "f.dll")))
            try:
                self.assertEqual(dll.open_twice(0x0af000a2), 11)
                self.assertEqual(dll.open_twice(0x0a8000a2), 0)
            finally:
                _ctypes.FreeLibrary(dll._handle)


class Gates(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(dir=ROOT)
        cls.addClassCleanup(tmp.cleanup)
        def run(name, *args):
            subprocess.run([tool(name), *args], check=True, cwd=tmp.name,
                           env=dict(os.environ, TEMP=tmp.name, TMP=tmp.name))
        Path(tmp.name, "g.cpp").write_text('''
#include "Gate.h"
#include "tests/parents.cpp"
#include "kext/Frame.h"
#include "kext/Rows.h"
extern "C" __declspec(dllexport) int rows(unsigned char *src, unsigned char *dst,
        unsigned char *cache, int valid, int fail) {
    unsigned written = 0;
    auto read = [&](unsigned y, unsigned char *row) {
        if ((int)y == fail) return false;
        __builtin_memcpy(row, src + y * 32, 16);
        return true;
    };
    return tvkRows(read, dst, 24, 16, 3, cache, valid, written) ? (int)written : -1;
}
#include "kext/Pick.h"
#include "kext/Spare.h"
#include "kext/Refusals.h"
extern "C" __declspec(dllexport) unsigned refused(unsigned *c, unsigned *t, unsigned n, unsigned cmd) { return tvkRefused(c, t, n, cmd); }
#include "kext/Strokes.h"
#include "kext/Beam.h"
extern "C" __declspec(dllexport) unsigned beamRow(unsigned l, unsigned e, unsigned t) { return tvkBeamRow(l, e, t); }
extern "C" __declspec(dllexport) unsigned scanTorn(const unsigned *y, const unsigned *row, unsigned n) {
    TVKScan s = {}; for (unsigned i = 0; i < n; ++i) s.at(y[i], row[i], 800); return s.torn; }
extern "C" __declspec(dllexport) int beamClear(unsigned r, unsigned f, unsigned l) { return tvkBeamClear(r, f, l); }
extern "C" __declspec(dllexport) int layer(const void *region, unsigned long long bytes, const unsigned *from, unsigned w, unsigned h,
                                           unsigned *screen, unsigned sw, unsigned sh) {
    static TVKRegion r;
    if (!tvkReadRegion(region, bytes, &r)) return -1;
    int n = 0;
    tvkStrokeRows(r, w, h, sw, sh, [&](unsigned to, unsigned at, unsigned k) {
        if (to + k > sw * sh || at + k > w * h) n = -1000000;
        for (unsigned i = 0; i < k && n >= 0; ++i, ++n) screen[to + i] = from[at + i];
    });
    return n;
}
extern "C" __declspec(dllexport) int spare(int latest, int reading) { return tvkSpare(latest, reading); }
#include "kext/agdc/Timing.h"
extern "C" __declspec(dllexport) int link(unsigned w, unsigned h, int screen, unsigned *seen) {
    unsigned t[NVK5_TIMING_WORDS]; NVAGDCLinkConfig l; int why = 0;
    nvk5_zero(&l, sizeof l); l.id = screen; tvkTiming(t, w, h);
    int r = nvk5_answer(NVK5_CMD_LINKCONFIG, &l, sizeof l, &l, sizeof l, t, sizeof t, &why);
    seen[0] = l.timing.hActive; seen[1] = l.timing.vActive; seen[2] = (unsigned)l.timing.pixelClock; seen[3] = l.port;
    return r;
}
extern "C" __declspec(dllexport) int gate(int e,int m,int o,int a,int b,int c,const char *s) {
    return tvkMode(e,m,o,a,b,c,s);
}
extern "C" __declspec(dllexport) int shareProbe(const char *s, int d) { return tvkProbeShared(s, 0, d); }
extern "C" __declspec(dllexport) int probe(const char *s, int d) { return tvkProbe(s, d); }
extern "C" __declspec(dllexport) int pipe(int m, int a, int ok) { return tvkPipe((TVKMode)m, a, ok); }
extern "C" void *memset(void *p, int v, __SIZE_TYPE__ n) { for (__SIZE_TYPE__ i = 0; i < n; ++i) ((volatile char *)p)[i] = (char)v; return p; }
extern "C" void *memcpy(void *p, const void *q, __SIZE_TYPE__ n) { for (__SIZE_TYPE__ i = 0; i < n; ++i) ((volatile char *)p)[i] = ((const char *)q)[i]; return p; }
static TVKPick picked;
extern "C" __declspec(dllexport) void pickReset() { picked = TVKPick(); }
extern "C" __declspec(dllexport) unsigned pick(const unsigned *id, const unsigned long long *hash, unsigned n) {
    return tvkPick(&picked, id, hash, n);
}
extern "C" __declspec(dllexport) int frame(unsigned f, const unsigned long long *v) {
    return !tvkFrameProblem(f, v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8]);
}
''')
        run("clang", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-Wall", "-Werror", "-I", ROOT, "-c", "g.cpp", "-o", "g.obj")
        run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:g.dll", "g.obj")
        cls.dll = c.CDLL(str(Path(tmp.name, "g.dll")))
        cls.addClassCleanup(_ctypes.FreeLibrary, cls.dll._handle)
        cls.dll.gate.argtypes = [c.c_int]*6 + [c.c_char_p]
        cls.dll.probe.argtypes = [c.c_char_p, c.c_int]

    def pick(self, **pictures):
        """Pictures as p2=hash: number 2 whose sampled points hash to that value."""
        n = len(pictures)
        ids = (c.c_uint*n)(*[int(k[1:]) for k in pictures])
        return self.dll.pick(ids, (c.c_ulonglong*n)(*pictures.values()), n)

    def layer(self, box, parts, size, screen=(16, 10), extra=0):
        """Puts a surface of numbered points on an empty screen. Returns the count and the screen's rows."""
        raw = struct.pack("<I4h", len(parts) + extra, *box) + b"".join(struct.pack("<4h", *p) for p in parts)
        (w, h), (sw, sh) = size, screen
        out = (c.c_uint*(sw*sh))()
        n = self.dll.layer(raw, c.c_ulonglong(len(raw)), (c.c_uint*(w*h))(*range(1, w*h + 1)), w, h, out, sw, sh)
        return n, [list(out[y*sw:(y + 1)*sw]) for y in range(sh)]

    def test_a_repeating_refusal_is_logged_at_each_tenfold_count(self):
        import ctypes
        commands, times = (ctypes.c_uint * 2)(), (ctypes.c_uint * 2)()
        ask = lambda cmd: self.dll.refused(commands, times, 2, cmd)
        self.assertEqual([n for n in (ask(0x925) for _ in range(1000)) if n], [1, 10, 100, 1000])
        self.assertEqual([ask(0x2001), ask(0x3), ask(0)], [1, 0, 0])

    def test_a_small_surface_lands_at_its_place_and_nowhere_else(self):
        n, rows = self.layer((3, 2, 4, 3), [(3, 2, 4, 3)], (6, 5))  # its buffer may be larger than its box
        self.assertEqual(n, 12)
        self.assertEqual([r[3:7] for r in rows[2:5]], [[1, 2, 3, 4], [7, 8, 9, 10], [13, 14, 15, 16]])
        self.assertEqual(sum(v != 0 for r in rows for v in r), 12)

    def test_only_the_visible_parts_of_a_covered_surface_are_shown(self):
        n, rows = self.layer((3, 2, 4, 3), [(3, 2, 4, 1), (3, 4, 1, 1)], (4, 3))
        self.assertEqual((n, rows[2][3:7], rows[3][3:7], rows[4][3:7]), (5, [1, 2, 3, 4], [0]*4, [9, 0, 0, 0]))

    def test_a_surface_over_the_edge_is_cut_and_never_writes_outside(self):
        for box in ((-2, -1, 6, 4), (13, 8, 6, 4), (30, 30, 6, 4), (-30, 0, 6, 4), (32767, 32767, 6, 4), (0, 0, 32767, 32767)):
            n, _ = self.layer(box, [box, (-32768, -32768, 32767, 32767), (0, 0, 32767, 32767)], (6, 4))
            self.assertGreaterEqual(n, 0, box)

    def test_an_empty_surface_paints_nothing_and_a_broken_region_is_refused(self):
        self.assertEqual(self.layer((0, 0, 1, 1), [(0, 0, 1, 1)], (4, 4))[0], 0)
        self.assertEqual(self.layer((0, 0, 4, 4), [], (4, 4))[0], 0)
        self.assertEqual(self.layer((0, 0, 4, 4), [(0, 0, 4, 4)], (4, 4), extra=1)[0], -1)
        self.assertEqual(self.layer((0, 0, 4, 4), [(0, 0, 1, 1)]*65, (4, 4))[0], -1)

    def test_a_copy_that_meets_the_panel_reading_is_counted_as_torn(self):
        def torn(*pairs):
            n = len(pairs)
            return self.dll.scanTorn((c.c_uint*n)(*[p[0] for p in pairs]), (c.c_uint*n)(*[p[1] for p in pairs]), n)
        self.assertEqual(torn((0, 690), (200, 740), (400, 790), (600, 810), (700, 4), (799, 30)), 0)  # starts at the right moment
        self.assertEqual(torn((0, 200), (200, 250), (400, 300), (799, 400)), 401)                     # overtakes the panel
        self.assertEqual(torn((300, 100), (320, 310), (340, 330), (345, 350)), 346)                   # the panel overtakes a slow copy
        self.assertEqual(torn((0, 820), (200, 5), (400, 50)), 0)                                      # starts between two pictures

    def test_a_copy_that_may_start_never_crosses_the_line_the_panel_reads(self):
        total, end = 823, 14
        for lines in (125, 190, 300, 600):  # raster lines the panel reads while 800 rows are copied; the kext measures 190
            for first, last in ((0, 799), (0, 23), (100, 700), (776, 799), (400, 400)):
                for line in range(total):
                    row = self.dll.beamRow(line, end, total)
                    if not self.dll.beamClear(row, first, last):
                        continue
                    # one refresh starts at row 0: the part above the beam now belongs to the next one
                    tail = {(y - row) > (y - first) * lines / 800 for y in range(max(first, row), last + 1)}
                    head = {(y + total - row) > (y - first) * lines / 800 for y in range(first, min(last + 1, row))}
                    self.assertLessEqual(len(tail), 1, (lines, first, last, line))
                    self.assertLessEqual(head, {True}, (lines, first, last, line))

    def test_the_first_visible_line_is_row_zero(self):
        self.assertEqual([self.dll.beamRow(l, 14, 823) for l in (15, 814, 815, 0, 14)], [0, 799, 800, 808, 822])

    def test_a_new_frame_never_lands_on_the_newest_one_or_the_one_being_read(self):
        for latest in range(-1, 3):
            for reading in range(-1, 3):
                to = self.dll.spare(latest, reading)
                self.assertIn(to, range(3))
                self.assertNotIn(to, (latest, reading))

    def test_display_follows_the_desktop_when_the_login_picture_stops_changing(self):
        self.dll.pickReset()
        self.assertEqual(self.pick(p2=1), 2)
        self.assertEqual(self.pick(p2=2, p4=1), 2)
        self.assertEqual([self.pick(p2=2, p4=i) for i in (2, 3, 4, 5)], [2, 2, 4, 4])

    def test_a_screenshot_never_takes_the_display(self):
        self.dll.pickReset()
        self.pick(p2=1)
        self.assertEqual({self.pick(p2=1, p3=7) for _ in range(50)}, {2})

    def test_a_changing_picture_keeps_the_display_beside_another_changing_one(self):
        self.dll.pickReset()
        self.assertEqual({self.pick(p2=i, p3=i+1) for i in range(50)}, {2})

    def test_a_picture_that_disappears_is_replaced_and_no_picture_gives_zero(self):
        self.dll.pickReset()
        self.pick(p5=1)
        self.assertEqual(self.pick(p3=1, p4=1), 0)
        self.assertEqual(self.pick(p3=1, p4=2), 4)
        self.assertEqual(self.pick(), 0)

    def test_a_new_empty_picture_is_not_shown_before_it_is_drawn(self):
        self.dll.pickReset()
        self.pick(p2=1)
        self.pick()
        self.assertEqual([self.pick(p7=0), self.pick(p7=0), self.pick(p7=5)], [0, 0, 7])

    def test_link_question_gets_the_panel_size_and_other_screens_are_refused(self):
        seen = (c.c_uint*4)()
        self.assertEqual(self.dll.link(1280, 800, 0, seen), 1)
        self.assertEqual(list(seen), [1280, 800, 1440*823*60, 1])
        self.assertEqual(self.dll.link(1280, 800, 1, seen), -1)
        self.assertEqual(self.dll.link(0, 0, 0, seen), -2)

    def test_each_parent_size_mismatch_blocks_start_and_logs_both_sizes(self):
        self.assertEqual(self.dll.checkParents(-1), 1)
        for slot in range(10):
            self.assertEqual(self.dll.checkParents(slot), 0, slot)

    def test_off_wins_and_only_one_enables_each_stage(self):
        for e in (-1, 0, 1, 2):
            for m in (-1, 0, 1, 2):
                for off in (0, 1, 2):
                    want = 0 if off or e != 1 else 1 + (m == 1)
                    self.assertEqual(self.dll.gate(e,m,off,21,6,0,b"21H1320"), want)

    def test_other_kernels_and_other_or_unknown_monterey_builds_are_refused(self):
        for build in (b"21H132", b"21H13200", b"21H1222", None):
            self.assertFalse(self.dll.gate(1,1,0,21,6,0,build))
        for v in [(22,6,0),(21,5,0),(21,6,1)]:
            self.assertFalse(self.dll.gate(1,1,0,*v,b"21H1320"))

    def test_window_server_needs_the_switch_and_nothing_else_uses_it(self):
        self.assertFalse(self.dll.probe(b"WindowServer", 0))
        self.assertTrue(self.dll.probe(b"WindowServer", 1))
        self.assertFalse(self.dll.probe(b"WindowServer2", 1))
        self.assertFalse(self.dll.probe(b"Finder", 1))

    def test_the_screen_path_is_off_unless_asked_for_and_the_pipe_sizes_match(self):
        for mode in (0, 1, 2):
            for arg in (-1, 0, 1, 2, 3):
                for ok in (0, 1):
                    want = arg if mode and ok and arg in (1, 2) else 0
                    self.assertEqual(self.dll.pipe(mode, arg, ok), want, (mode, arg, ok))
        self.assertTrue(self.dll.checkPipeParents(-1))
        for slot in range(10, 17):
            self.assertFalse(self.dll.checkPipeParents(slot), slot)

    def test_exact_rows_skip_repeats_keep_padding_and_stop_on_failed_reads(self):
        src = (c.c_ubyte * 96)(*range(96))
        dst = (c.c_ubyte * 72)(*([255]*72))
        cache = (c.c_ubyte * 64)()
        def copy(valid=1, fail=-1):
            return self.dll.rows(src, dst, cache, valid, fail)
        self.assertEqual(copy(0), 3)
        self.assertEqual(copy(), 0)
        src[16] ^= 1  # padding
        self.assertEqual(copy(), 0)
        src[47] ^= 1  # last visible byte of the middle row
        self.assertEqual(copy(), 1)
        for y in range(3):
            self.assertEqual(dst[y*24:y*24+16], src[y*32:y*32+16])
            self.assertEqual(dst[y*24+16:y*24+24], [255]*8)
        src[64] ^= 1
        self.assertEqual(copy(1, 2), -1)
        self.assertNotEqual(dst[48], src[64])
        self.assertEqual(copy(0), 3)
        self.assertEqual(dst[48], src[64])

    def test_a_frame_is_copied_only_when_it_fits_the_screen_exactly(self):
        def fits(fmt=0x42475241, **change):
            v = dict(w=1280, h=800, pitch=5120, bytes=4096000, dw=1280, dh=800,
                     dpitch=5120, dbits=32, dbytes=4096000)
            v.update(change)
            return self.dll.frame(fmt, (c.c_ulonglong*9)(*v.values()))
        self.assertTrue(fits())
        self.assertTrue(fits(bytes=799*5120 + 5120))
        self.assertFalse(fits(0x52476841))  # half float
        for change in (dict(dbits=30), dict(w=1279), dict(h=801), dict(w=0, dw=0),
                       dict(pitch=5116), dict(dpitch=5116), dict(bytes=4095999),
                       dict(dbytes=4095999), dict(pitch=1 << 40)):
            self.assertFalse(fits(**change), change)

    def test_firefox_requires_an_explicit_share_property_and_helpers_stay_out(self):
        self.assertFalse(self.dll.shareProbe(b"firefox",0))
        self.assertTrue(self.dll.shareProbe(b"firefox",1))
        self.assertFalse(self.dll.shareProbe(b"patina",0))
        self.assertTrue(self.dll.shareProbe(b"patina",1))
        for name in (b"Patina",b"patin",b"patina2"):
            self.assertFalse(self.dll.shareProbe(name,1))
        for name in (b"plugin-container",b"Firefox",b"firefox-helper",b"WindowServer"):
            self.assertFalse(self.dll.shareProbe(name,1))

    def test_only_our_own_program_names_are_accepted(self):
        self.assertTrue(self.dll.probe(b"tvkaccelprobe", 0))
        self.assertTrue(self.dll.probe(b"tvk-metal-cube", 0))
        for name in (None,b"",b"tvkaccelprob",b"tvkaccelprobe2",b"WindowServer",b"TVKAccelProbe",b"tvkprobe",b"tvk-metal-",b"tvk-metal"):
            self.assertFalse(self.dll.probe(name, 0))


if __name__ == "__main__":
    unittest.main()

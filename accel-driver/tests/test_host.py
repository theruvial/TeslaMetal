"""Exercise production gates offline with PC clang, without an SDK."""
import _ctypes
import ctypes as c
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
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

    def test_device_control_checks_the_parent_size_before_making_one(self):
        start = body("kext/Agdc.cpp", "bool tvkStartDeviceControl")
        self.assertLess(start.index("getClassSize"), start.index("OSTypeAlloc"))
        ask = body("kext/TVKAccel.cpp", "IOReturn connectScreen()")
        self.assertIn("tvkStartDeviceControl(card, tvkScreen)", ask)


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
extern "C" __declspec(dllexport) int probe(const char *s, int d) { return tvkProbe(s, d); }
extern "C" __declspec(dllexport) int pipe(int m, int a, int ok) { return tvkPipe((TVKMode)m, a, ok); }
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

    def test_only_our_own_program_names_are_accepted(self):
        self.assertTrue(self.dll.probe(b"tvkaccelprobe", 0))
        self.assertTrue(self.dll.probe(b"tvk-metal-cube", 0))
        for name in (None,b"",b"tvkaccelprob",b"tvkaccelprobe2",b"WindowServer",b"TVKAccelProbe",b"tvkprobe",b"tvk-metal-",b"tvk-metal"):
            self.assertFalse(self.dll.probe(name, 0))


if __name__ == "__main__":
    unittest.main()

"""The start log's bookkeeping (kext/Start.h) on the PC, and that no line of it can lock or sleep."""
import _ctypes
import ctypes as c
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tests"))
from test_host import tool

SECOND = 1_000_000_000
SOURCE = '''
#include "kext/Start.h"
static TVKStart s;
static unsigned long long site[4];
#define EXPORT extern "C" __declspec(dllexport)
EXPORT void reset() { s = TVKStart(); for (auto &x : site) x = 0; }
EXPORT void on() { tvkStartOn(&s); }
EXPORT int saw(unsigned long long now, int pid) { return tvkStartNew(&s, now, pid); }
EXPORT int may(unsigned long long now, unsigned at, unsigned most, unsigned *out) {
    return tvkStartMay(&s, now, &site[at], most, &out[0], &out[1], &out[2]);
}
'''


class StartLog(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(dir=ROOT, ignore_cleanup_errors=True)
        cls.addClassCleanup(tmp.cleanup)
        Path(tmp.name, "s.cpp").write_text(SOURCE)
        def run(name, *args):
            subprocess.run([tool(name), *args], check=True, cwd=tmp.name, env=dict(os.environ, TEMP=tmp.name, TMP=tmp.name))
        run("clang", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-fno-builtin", "-O1", "-Wall", "-Werror",
            "-I", ROOT, "-c", "s.cpp", "-o", "s.obj")
        Path(tmp.name, "m.c").write_text("void *memset(void *p, int v, unsigned long long n) {"
                                         " for (volatile char *q = p; n--;) *q++ = (char)v; return p; }")
        run("clang", "-ffreestanding", "-fno-builtin", "-c", "m.c", "-o", "m.obj")
        run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:s.dll", "s.obj", "m.obj")
        cls.dll = c.CDLL(str(Path(tmp.name, "s.dll")))
        cls.addClassCleanup(_ctypes.FreeLibrary, cls.dll._handle)
        for name in ("saw", "may"):
            getattr(cls.dll, name).argtypes = [c.c_ulonglong] + ([c.c_int] if name == "saw" else
                                                                 [c.c_uint, c.c_uint, c.POINTER(c.c_uint)])

    def setUp(self):
        self.dll.reset()

    def line(self, now, site=0, most=8):
        out = (c.c_uint*3)()
        return tuple(out) if self.dll.may(now, site, most, out) else None

    def test_nothing_is_logged_until_a_window_server_is_seen(self):
        self.dll.on()
        self.assertIsNone(self.line(SECOND))

    def test_a_start_that_was_not_switched_on_is_counted_and_silent(self):
        self.assertEqual(self.dll.saw(SECOND, 88), 1)
        self.assertIsNone(self.line(SECOND))

    def test_lines_are_numbered_and_timed_from_the_start_and_end_after_twenty_seconds(self):
        self.dll.on()
        self.dll.saw(5*SECOND, 88)
        self.assertEqual(self.line(5*SECOND + 3_500_000), (1, 1, 3))
        self.assertEqual(self.line(24*SECOND + 500_000, 1), (1, 2, 19000))
        self.assertIsNone(self.line(26*SECOND, 2))
        self.assertIsNone(self.line(6*SECOND, 3), "closed for good")

    def test_each_place_and_each_start_have_a_cap(self):
        self.dll.on()
        self.dll.saw(SECOND, 88)
        self.assertEqual(sum(self.line(SECOND, 0, 3) is not None for _ in range(10)), 3)
        self.assertEqual(sum(self.line(SECOND, 1, 1000) is not None for _ in range(1000)), 297)

    def test_a_new_window_server_starts_the_count_again_and_an_old_one_does_not(self):
        self.dll.on()
        self.dll.saw(SECOND, 88)
        for _ in range(3):
            self.line(SECOND, 0, 3)
        self.assertEqual(self.dll.saw(2*SECOND, 88), 0)
        self.assertEqual(self.dll.saw(3*SECOND, 99), 1)
        self.assertEqual(self.dll.saw(4*SECOND, 88), 0, "the dying one's last calls")
        self.assertEqual(self.line(3*SECOND, 0, 3), (2, 1, 0))

    def test_only_eight_starts_are_ever_logged(self):
        self.dll.on()
        for n in range(12):
            self.dll.saw((n + 1)*SECOND, 100 + n)
            self.assertEqual(self.line((n + 1)*SECOND, 0) is not None, n < 8, n)

    def test_a_log_line_takes_no_lock_and_never_sleeps(self):
        header = (ROOT/"kext/Start.h").read_text()
        glue = (ROOT/"kext/Start.cpp").read_text()
        line = glue[glue.index("bool tvkStartLine("):]
        for word in ("IOLock", "IOSleep"):
            self.assertNotIn(word, header + line)

    def test_the_log_is_off_unless_the_boot_argument_asks(self):
        glue = (ROOT/"kext/Start.cpp").read_text()
        self.assertEqual(glue.count("tvkStartOn("), 1)
        self.assertIn('PE_parse_boot_argn("tvkstartlog"', glue)

"""tvkboot=1 on the PC: the decisions (kext/TVKBoot.h) and the real steps (kext/Direct.inc) against a simulated kernel."""
import _ctypes
import ctypes as c
import fnmatch
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tests"))
from test_host import body, tool

NONE, SCRIPT, DIRECT, FELL_BACK = range(4)
CONNECTED = "connect beam pointer+ "


class Console(c.Structure):
    _fields_ = [(n, c.c_ulonglong) for n in "base width height row depth".split()] + [
        ("bar", c.c_ulonglong*2), ("length", c.c_ulonglong*2)]


class Boot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(dir=ROOT, ignore_cleanup_errors=True)
        cls.addClassCleanup(tmp.cleanup)
        def run(name, *args):
            subprocess.run([tool(name), *args], check=True, cwd=tmp.name, env=dict(os.environ, TEMP=tmp.name, TMP=tmp.name))
        run("clang", "-std=c++14", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-fno-builtin", "-fno-threadsafe-statics",
            "-O1", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
            "-I", ROOT, "-I", ROOT/"kext", "-c", ROOT/"tests/boot.cpp", "-o", "b.obj")
        run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:b.dll", "b.obj")
        cls.dll = c.CDLL(str(Path(tmp.name, "b.dll")))
        cls.addClassCleanup(_ctypes.FreeLibrary, cls.dll._handle)
        cls.dll.log.restype = cls.dll.said_.restype = c.c_char_p

    def boot(self, boot=1, script=0, off=0, bad=-1, fb=0, gpu=0, asked=0, pipes=1, answer=0, screen=1, run=True, metal=1, pipe=2, word=True):
        self.dll.reset(boot, script, off, bad)
        self.dll.world(fb, gpu, asked, pipes, answer, screen)
        started = self.dll.begin(metal, pipe)
        if word:
            self.dll.rules()
        if run:
            self.dll.thread()
        return started

    def log(self):
        return self.dll.log().decode()

    def word(self):
        return self.dll.said_().decode()

    # ---- which way ----
    def test_the_kill_switch_beats_the_script_and_the_script_beats_the_direct_start(self):
        for boot, script, off, bad, want in [
                (0, 0, 0, 0, NONE), (0, 1, 0, 0, NONE), (2, 0, 0, 0, NONE), (1, 0, 1, 0, NONE), (1, 1, 1, 0, NONE),
                (1, 0, 2, 0, NONE), (1, 1, 0, 0, SCRIPT), (1, 1, 0, 9, SCRIPT), (1, 0, 0, 0, DIRECT), (1, 0, 0, 1, DIRECT),
                (1, 0, 0, 2, FELL_BACK), (1, 0, 0, 255, FELL_BACK)]:
            self.assertEqual(self.dll.way(boot, script, off, bad), want, (boot, script, off, bad))

    def test_without_the_boot_argument_nothing_is_read_written_published_or_started(self):
        for boot, off in ((0, 0), (0, 1), (1, 1), (2, 0)):
            self.assertFalse(self.boot(boot=boot, off=off))
            before = self.dll.ms()
            self.assertEqual(self.dll.server(88), 0)
            self.assertEqual((self.log(), self.word(), self.dll.ms(), self.dll.noSleep()), ("", "", before, 0))
            self.dll.byHand(1)
            for pid in range(100, 110):
                self.assertEqual(self.dll.server(pid), 1, "the script's way has no counter in the kernel")
            self.dll.wait(100)
            self.assertEqual(self.log(), "")

    def test_the_script_way_only_says_so(self):
        self.assertFalse(self.boot(script=1))
        self.assertEqual((self.log(), self.word()), ("", "script"))

    # ---- connecting ----
    def test_the_count_is_raised_and_synced_before_the_screen_is_touched(self):
        self.assertTrue(self.boot())
        log = self.log()
        self.assertLess(log.index("bad=1 sync"), log.index("connect"))
        self.assertTrue(log.endswith(CONNECTED), log)
        self.assertEqual((self.word(), self.dll.count(), self.dll.server(88)), ("direct", 1, 1))
        self.assertTrue(self.dll.noSleep())
        self.assertNotIn("FOREIGN", log)

    def test_a_framebuffer_or_a_gpu_that_comes_late_is_waited_for(self):
        self.boot(fb=4, gpu=6)
        self.assertEqual(self.word(), "direct")
        self.assertGreaterEqual(self.dll.ms(), 6000)

    def test_the_card_is_probed_by_iographics_first_and_a_probe_that_never_comes_costs_one_second(self):
        self.boot(asked=-1)
        self.assertEqual(self.word(), "direct")
        self.assertEqual(self.dll.ms(), 2000)

    def test_every_failure_leaves_the_desktop_off_and_says_why(self):
        for change, why in [(dict(fb=-1), "framebuffer"), (dict(gpu=-1), "TVKGPU"), (dict(pipes=0), "display pipe"),
                            (dict(pipes=2), "display pipe"), (dict(answer=1), "display machine"), (dict(screen=0), "tvkscreen=1"),
                            (dict(metal=0), "tvkaccelmetal=1"), (dict(pipe=1), "tvkaccelpipe=2"), (dict(bad=2), "bad")]:
            self.boot(**change)
            self.assertRegex(self.word(), "^fell back: .*" + why + ".*, desktop off$")
            self.assertEqual(self.dll.server(88), 0, change)
            if set(change) & {"fb", "gpu", "screen", "metal", "pipe", "bad"}:
                self.assertNotIn("connect", self.log())

    def test_window_server_waits_until_the_screen_is_there(self):
        self.boot(run=False)
        self.dll.threadAfter(3)
        self.assertEqual(self.dll.server(88), 1)
        self.assertGreaterEqual(self.dll.ms(), 4000)

    def test_window_server_waits_six_seconds_at_most_and_a_late_screen_stays_off(self):
        self.boot(run=False)
        self.assertEqual(self.dll.server(88), 0)
        self.assertNotIn("HUNG", self.log())
        self.assertLess(self.dll.ms(), 7100)
        self.dll.thread()
        self.assertNotIn("connect", self.log())
        self.assertRegex(self.word(), "^fell back: .*desktop off$")
        self.assertEqual(self.dll.server(99), 0)

    def test_stopping_the_driver_ends_the_thread_before_it_touches_the_screen(self):
        self.boot(run=False)
        self.dll.stopping()
        self.dll.thread()
        self.assertNotIn("connect", self.log())

    # ---- the word of /etc/rc.server ----
    def test_the_desktop_goes_on_with_the_word_first_or_the_connection_first(self):
        self.boot(run=False)
        self.assertEqual(self.word(), "connecting, desktop off")
        self.dll.thread()
        self.assertEqual((self.word(), self.dll.server(88)), ("direct", 1))
        self.boot(word=False)
        self.assertEqual(self.word(), "connected, waiting for the sandbox line, desktop off")
        self.assertEqual(self.dll.rules(), 0)
        self.assertEqual((self.word(), self.dll.server(88)), ("direct", 1))

    def test_a_window_server_that_comes_before_the_word_is_refused_at_once_and_the_start_is_not_counted(self):
        for run in (True, False):
            self.boot(word=False, run=run, bad=1)
            before = self.dll.ms()
            self.assertEqual(self.dll.server(88), 0)
            self.assertEqual((self.dll.ms(), self.word()), (before, "fell back: no sandbox line, desktop off"))
            self.assertNotEqual(self.dll.rules(), 0, "too late to be of use")
            self.dll.thread()
            self.dll.wait(1)
            self.assertEqual((self.dll.count(), self.word()), (1, "fell back: no sandbox line, desktop off"))
            self.assertEqual(self.dll.server(99), 0)
            self.assertEqual("pointer- " in self.log(), run)

    def test_a_missing_word_never_wipes_a_count_that_was_not_raised(self):
        self.boot(word=False, screen=0, run=False, bad=1)
        self.dll.server(88)
        self.dll.thread()
        self.assertEqual((self.dll.count(), "bad=" in self.log()), (1, False))

    def test_the_word_is_refused_without_tvkboot_with_the_script_and_after_a_fallback(self):
        for change in (dict(boot=0), dict(script=1), dict(bad=2), dict(fb=-1)):
            self.boot(word=False, **change)
            before = self.word()
            self.assertNotEqual(self.dll.rules(), 0, change)
            self.assertEqual((self.word(), self.dll.server(88)), (before, 0))

    def test_the_word_given_twice_does_not_bring_back_what_the_loop_switched_off(self):
        self.boot()
        self.assertEqual(self.dll.rules(), 0)
        for pid in range(1, 5):
            self.dll.server(pid)
        self.dll.rules()
        self.assertEqual((self.dll.server(9), self.word()), (0, "fell back: WindowServer kept restarting, desktop off"))

    def test_only_root_can_give_the_word(self):
        ask = body("kext/TVKAccel.cpp", "IOReturn setProperties(OSObject *props) override")
        self.assertLess(ask.index("kIOClientPrivilegeAdministrator"), ask.index("bootRules()"))

    # ---- the way back within a boot ----
    def test_the_fourth_window_server_within_two_minutes_switches_the_desktop_off(self):
        self.boot()
        for pid in (88, 99, 88, 110, 99):
            self.assertEqual(self.dll.server(pid), 1)
            self.dll.wait(10)
        self.assertEqual(self.dll.server(121), 0)
        self.assertEqual(self.word(), "fell back: WindowServer kept restarting, desktop off")
        self.assertTrue(self.log().endswith("presentoff pointer- "))

    def test_after_that_root_can_switch_it_on_again_by_hand(self):
        self.boot()
        for pid in range(1, 5):
            self.dll.server(pid)
        self.dll.byHand(1)
        for pid in range(10, 20):
            self.assertEqual(self.dll.server(pid), 1)

    def test_restarts_that_are_far_apart_are_no_loop(self):
        self.boot()
        for pid in range(1, 12):
            self.assertEqual(self.dll.server(pid), 1)
            self.dll.wait(41)

    # ---- the way back across boots ----
    def test_a_minute_with_one_window_server_makes_a_good_start_and_syncs_once_more_later(self):
        self.boot(bad=1)
        self.assertEqual(self.dll.count(), 2)
        self.dll.server(88)
        self.dll.wait(59)
        self.assertEqual(self.dll.count(), 2)
        self.dll.wait(3)
        self.assertEqual(self.dll.count(), 0)
        self.assertEqual(self.log().count("bad=0"), 1)
        self.dll.wait(17*60)
        self.assertEqual(self.log().count("bad=0"), 2)

    def test_a_good_start_needs_the_newest_window_server_and_the_whole_minute(self):
        self.assertEqual([self.dll.goodAt(*v) for v in ((88, 59), (88, 60), (99, 60), (0, 60))], [0, 1, 0, 0])

    def test_a_window_server_that_dies_or_is_replaced_within_the_minute_is_no_good_start(self):
        self.boot()
        self.dll.server(88)
        self.dll.dies(88)
        self.dll.wait(70)
        self.assertEqual(self.dll.count(), 1)
        self.boot()
        self.dll.server(88)
        self.dll.wait(50)
        self.dll.server(99)
        self.dll.wait(30)
        self.assertEqual(self.dll.count(), 1)
        self.dll.wait(40)
        self.assertEqual(self.dll.count(), 0, "the new one has had its own minute")

    def test_two_bad_starts_in_a_row_end_the_direct_start_until_the_variable_is_deleted(self):
        bad, words = -1, []
        for _ in range(4):
            self.boot(bad=bad)
            words.append(self.word())
            bad = self.dll.count()
        self.assertEqual(words[:2], ["direct"]*2)
        self.assertEqual(words[2:], ["fell back: the last starts were bad, desktop off"]*2)
        self.assertEqual(bad, 2)
        self.boot(bad=-1)
        self.assertEqual(self.word(), "direct")

    def test_the_kext_that_asks_second_gets_the_answer_the_first_one_got(self):
        self.boot(bad=1)
        self.assertEqual(self.dll.count(), 2)
        self.assertEqual(self.dll.decide(), DIRECT)
        self.boot(bad=2)
        self.dll.raised(0)
        self.assertEqual(self.dll.decide(), FELL_BACK)

    def test_an_nvram_that_keeps_nothing_is_reported_and_does_not_stop_the_start(self):
        for gone, deaf in ((1, 0), (0, 1)):
            self.dll.reset(1, 0, 0, -1)
            self.dll.nvramIs(gone, deaf)
            self.dll.begin(1, 2)
            self.dll.rules()
            self.dll.thread()
            self.assertIn("uncounted", self.log())
            self.assertEqual(self.word(), "direct")

    def test_only_one_byte_is_a_count_and_it_never_wraps(self):
        self.assertEqual([self.dll.readBad(b, len(b)) for b in (b"\1", b"\7", b"", b"\1\1")], [1, 7, 0, 0])
        self.assertEqual([getattr(self.dll, "raise")(n) for n in (0, 1, 254, 255)], [1, 2, 255, 255])

    def test_stopping_leaves_no_boot_timer_and_a_cancelled_one_writes_no_count(self):
        self.boot(bad=1)
        self.dll.server(88) # arms the one-minute clock
        self.assertEqual(self.dll.stopTimers(), 1)
        self.dll.wait(100)
        self.assertEqual(self.dll.count(), 2)
        self.boot()
        self.dll.server(88)
        self.dll.wait(61) # the clock ran and armed the later sync
        self.assertEqual(self.dll.stopTimers(), 1)
        self.dll.wait(17*60)
        self.assertEqual(self.log().count("bad=0"), 1)
        self.boot(word=False, run=False, bad=1)
        self.dll.server(88)
        self.dll.thread() # takes the count back itself, not through the timer
        self.assertEqual(self.dll.stopTimers(), 1)
        self.boot(word=False, bad=1)
        self.dll.server(88) # the timer takes it back
        self.dll.wait(1)
        self.assertEqual((self.dll.count(), self.dll.stopTimers()), (1, 1))

    # ---- what the PC can only read ----
    def test_start_prepares_before_the_service_is_registered_and_window_server_waits_before_it_is_judged(self):
        boot = body("kext/TVKAccel.cpp", "bool start(IOService *provider) override")
        self.assertLess(boot.index("bootPrepare("), boot.index("registerService()"))
        self.assertLess(boot.index("registerService()"), boot.index("bootBegin()"))
        ask = body("kext/TVKAccel.cpp", "IOReturn newUserClient(")
        self.assertLess(ask.index("bootWait()"), ask.index("tvkProbe("))

    def test_only_our_own_variable_and_the_sync_key_are_ever_written_to_nvram(self):
        text = (ROOT/"kext/Direct.inc").read_text() + (ROOT/"kext/TVKBootWay.h").read_text()
        self.assertEqual(sorted(re.findall(r"nvram->setProperty\(([^,]+),", text)), ['"IONVRAM-SYNCNOW-PROPERTY"', "TVK_BAD_NAME"])
        self.assertNotIn("removeProperty", text)

    def test_the_start_script_can_tell_a_good_start_from_every_other_word(self):
        # The patterns of verdict() in tvk-lib.sh, which counts a match as a bad start.
        bad = ["", "0", "0x0", "No", "false", "*[Ff]ail*", "*[Rr]efus*", "*off*"]
        text = (ROOT/"kext/Direct.inc").read_text()
        words = re.findall(r'setProperty\("TVKBoot", "([^"]+)"\)', text) + [re.search(r'"(fell back: [^"]+)"', text[text.index("snprintf"):])[1]]
        good = [w for w in words if not any(fnmatch.fnmatchcase(w, p) for p in bad)]
        self.assertEqual(sorted(good), ["direct", "script"])

"""The brightness helper (tools/tvk-bright.c), run whole on the PC against stand-ins for the Mac's calls."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
CC = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin")) / "clang.exe"
# One stand-in header under every name the helper includes. The panel's level is `panel`; DisplayServices is there unless
# TVK_NO_PRIVATE is set. Each set is printed, and waiting for the stop signal changes the level as a key press would.
STANDINS = r'''
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned io_iterator_t, io_service_t, CGDirectDisplayID;
typedef int IOReturn, sigset_t;
#define kIOReturnSuccess 0
#define kIODisplayBrightnessKey "brightness"
#define CFSTR(x) x
#define RTLD_LAZY 1
#define SIGTERM 15
#define SIGINT 2
#define SIG_BLOCK 0
static float panel = 0.714f;
static int left;
static int IOServiceGetMatchingServices(int a, int b, io_iterator_t *it) { *it = 1; left = 1; return 0; }
static int IOServiceMatching(const char *n) { return 0; }
static io_service_t IOIteratorNext(io_iterator_t it) { return left-- > 0 ? 2 : 0; }
static void IOObjectRelease(unsigned o) {}
static IOReturn IODisplaySetFloatParameter(io_service_t s, int o, const char *k, float v) { panel = v; printf("public %.4f\n", v); return 0; }
static IOReturn IODisplayGetFloatParameter(io_service_t s, int o, const char *k, float *v) { *v = panel; return 0; }
static CGDirectDisplayID CGMainDisplayID(void) { return 1; }
// macOS's slider shows half of the panel's value here, so mixing the two scales is caught.
static int private_set(CGDirectDisplayID d, float v) { panel = v * 2; printf("private %.4f\n", v); return 0; }
static int private_get(CGDirectDisplayID d, float *v) { *v = panel / 2; return 0; }
static void *dlopen(const char *p, int f) { return getenv("TVK_NO_PRIVATE") ? 0 : (void *)1; }
static void *dlsym(void *h, const char *n) { return strstr(n, "Get") ? (void *)private_get : (void *)private_set; }
// Looks after the start are five seconds apart: a drag passes 0.9, stops at 0.25, and then the session breaks and reads full.
static int looks;
static unsigned sleep(unsigned s) {
    static int started;
    if (s == 5 && started++) {
        ++looks;
        if (looks == 1) panel = 0.9f;
        if (looks == 2) panel = 0.25f;
        if (looks == 5) panel = 1;
        if (looks == 6) { fflush(stdout); exit(0); } // killed without warning
    }
    return 0;
}
static int replace(const char *a, const char *b) { remove(b); return rename(a, b); }
'''
HEADERS = ("CoreGraphics/CoreGraphics.h", "IOKit/graphics/IOGraphicsLib.h", "dlfcn.h", "unistd.h")


class Bright(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        top = Path(cls.tmp.name)
        for name in HEADERS:
            (top / name).parent.mkdir(parents=True, exist_ok=True)
            (top / name).write_text('#include "standins.h"\n')
        (top / "standins.h").write_text(STANDINS)
        cls.exe = top / "bright.exe"
        # Windows' rename does not replace a file; macOS's does.
        source = (ROOT / "tools/tvk-bright.c").read_text().replace("rename(next, path)", "replace(next, path)")
        (top / "helper.c").write_text(source)
        subprocess.run([str(CC), "-D_CRT_SECURE_NO_WARNINGS", "-I", str(top), "-I", str(ROOT / "tools"),
                        str(top / "helper.c"), "-o", str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_helper(self, saved, **more):
        with tempfile.TemporaryDirectory() as home:
            prefs = Path(home) / "Library/Preferences"
            prefs.mkdir(parents=True)
            if saved is not None:
                (prefs / "tvk-brightness").write_text(saved)
            out = subprocess.run([str(self.exe)], env=dict(os.environ, HOME=home, **more), check=True,
                                 capture_output=True, text=True).stdout.split("\n")[0]
            return out, (prefs / "tvk-brightness").read_text()

    def test_the_saved_level_comes_back_and_a_settled_change_is_saved_without_a_clean_stop(self):
        self.assertEqual(self.run_helper("1.0000\n"), ("private 1.0000", "0.1250\n"))

    def test_with_nothing_saved_macos_is_told_the_level_the_panel_has(self):
        self.assertEqual(self.run_helper(None)[0], "private 0.3570")

    def test_without_the_private_call_the_public_one_is_used(self):
        self.assertEqual(self.run_helper("0.5000\n", TVK_NO_PRIVATE="1"), ("public 0.5000", "0.2500\n"))

    def test_a_dark_or_damaged_file_never_blanks_the_screen(self):
        self.assertEqual(self.run_helper("0.0000\n")[0], "private 0.0625")
        for odd in ("", "abc", "2.0", "nan", "0.5x"):
            self.assertEqual(self.run_helper(odd)[0], "private 0.3570", odd)

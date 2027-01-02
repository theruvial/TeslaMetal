"""Exercise the real platform and core without a Mac, SDK or GPU."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
CORE = HERE.parent / "core"
TESLA = HERE.parent / "backend"
BIN = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
SOURCES = [HERE / "tvk_platform_iokit.c", HERE / "tvk_iokit.c"]
FLAGS = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-DTVK_FAKE_IOKIT", "-DTVK_SHADOW_SELECTORS", "-I", CORE, "-I", TESLA]


class Backend(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=HERE)
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name)

    def check(self, *args):
        run = subprocess.run(args, cwd=self.tmp, env=dict(os.environ, TMP=str(self.tmp), TEMP=str(self.tmp)),
                             capture_output=True, text=True, timeout=45)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_backend_compiles_for_monterey_with_declaration_standins(self):
        self.check(BIN / "clang.exe", *FLAGS, "-target", "x86_64-apple-macos12", "-ffreestanding",
                   "-DTVK_SYNTAX_ONLY", "-fsyntax-only", *SOURCES)

    def native(self, *flags):
        exe = self.tmp / "checks.exe"
        names = re.findall(r"^TEST\((test_\w+)\)", (HERE / "checks.c").read_text(), re.M)
        self.assertTrue(names)
        (self.tmp / "scenarios.h").write_text("".join(f"RUN({name})\n" for name in names))
        self.check(BIN / "clang.exe", *FLAGS, *flags, "-O2", "-DTVK_TEST_ALLOC", "-I", self.tmp, *SOURCES,
                   CORE / "tvk_core.c", HERE / "checks.c", "-o", exe)
        for name in names:
            with self.subTest(name=name):
                self.check(exe, name)

    def test_requests_reach_the_real_core(self):
        self.native()

    def test_requests_also_pass_with_undefined_behavior_traps(self):
        self.native("-fsanitize=undefined", "-fsanitize-trap=all")


if __name__ == "__main__":
    unittest.main(verbosity=2)

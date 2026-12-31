"""kext/Colour.h against a stand-in screen: the table's layout, what is refused, the methods sent. No SDK or hardware."""
import _ctypes, ctypes, os, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def tools():
    return Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))


class Colour(unittest.TestCase):
    def test_macos_tables_become_chip_tables_and_the_off_state_is_the_firmwares(self):
        self.check("colour")

    def test_the_accelerator_writes_nothing_unless_the_chip_driver_allows_the_table(self):
        self.check("colour_kext")

    def check(self, name):
        with tempfile.TemporaryDirectory() as tmp:
            def run(tool, *args):
                subprocess.run([tools() / (tool + ".exe"), *args], cwd=tmp, check=True, env=dict(os.environ, TMP=tmp, TEMP=tmp))
            run("clang", "-O1", "-std=c++17", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror", "-fno-exceptions",
                "-fno-rtti", "-mno-stack-arg-probe", "-fno-threadsafe-statics", "-I", ROOT / "kext",
                "-c", ROOT / f"tests/{name}.cpp", "-o", "case.obj")
            run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:case.dll", "case.obj")
            dll = ctypes.CDLL(str(Path(tmp) / "case.dll"))
            line = dll.check()
            _ctypes.FreeLibrary(dll._handle)
            self.assertEqual(line, 0, f"failed in {name}.cpp at that line")


if __name__ == "__main__":
    unittest.main()

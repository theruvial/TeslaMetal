"""Host-only checks of TVKScreen against stand-ins. No SDK claims, hardware or network.

python -B screen/test.py [VULKAN_SOURCE_DIR]   CLANG_BIN overrides the compiler folder."""
import _ctypes
import ctypes
import os
import plistlib
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
vulkan = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root.parents[1] / "vulkan"
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))

for name in ("build.sh", "install.sh", "boot-answers.sh"):
    assert b"\r" not in (root / name).read_bytes(), name
source = (root / "TVKScreen.cpp").read_text()
for word in ("wr(d", "st(d", "configWrite", "->open(", "setMemoryEnable", "setBusMasterEnable"):
    assert word not in source, f"TVKScreen must only read the card: {word}"
info = plistlib.loads((root / "Info.plist").read_bytes())
screen = info["IOKitPersonalities"]["TVKScreen"]
assert screen["IOMatchCategory"] == "IOFramebuffer" and screen["IOProbeScore"] > 20000
assert screen["IOProviderClass"] == "IOPlatformDevice"

with tempfile.TemporaryDirectory() as tmp:
    def run(tool, *args):
        subprocess.run([tools / (tool + ".exe"), *args], cwd=tmp, check=True, env=dict(os.environ, TMP=tmp, TEMP=tmp))
    run("clang", "-O1", "-std=c++17", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror=return-type",
        "-Werror=inconsistent-missing-override", "-Wno-unused-function", "-Wno-unused-variable", "-fno-exceptions",
        "-fno-rtti", "-mno-stack-arg-probe", "-fno-threadsafe-statics", "-I", root, "-I", vulkan, "-I", vulkan / "include", "-I", vulkan / "core",
        "-c", root / "checks.cpp", "-o", "checks.obj")
    run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:check.dll", "checks.obj")
    dll = ctypes.CDLL(str(Path(tmp) / "check.dll"))
    result = dll.check()
    _ctypes.FreeLibrary(dll._handle)
    if result:
        raise SystemExit(f"failed at checks.cpp:{result}")
    print("TVKScreen host checks passed")

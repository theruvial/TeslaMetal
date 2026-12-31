"""Run native host-only boundary tests. No SDK claims, hardware or network."""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import _ctypes

root = Path(__file__).resolve().parent
tools = Path(__import__("os").environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
assert b"\r" not in (root / "build.sh").read_bytes()
# This kext is MIT. The start-up guard follows a GPL project and stays in the accelerator (2026-12-30).
for source in root.iterdir():
    if source.suffix in (".cpp", ".h", ".inc", ".plist", ".sh"):
        assert b"GPL" not in source.read_bytes(), source.name
with tempfile.TemporaryDirectory(dir=root) as tmp:
    def run(tool, *args):
        subprocess.run([tools / (tool + ".exe"), *args], cwd=tmp, check=True,
                       env=dict(os.environ, TMP=tmp, TEMP=tmp))
    objects = []
    for src in ("../core/tvk_core.c", "../hw/device.c", "checks.cpp"):
        obj = Path(src).stem + ".obj"
        objects.append(obj)
        run("clang", "-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror",
            "-fno-exceptions", "-fno-rtti", "-I", root / "../core", "-I", root / "../include",
            "-c", root / src, "-o", obj)
    run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:check.dll", *objects)
    dll = ctypes.CDLL(str(Path(tmp) / "check.dll"))
    result = dll.check()
    _ctypes.FreeLibrary(dll._handle)
    if result:
        raise SystemExit(f"failed at checks.cpp:{result}")
    print("Kext host checks passed")

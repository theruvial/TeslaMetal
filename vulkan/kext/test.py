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
    # The fixture itself has large local arrays. Check the driver separately.
    run("clang", "-O2", "-DTVK_OFFLINE", "-Werror", "-Wframe-larger-than=1024",
        "-ffreestanding", "-fno-exceptions", "-fno-rtti", "-I",root/"../core",
        "-I",root/"../include","-c",root/"TVKGPU.cpp","-o","frame.obj")
    objects = []
    for src in ("../core/tvk_core.c", "../hw/device.c", "checks.cpp"):
        obj = Path(src).stem + ".obj"
        objects.append(obj)
        run("clang", "-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror",
            "-fno-exceptions", "-fno-rtti", "-fno-access-control", "-I", root / "../core", "-I", root / "../include",
            "-c", root / src, "-o", obj)
    run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:check.dll", *objects)
    dll = ctypes.CDLL(str(Path(tmp) / "check.dll"))
    result = dll.check()
    _ctypes.FreeLibrary(dll._handle)
    if result:
        raise SystemExit(f"failed at checks.cpp:{result}")
    print("Kext host checks passed")
# What tools/tvk-replay.py sends is what kext/Replay.h reads.
import importlib.util
spec = importlib.util.spec_from_file_location("tvk_replay", root.parent / "tools/tvk-replay.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
assert tool.encode() == 0xffffffff
assert tool.encode(0x29109, 5, "buffer", True, True) == 0x29109 | 5 << 32 | 2 << 40 | 3 << 42
for bad in (dict(inst=-1), dict(table=6)):
    try:
        tool.encode(**bad)
    except ValueError:
        continue
    raise SystemExit(f"encode accepted {bad}")

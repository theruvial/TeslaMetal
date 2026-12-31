"""PC check of Follow.h with TVKScreen's table builder. CLANG_BIN overrides the compiler folder.  python -B colour/test.py"""
import _ctypes, ctypes, os, subprocess, tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
tools = Path(os.environ["CLANG_BIN"])
for name in ("follow.sh", "nightshift.sh"):
    assert b"\r" not in (root / name).read_bytes(), name
with tempfile.TemporaryDirectory() as tmp:
    def run(tool, *args):
        subprocess.run([tools / (tool + ".exe"), *args], cwd=tmp, check=True, env=dict(os.environ, TMP=tmp, TEMP=tmp))
    run("clang", "-O1", "-std=c++17", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror", "-mno-stack-arg-probe",
        "-I", root, "-I", root.parent / "kext", "-c", root / "checks.cpp", "-o", "checks.obj")
    run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:check.dll", "checks.obj")
    dll = ctypes.CDLL(str(Path(tmp) / "check.dll"))
    result = dll.check()
    _ctypes.FreeLibrary(dll._handle)
    if result:
        raise SystemExit(f"failed at checks.cpp:{result}")
    print("colour follower checks passed")

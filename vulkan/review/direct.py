"""Exercise unrelated owner lifetimes through the real allocator and dispatcher."""
import ctypes
import _ctypes
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
with tempfile.TemporaryDirectory(dir=root / "review") as temp:
    def run(cmd, *args):
        subprocess.run([tools / (cmd + ".exe"), *args], cwd=temp, check=True, timeout=45,
                       env=dict(os.environ, TMP=temp, TEMP=temp))
    objects = []
    for src in ("core/tvk_core.c", "hw/device.c", "hw/memory.c", "hw/channel.c", "review/direct.cpp"):
        obj = Path(src).stem + ".obj"
        objects.append(obj)
        # Keep the simulated fence scenarios independent of channel binding.
        rename = ["-Dgpu_channel_create=bind_real", "-Dgpu_channel_stop=stop_real"] if src=="hw/channel.c" else []
        run("clang", *rename, "-O2", "-fno-exceptions", "-fno-rtti", "-ffreestanding", "-fno-builtin",
            "-Wall", "-Werror", "-I", root / "core", "-I", root / "include", "-I", root / "kext",
            "-c", root / src, "-o", obj)
    run("lld-link", "/dll", "/noentry", "/nodefaultlib", "/out:trial.dll", *objects)
    for scenario in range(36):
        dll = ctypes.CDLL(str(Path(temp) / "trial.dll"))
        try:
            line = dll.trial(scenario)
            assert not line, (scenario, f"direct.cpp:{line}")
        finally:
            _ctypes.FreeLibrary(dll._handle)
print("Passed selective transfers, opt-in checks, stale direct aliases, subsequent allocation and page-table isolation, DMA rejection, client death, failed fence and TLB retention, and for imports: opt-in, refusals, limits, wiring and teardown order.")

"""Run the shader code-segment allocator on the host without an SDK.

Slices the allocator block out of tvk_shader.c and the range structs out of
tvk_private.h, compiles them with checks/code_space.c and runs it. The harness drives the
same functions the driver uses: first-fit take, bump fallback, pending
ranges that only become free after a flush (the driver's flush happens
only once the queue is empty).
"""
from pathlib import Path
import os, subprocess, tempfile

here = Path(__file__).resolve().parent
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
shader = (here / "tvk_shader.c").read_text(encoding="utf8")
header = (here / "tvk_private.h").read_text(encoding="utf8")
with tempfile.TemporaryDirectory(dir=here) as folder:
    path = Path(folder)
    (path / "ranges.inc").write_text(
        header[header.index("/* Rangos de los segmentos de codigo"):
               header.index("struct tvk_device {")])
    (path / "alloc.inc").write_text(
        shader[shader.index("/* ---- Reparto de los segmentos de codigo ----"):
               shader.index("/* Compute shares the fragment program segment. */")])
    subprocess.run([tools / "clang.exe", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", path, here / "checks/code_space.c", "-o", "check.exe"],
                   cwd=folder, check=True, env=dict(os.environ, TMP=folder, TEMP=folder))
    subprocess.run([path / "check.exe"], check=True, cwd=folder)
print("Code-space allocator checks passed.")

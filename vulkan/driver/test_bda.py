"""Exercise the actual address-list merge without requiring Mesa or a Mac."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
read = lambda name: (here / name).read_text(encoding="utf8")
device = read("tvk_device.c")
start = device.index("uint32_t j = 0;", device.index("if (dev->run_global) {"))
merge = device[start:device.index("\n      }", start)]
source = """
#include <stdbool.h>
#include <stdint.h>
#include <assert.h>
struct bo { unsigned handle; };
struct tvk_submit_bo { struct bo *bo; bool write; };
static void test_graphics_preserves_explicit_writes_and_compute_upgrades_reads(bool compute) {
    struct { bool run_global_write; } state = {compute}, *dev = &state;
    struct bo a = {1}, b = {2};
    struct { struct bo bo; } mem, *m = &mem;
    struct tvk_submit_bo all[3] = {{&a,false},{&b,true}};
    unsigned n = 2;
    for (unsigned i = 1; i <= 3; i++) {
        m->bo.handle = i;
""" + merge + """
    }
    assert(n == 3 && all[0].write == compute && all[1].write && all[2].write == compute);
}
int main(void) {
    test_graphics_preserves_explicit_writes_and_compute_upgrades_reads(false);
    test_graphics_preserves_explicit_writes_and_compute_upgrades_reads(true);
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    Path(tmp, "test.c").write_text(source)
    subprocess.run([Path(os.environ["CLANG_BIN"]) / "clang.exe", "test.c", "-o", "test.exe"],
                   cwd=tmp, check=True)
    subprocess.run([Path(tmp, "test.exe")], check=True)
cmd = read("tvk_cmd_buffer.c")
assert "cmd->global_write = false;" in cmd and "cmd->global_write = true;" in cmd
assert "global_write =" not in read("tvk_cmd_draw.c")
assert "dev->run_global_write = cmd->global_write;" in device

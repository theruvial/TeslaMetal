"""Apple's blur lost the 320M with data error 0x28 on 2026-12-29: its block needed more registers than a processor has."""
import os
import re
import subprocess
import tempfile
from pathlib import Path

here = Path(__file__).resolve().parent
source = (here / "tvk_cmd_buffer.c").read_text(encoding="utf8")
start = source.index("#define TVK_BLOCK_REGS")
body = source[start:source.index("\n}\n", start) + 3]
code = """#include <stdint.h>
#include <assert.h>
#define MAX2(a,b) ((a)>(b)?(a):(b))
#define MIN2(a,b) ((a)<(b)?(a):(b))
struct tvk_shader { uint32_t max_gpr; };
""" + body + """
static void test_registers_of_a_full_block_always_fit(void) {
    for (uint32_t r = 1; r <= 128; r++) {
        struct tvk_shader s = {r};
        uint32_t t = tvk_block_threads(&s);
        assert(t >= 64 && t <= 512 && t % 64 == 0 && t * r <= 16384);
        assert(t == 512 || (t + 64) * r > 16384); /* and no smaller than needed */
    }
}
int main(void) {
    test_registers_of_a_full_block_always_fit();
    assert(tvk_block_threads(&(struct tvk_shader){32}) == 512);
    assert(tvk_block_threads(&(struct tvk_shader){33}) == 448);
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    Path(tmp, "t.c").write_text(code)
    subprocess.run([Path(os.environ["CLANG_BIN"]) / "clang.exe", "-Wall", "-Werror", "t.c", "-o", "t.exe"], cwd=tmp, check=True)
    subprocess.run([Path(tmp, "t.exe")], check=True)
assert re.search(r"block\[2\] > tvk_block_threads\(sh\)", source), "an oversized launch must be refused"
print("Block register checks passed.")

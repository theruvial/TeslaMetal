"""Test the clock decoder with fixed cases and optionally Linux 6.12 gt215.c.

With TVK_GT215_SOURCE set to that file, compare two million register sets.
2026-12-27: raw/clocks.h unrolls a recursion by hand, and a check written from the
same reading would repeat the same mistake. So read_vco, read_clk and read_pll are
cut out of the Linux source as they are, compiled, and both are given the same
random registers. A wrong branch, mask or divider shows as a different number.
"""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parent.parent
tools = Path(os.environ.get("CLANG_BIN", "C:/Program Files/LLVM/bin"))
kernel = os.getenv("TVK_GT215_SOURCE")
upstream = ""
if kernel:
    source = Path(kernel).read_text()
    upstream = source[source.index("static u32 read_pll("):source.index("static int\ngt215_clk_read(")]

harness = r"""
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
int printf(const char *, ...);
struct nvkm_device { u32 chipset, crystal; };
struct gt215_clk { struct { struct { struct nvkm_device *device; } subdev; } base; };

#include "tvk_control.h"
static struct gpu_status_clocks captured;
static unsigned stray;
static const u32 addresses[17] = { 0x4200, 0x4204, 0x4220, 0x4224, 0x4000, 0x4004, 0x471c,
    0xe820, 0xe824, 0xe8a0, 0xe8a4, 0x4120, 0x4124, 0x4128, 0x4160, 0x4164, 0x4168 };
static u32 nvkm_rd32(struct nvkm_device *device, u32 reg)
{
    for (unsigned i = 0; i < 17; i++) if (captured.reg[i] == reg) return captured.value[i];
    ++stray; /* upstream wanted a register that the report does not carry */
    return 0;
}
#include "clocks.h"
#include <assert.h>

static void fixed_cases(void)
{
    captured.ext.base.boot0 = 0x0af000a2;
    for (unsigned i = 0; i < 17; ++i) captured.reg[i] = addresses[i];
    assert(valid_clocks(&captured));
    assert(!clock_khz(&captured, 0, 25000));
    captured.value[0] = 1;
    captured.value[1] = (2 << 16) | (40 << 8) | 2;
    captured.value[11] = 0x100; /* 25 MHz crystal, multiply by 40, divide by 4 */
    assert(clock_khz(&captured, 0, 25000) == 250000);
    captured.value[1] &= ~255u;
    assert(!clock_khz(&captured, 0, 25000));
    captured.value[2] = 9; /* bypass even with enable set */
    captured.value[15] = 0x2140;
    assert(clock_khz(&captured, 1, 25000) == 108000);
    captured.value[4] = 8;
    captured.value[16] = 0x23121; /* reference PLL 0, divide by two */
    captured.value[6] = 25;
    captured.value[7] = 1;
    captured.value[8] = (32 << 8) | 2;
    assert(clock_khz(&captured, 2, 25000) == 200000);
    captured.ext.base.lost = 1;
    assert(!valid_clocks(&captured));
    captured.ext.base.lost = 0;
    captured.value[6] = UINT32_MAX;
    assert(!valid_clocks(&captured));
}

#ifdef WITH_NOUVEAU
#include "upstream.inc"

static u32 state = 0x2463534;
static u32 next(void) { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }

#endif
int main(void)
{
    fixed_cases();
    printf("Clock decoder fixed cases passed.\n");
#ifndef WITH_NOUVEAU
    printf("Skipping nouveau comparison (TVK_GT215_SOURCE unset).\n");
#else
    struct nvkm_device device = { 0xaf, 25000 };
    struct gt215_clk clk = { { { &device } } };
    unsigned nonzero = 0;
    for (unsigned round = 0; round < 2000000; round++) {
        for (unsigned i = 0; i < 17; i++) {
            captured.reg[i] = addresses[i];
            /* Mostly random; now and then sparse, so that zero dividers occur. */
            captured.value[i] = round & 7 ? next() : next() & next() & next();
        }
        const u32 upstream_khz[3] = { read_pll(&clk, 0x00, 0x4200), read_pll(&clk, 0x01, 0x4220),
                                      read_pll(&clk, 0x02, 0x4000) };
        for (unsigned d = 0; d < 3; d++) {
            const u32 ours = clock_khz(&captured, d, device.crystal);
            nonzero += ours != 0;
            if (ours != upstream_khz[d] || stray) {
                printf("round %u domain %u: ours %u, nouveau %u, stray reads %u\n",
                       round, d, ours, upstream_khz[d], stray);
                return 1;
            }
        }
    }
    if (nonzero < 1000000) { printf("too few clocks ran to prove anything: %u\n", nonzero); return 1; }
    printf("2000000 register sets, three clocks each, equal to gt215.c; %u non-zero.\n", nonzero);
#endif
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=root / "review") as folder:
    path = Path(folder)
    (path / "upstream.inc").write_text(upstream)
    (path / "check.c").write_text(harness)
    env = dict(os.environ, TMP=folder, TEMP=folder)
    subprocess.run([tools / "clang.exe", *(["-DWITH_NOUVEAU"] if kernel else []), "-std=c11", "-O2", "-I", path, "-I", root / "include",
                    "-I", root / "core", "-I", root / "raw", "check.c", "-o", "check.exe"],
                   cwd=folder, check=True, env=env)
    subprocess.run([path / "check.exe"], cwd=folder, check=True, timeout=120)

"""Moving a picture back from system memory: the wired pages go back to macOS only after the chip has
acknowledged the invalidate (2027-01-01 review). Runs the real move_in from hw/memory.c over stand-ins."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
source = (here.parent/'memory.c').read_text(encoding='utf8')
start = source.index('static int move_in(')
move_in = source[start:source.index('\n}\n', start) + 3]
program = r"""
#include <assert.h>
#include <stdint.h>
#define PG 4096u
#define GPU_CHUNK (256u << 10)
#define GPU_MOVE_BASE 0x40000000u
#define GPU_USER 0x1000000u
#define GPU_PHYS 0xaf000000u
#define MOVE_CONT UINT32_MAX
#define TAIL UINT16_MAX
struct gpu_system { uint64_t dma[4]; };
struct gpu_move { uint32_t pages; struct gpu_system *sys; };
struct gpu {
    struct gpu_move move[4];
    int pending, moving, system_lost;
    struct { void *ctx; } io;
    int (*move_copy)(void *, uint32_t, struct gpu_system *, uint32_t, int);
    int (*unwire)(struct gpu_system *);
};
static int tlb_fails, unwired, mapped;
static uint32_t entry_kind(struct gpu *g, uint32_t a) { (void)g; (void)a; return 0; }
static int entry_ro(struct gpu *g, uint32_t a) { (void)g; (void)a; return 0; }
static uint32_t entry_phys(struct gpu *g, uint32_t a) { (void)g; (void)a; return GPU_PHYS + GPU_USER; }
static uint32_t page_count(struct gpu *g) { (void)g; return 16; }
static uint32_t next_bit(struct gpu *g, uint32_t from, uint32_t end, int v) { (void)g; (void)end; (void)v; return from; }
static uint32_t leaf(struct gpu *g, uint32_t a) { (void)g; return a; }
static void st(struct gpu *g, uint32_t p, uint32_t v) { (void)g; (void)p; (void)v; }
static void mark(struct gpu *g, uint32_t page, unsigned v) { (void)g; (void)page; (void)v; }
static void map_stolen(struct gpu *g, uint32_t va, uint32_t at, uint32_t kind, int ro) { (void)g; (void)va; (void)at; (void)kind; (void)ro; mapped++; }
static int gpu_drain(struct gpu *g) { (void)g; return 0; }
static int gpu_tlb(struct gpu *g) { (void)g; return tlb_fails ? -1 : 0; }
static int copy(void *c, uint32_t to, struct gpu_system *s, uint32_t off, int out) { (void)c; (void)to; (void)s; (void)off; (void)out; return 0; }
static int unwire(struct gpu_system *s) { (void)s; unwired++; return 0; }
""" + move_in + r"""
static struct gpu_system pages;
static struct gpu fresh(void) {
    struct gpu g = {0};
    g.move[0].pages = 2; g.move[0].sys = &pages; g.move_copy = copy; g.unwire = unwire;
    unwired = mapped = 0;
    return g;
}
static void test_the_pages_go_back_once_the_invalidate_is_acknowledged(void) {
    struct gpu g = fresh(); tlb_fails = 0;
    assert(!move_in(&g, GPU_MOVE_BASE) && mapped == 2 && unwired == 1 && !g.move[0].sys && !g.moving);
}
static void test_a_failed_invalidate_keeps_the_pages_wired(void) {
    struct gpu g = fresh(); tlb_fails = 1;
    assert(move_in(&g, GPU_MOVE_BASE) && mapped == 2 && !unwired && !g.system_lost);
}
int main(void) {
    test_the_pages_go_back_once_the_invalidate_is_acknowledged();
    test_a_failed_invalidate_keeps_the_pages_wired();
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))/'clang.exe'
    Path(tmp, 'test.c').write_text(program, encoding='utf8')
    subprocess.run([cc, '-std=c11', '-Wall', '-Werror', 'test.c', '-o', 'test.exe'], cwd=tmp, check=True)
    subprocess.run([Path(tmp, 'test.exe')], check=True)
print('A picture moved back keeps its wired pages until the invalidate is acknowledged')

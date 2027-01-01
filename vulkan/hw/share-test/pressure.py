"""Two programs, then three, under memory pressure at the test Mac's sizes, on the real memory code."""
import os, subprocess, sys, tempfile
from pathlib import Path
import shutil
cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin')) / 'clang.exe'
def run(v, *args, mutant=False):
    with tempfile.TemporaryDirectory(dir=v / 'hw/share-test') as tmp:
        exe = Path(tmp) / 'pressure.exe'
        subprocess.run([cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-DTVK_FAKE_IOKIT', '-DTVK_SHARE_TEST',
                        '-D_CRT_SECURE_NO_WARNINGS', '-fsanitize=undefined', '-fsanitize-trap=all',
                        *['-I' + str(v / d) for d in ('core', 'include', 'raw', 'fake', 'backend')],
                        v / 'hw/share-test/pressure.c', v / 'fake/chip.c', v / 'core/tvk_core.c',
                        *sorted((v / 'hw').glob('*.c')), '-o', exe], cwd=tmp, check=True)
        for more in ((), ('3',)) if not mutant else (('3',),) if mutant == 3 else ((),):
            r = subprocess.run([exe, *(args or ('6000',)), *more], timeout=600, capture_output=mutant, text=True)
            if not mutant:
                r.check_returncode()
        if not mutant:
            return
        if r.returncode != 1 or 'failed:' not in r.stderr:
            raise AssertionError((r.returncode, r.stderr))
        else:
            print(r.stderr.strip())
mutants = [
 ('old pixels in a new picture', 'hw/memory.c', 'zero_mem(g, addr, (uint32_t)size);', '/* missing */'),
 ('app takes the whole arena', 'hw/share.inc', 'return most<third ? third : most>2*third+spare ? 2*third+spare : most&~65535ull;', '(void)most; return all;'),
 ('app takes all wired memory', 'hw/share.inc', 'half=g->core.system_limit/2,', 'half=g->core.system_limit,'),
 ('refused before moving anything', 'hw/share.inc', 'q->size > left && !movable', 'q->size > left && (!movable || 1)'),
 ('command memory refused by the share', 'hw/share.inc', 'int movable = !(q->flags', 'int movable = q->domain==TVK_DOMAIN_VRAM && !(q->flags'),
 ('command memory moves nothing out', 'core/tvk_core.c', 'TVK_ALLOC_FULL && !sys', 'TVK_ALLOC_FULL && vram'),
 ('nothing kept free for the desktop', 'hw/share.inc', 'keep=all/5-spare', 'keep=0*spare'),
 ('no spare room for small buffers', 'hw/device.c', '8u<<20 : 0', '0 : 0'),
 ('nothing lent', 'hw/share.inc', 'if (all < 128ull<<20) return third;', 'if (all) return third;'),
 ('one move table for both', 'hw/share.inc', 'gpu_private(g,GPU_USER+GPU_FULL_PT)', 'GPU_USER+GPU_FULL_PT'),
]
# These need the third program to show.
with_player = [
 ('the app ignores the player', 'hw/share.inc', 'keep+=PLAYER_ARENA-held(g,PLAYER);', 'keep+=0;'),
 ('the player takes the arena', 'hw/share.inc', 'return (most<top ? most : top)&~65535ull;', '(void)top; return most&~65535ull;'),
 ('the player takes the wired half', 'hw/share.inc', 'return half>PLAYER_SYSTEM ? PLAYER_SYSTEM :', 'return half>2*PLAYER_SYSTEM ? PLAYER_SYSTEM :'),
 ('a player gets no wired memory', 'hw/share.inc', 'half<least ? least : half', '(void)least, half'),
 ('both add up to more than half', 'hw/share.inc', 'half=used<half ? half-used : 0;', '(void)used;'),
]
if __name__ == '__main__':
    root = Path(__file__).resolve().parents[2]
    run(root, *sys.argv[1:])
    if len(sys.argv) == 1:
        with tempfile.TemporaryDirectory() as tmp:
            v = Path(tmp)
            for folder in ('hw', 'include', 'core', 'raw', 'fake', 'backend'):
                shutil.copytree(root / folder, v / folder, ignore=shutil.ignore_patterns('tmp*'))
            for name, rel, old, new in mutants + with_player:
                whole = (v / rel).read_bytes()
                assert old.encode() in whole, name
                (v / rel).write_bytes(whole.replace(old.encode(), new.encode(), 1))
                run(v, mutant=3 if (name, rel, old, new) in with_player else 1)
                (v / rel).write_bytes(whole)
                print('caught', name, flush=True)

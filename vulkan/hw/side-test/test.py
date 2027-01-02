"""Two channels on the chip at once, against a model. See test.c."""
import os, subprocess, tempfile
from pathlib import Path
v = Path(__file__).resolve().parents[2]


def run(src=v):
    with tempfile.TemporaryDirectory(dir=v / 'hw/side-test') as tmp:
        exe = Path(tmp) / 'side.exe'
        subprocess.run([Path(os.environ['CLANG_BIN']) / 'clang.exe', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=undefined', '-fsanitize-trap=all', '-I', src / 'include', '-I', src / 'core',
                        v / 'hw/side-test/test.c', src / 'core/tvk_core.c', *sorted((src / 'hw').glob('*.c')), '-o', exe],
                       cwd=tmp, check=True)
        subprocess.run([exe], check=True, timeout=30)


if __name__ == '__main__':
    run()

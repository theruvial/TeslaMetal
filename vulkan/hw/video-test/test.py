"""Build the real video engine code against the register model in test.c."""
import os, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parent
v = root.parents[1]
cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin')) / 'clang.exe'
with tempfile.TemporaryDirectory(dir=root) as tmp:
    for opt in ['-O0', '-O2']:
        exe = Path(tmp) / 'test.exe'
        subprocess.run([cc, opt, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=undefined', '-fsanitize-trap=all', '-I', v / 'include', '-I', v / 'core',
                        root / 'test.c', v / 'core/tvk_core.c', *sorted((v / 'hw').glob('*.c')), '-o', exe],
                       cwd=tmp, env=dict(os.environ, TMP=tmp, TEMP=tmp), check=True)
        subprocess.run([exe], cwd=tmp, check=True, timeout=20)

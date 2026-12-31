"""Build the real VM and submission paths with an offline register model."""
from pathlib import Path
import os, subprocess, tempfile
root=Path(__file__).resolve().parent
v=root.parents[1]
cc=Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))/'clang.exe'
with tempfile.TemporaryDirectory(dir=root) as tmp:
    for opt in ['-O0','-O2']:
        exe=Path(tmp)/'test.exe'
        subprocess.run([cc,opt,'-std=c11','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                        '-fsanitize-trap=all','-I',v/'include','-I',v/'core',
                        root/'test.c',v/'hw/memory.c',v/'hw/submit.c',v/'hw/video.c',v/'core/tvk_core.c',
                        '-o',exe],cwd=tmp,env=dict(os.environ,TMP=tmp,TEMP=tmp),check=True)
        subprocess.run([exe],cwd=tmp,check=True,timeout=10)

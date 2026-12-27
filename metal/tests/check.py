"""Regenerate AIR as the translator fixture harness does, then check the pixel oracle."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
tools = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))
with tempfile.TemporaryDirectory(dir=here) as folder:
    tmp = Path(folder)
    env = dict(os.environ, TMP=folder, TEMP=folder)
    for stem in ('flat', 'color', 'cube', 'texture', 'fill'):
        target = tmp / (stem+'.air')
        subprocess.run([tools/'llvm-as.exe', stem+'.ll', '-o', target],
                       cwd=here, env=env, check=True)
        if target.read_bytes() != (here / target.name).read_bytes():
            raise SystemExit(f'{stem} bitcode changed, check LLVM version and source')
    print('AIR regeneration matches all five binaries')
    exe = tmp/'reference.exe'
    subprocess.run([tools/'clang.exe','-std=c11','-O2',here/'oracle_test.c','-o',exe],
                   cwd=tmp,env=env,check=True)
    subprocess.run([exe],cwd=tmp,env=env,check=True)
    print('CPU cube matches indexed triangle rasterization. Corruption rejected for all probes.')

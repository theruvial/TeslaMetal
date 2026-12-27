"""Build native only. Put all scratch files in this folder, including clang's."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parent
parser = argparse.ArgumentParser()
parser.add_argument('--trace', type=Path)
args = parser.parse_args()
clang = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin')) / 'clang.exe'
sources = [*sorted(here.glob('*.c')), *sorted((root/'hw').glob('*.c')),
           root/'core/tvk_core.c',root/'raw/raw.c',root/'backend/tvk_iokit.c',
           root/'backend/tvk_platform_iokit.c']
with tempfile.TemporaryDirectory(dir=here) as d:
    exe = Path(d)/'run.exe'
    env = dict(os.environ, TMP=d, TEMP=d)
    subprocess.run([clang,'-std=c11','-Wall','-Wextra','-Werror','-O2',
                    '-DTVK_FAKE_IOKIT','-DTVK_SHADOW_SELECTORS','-DTVK_TEST_ALLOC','-D_CRT_SECURE_NO_WARNINGS',
                    '-fsanitize=undefined','-fsanitize-trap=all',
                    *['-I'+str(root/i) for i in ('core','include','backend','raw')],
                    *sources,'-o',exe],env=env,cwd=d,check=True,timeout=60)
    (Path(d)/'faults').mkdir()
    (Path(d)/'enabled').mkdir()
    run = subprocess.run([exe,*([args.trace.resolve()] if args.trace else [])],
                         env=env,cwd=d,timeout=90,stderr=subprocess.PIPE,text=True)
    # Death deliberately invalidates handles during backend cleanup.
    errors = [s for s in run.stderr.splitlines()
              if not (s.startswith('tesla: ') and s.endswith(' failed (-19)'))]
    if run.returncode:
        print(run.stderr)
    elif (len(errors)!=3 or 'pte&~8u' not in errors[0] or
          'hw.owner' not in errors[1] or '!(pte&8)' not in errors[2]):
        raise AssertionError(errors)
    for i in range(1,8):
        p = Path(d)/f'raw-{i}.json'
        if p.exists() and p.stat().st_size:
            data = json.loads(p.read_bytes())
            if not data['pass']:
                print(data)
        elif not run.returncode:
            raise AssertionError(p)
    run.check_returncode()
    for i, words in enumerate([8192,8192,38912,8192,16384],8):
        line=(Path(d)/f'raw-{i}.json').read_bytes().splitlines()
        assert len(line)==1
        result=json.loads(line[0])
        assert result['pass'] and result['test']==i and result['checked']==words, result
    for i in (9,10,11):
        result=json.loads((Path(d)/'faults'/f'raw-{i}.json').read_bytes())
        assert not result['pass'] and not result['lost'] and result['got'] != result['expected'], result
    import sys
    subprocess.run([sys.executable,'-B',root/'raw/compare.py',d],check=True)

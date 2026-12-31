"""Build production dispatch against MMIO and DMA stand-ins."""
import os, subprocess, tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[2]
clang=Path(os.environ['CLANG_BIN'])/'clang.exe'
def run(v,mutant=False):
    with tempfile.TemporaryDirectory(dir=root/'hw/share-test') as tmp:
        exe=Path(tmp)/'share.exe'
        subprocess.run([clang,'-std=c11','-Wall','-Wframe-larger-than=1024','-Wextra','-Werror','-O1','-DTVK_FAKE_IOKIT',
            '-DTVK_SHARE_TEST','-fsanitize=undefined','-fsanitize-trap=all',
            *['-I'+str(v/i) for i in ('core','include','raw','fake','backend')],
            v/'hw/share-test/test.c',v/'fake/chip.c',v/'fake/decode.c',v/'core/tvk_core.c',
            *(p for p in (v/'hw').glob('*.c')),'-o',exe],
            cwd=tmp,check=True)
        r=subprocess.run([exe],capture_output=mutant,timeout=15)
        if mutant:
            if r.returncode!=1 or b'failed:' not in r.stderr:
                raise AssertionError((r.returncode,r.stderr))
            print(r.stderr.decode().strip())
        else:
            r.check_returncode()
if __name__=='__main__':
    run(root)

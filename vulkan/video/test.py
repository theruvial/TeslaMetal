"""The firmware loader's folder handling, on the PC with made-up files. No kext, no real firmware."""
import os, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parent
cc = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin')) / 'clang.exe'
NAMES = {'nvaf_fuc084': 66048, 'nvaf_fuc085': 50688, 'nvaf_fuc086': 16128}
with tempfile.TemporaryDirectory(dir=root) as tmp:
    tmp = Path(tmp)
    exe = tmp / 'tvkvideo.exe'
    subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DTVKVIDEO_OFFLINE', '-D_CRT_SECURE_NO_WARNINGS',
                    root / 'tvkvideo.c', '-o', exe], cwd=tmp, env=dict(os.environ, TMP=str(tmp), TEMP=str(tmp)), check=True)

    def run(*args):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=20)

    folder = tmp / 'fw'
    folder.mkdir()
    r = run('load', folder)
    assert r.returncode == 2 and 'nvaf_fuc084' in r.stderr and 'fetch-video-firmware.py' in r.stderr, r
    for name, size in NAMES.items():
        (folder / name).write_bytes(bytes(size))
    r = run('load', folder)
    assert r.returncode == 0 and '132864' in r.stdout, r
    (folder / 'nvaf_fuc085').write_bytes(bytes(50684))
    r = run('load', folder)
    assert r.returncode == 2 and 'nvaf_fuc085' in r.stderr and '50688' in r.stderr, r
    (folder / 'nvaf_fuc085').write_bytes(bytes(50692))
    assert run('load', folder).returncode == 2
    assert run().returncode == 64
print('tvkvideo checks passed')

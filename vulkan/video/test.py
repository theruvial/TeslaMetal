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

# What the last word of "decode" asks for, and what the program says about a second "load".
    harness = tmp / 'options.c'
    harness.write_text('''#include <assert.h>
#define main tvkvideo_main
#include "tvkvideo.c"
#undef main
int main(void)
{
    const uint32_t fast = TVKV_SYSTEM_PICTURES | TVKV_OVERLAP;
    assert(how_flags(NULL) == fast && how_flags("-") == fast && how_flags("") == fast);
    assert(how_flags("plain") == 0);
    assert(how_flags("split") == TVKV_SPLIT);
    assert(how_flags("overlap") == TVKV_OVERLAP);
    assert(how_flags("system,split") == (TVKV_SYSTEM_PICTURES | TVKV_SPLIT));
    int failed = 1;
    assert(!strcmp(answer(1, 0, &failed), "video load: ok") && !failed);
    assert(!strcmp(answer(1, 5, &failed), "video load: already on") && !failed);
    assert(!strcmp(answer(1, 3, &failed), "video load: not now: the graphics side is down") && failed);
    assert(!strcmp(answer(0, 0, &failed), "video stop: ok") && !failed);
    assert(!strcmp(answer(1, 99, &failed), "video load: failed") && failed);
    assert(!strcmp(answer(1, -1, &failed), "video load: failed") && failed);
    return 0;
}
''')
    options = tmp / 'options.exe'
    subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DTVKVIDEO_OFFLINE', '-D_CRT_SECURE_NO_WARNINGS',
                    '-I', root, harness, '-o', options], cwd=tmp, env=dict(os.environ, TMP=str(tmp), TEMP=str(tmp)), check=True)
    r = subprocess.run([options], capture_output=True, text=True, timeout=20)
    assert r.returncode == 0, r
print('tvkvideo checks passed')

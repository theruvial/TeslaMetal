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

    # A picture parameter set whose stop bit is alone in the last byte, as a Windows remote desktop
    # host sends it (2027-01-01): it was read as if more data followed, and the stream was refused.
    harness = tmp / 'pps.c'
    harness.write_text('''#include <assert.h>
#include "h264.c"
int main(void)
{
    static struct h264_stream s;
    static const uint8_t sps[] = { 0x67, 0x4d, 0x40, 0x20, 0x95, 0x90, 0x05, 0x00, 0x65, 0xa6, 0xc8, 0x00, 0x00, 0x03,
                                   0x00, 0x08, 0x00, 0x00, 0x03, 0x01, 0xe0, 0x6d, 0x04, 0x42, 0x32, 0x40 };
    static const uint8_t pps[] = { 0x68, 0xce, 0x3e, 0x80 };
    assert(h264_parameter_set(&s, sps, sizeof sps) == H264_OK);
    assert(h264_parameter_set(&s, pps, sizeof pps) == H264_OK);
    assert(s.pps[0].valid && !s.pps[0].transform_8x8 && s.pps[0].second_chroma_qp_offset == s.pps[0].chroma_qp_offset);
    return 0;
}
''')
    parameters = tmp / 'pps.exe'
    subprocess.run([cc, '-std=c11', '-Wall', '-D_CRT_SECURE_NO_WARNINGS', '-I', root, harness, '-o', parameters], cwd=tmp,
                   env=dict(os.environ, TMP=str(tmp), TEMP=str(tmp)), check=True)
    r = subprocess.run([parameters], capture_output=True, text=True, timeout=20)
    assert r.returncode == 0, r.stderr
print('tvkvideo checks passed')

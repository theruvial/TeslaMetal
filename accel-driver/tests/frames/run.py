"""Runs the real Display.cpp and Surface.cpp code against stand-ins for the family. `run.py [accel-driver folder]`.

A frame path simulator, added on 2026-12-30: a surface whose buffer had once grown to the screen's size was taken
for a whole frame, and only a photo of the panel showed it. SPDX-License-Identifier: GPL-3.0-only
"""
from pathlib import Path
import os, subprocess, sys, tempfile

HERE = Path(__file__).resolve().parent
KEXT = Path(sys.argv[1] if len(sys.argv) > 1 else HERE.parents[1]).resolve() / 'kext'
BIN = Path(os.environ['CLANG_BIN'])

d, h, s = ((KEXT/n).read_text() for n in ('Display.cpp', 'Display.h', 'Surface.cpp'))
info = s[s.index('struct TVKLocked'):s.index('class TVKSurface')]
display = h[h.index('struct TVKCapture'):h.index('// Surface.cpp:')]
display += d[d.index('bool tvkCompareRows;'):d.index('bool TVKDisplayPipe::init(')]
display = display[:display.index('static IOService *surfaceRoot()')] + """
static IOSurface *surfaceNumber(unsigned id,task_t owner){
    checkUnlocked();
    ++lookups;
    if (!owner || !*owner) ++errors;
    return offer && id==3 ? &surface : nullptr;
}
""" + display[display.index('// 1024 points'):]
body = s[s.index('    void set_shape('):s.index('    bool isBackBufferReady')]
body += s[s.index('private:'):s.index('};\nOSDefineMetaClassAndStructors(TVKSurface')]
body = body.replace(' override', '').replace('private:', 'public:')
display = display.replace('__builtin_memcpy(', 'countedCopy(').replace(' memcpy(', ' countedCopy(')
src = (HERE/'mock.cpp').read_text().replace('// DISPLAY', info + '\n' + display)
src = src.replace('// SURFACE', body).replace(' memcpy(to +', ' countedCopy(to +')
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    Path(tmp, 'test.cpp').write_bytes(src.encode())
    def run(*args):
        subprocess.run([str(a) for a in args], check=True, cwd=tmp)
    run(BIN/'clang++.exe', '-std=c++14', '-ffreestanding', '-O2', '-fno-exceptions', '-fno-rtti',
        '-I', KEXT, '-DNEW=1', '-c', 'test.cpp', '-o', 'test.obj')
    run(BIN/'lld-link.exe', '/dll', '/noentry', '/nodefaultlib', '/out:case.dll', 'test.obj')
    run(sys.executable, '-B', HERE/'cases.py', Path(tmp, 'case.dll'), '1', Path(tmp, 'test.cpp'))

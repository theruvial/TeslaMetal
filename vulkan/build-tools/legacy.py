"""Check remaining Mac targets and the kernel's internal imports without linking a fake SDK."""
from pathlib import Path
import os, subprocess, tempfile
tools = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))
with tempfile.TemporaryDirectory(dir='build-tools') as tmp:
    out = Path(tmp).resolve()
    (out/'sys').mkdir()
    (out/'spawn.h').write_text('#include <sys/types.h>\nint posix_spawn(pid_t*,const char*,void*,void*,char**,char**);\n')
    (out/'signal.h').write_text('#define SIGKILL 9\nint kill(pid_t,int);\n')
    (out/'sys/wait.h').write_text('#define WNOHANG 1\n#define WIFSIGNALED(x) ((x)&127)\n#define WTERMSIG(x) ((x)&127)\npid_t waitpid(pid_t,int*,int);\n')
    kernel = [Path('core/tvk_core.c'), *Path('hw').glob('*.c'), Path('kext/TVKGPU.cpp')]
    for p in kernel + list(map(Path,['raw/raw.c','raw/main.c','vulkan-tests/run.c','window/frame.c','window/main.m'])):
        flags = ['-target','x86_64-apple-macos12','-march=core2','-ffreestanding','-O2',
                 '-Icore','-Iinclude','-Ibackend','-Imesa/include']
        if p in kernel:
            flags += ['-mkernel','-DTVK_OFFLINE','-fno-exceptions','-fno-rtti']
            if p.suffix=='.cpp': flags += ['-fapple-kext','-std=c++14']
        else:
            flags += ['-I'+str(out),'-Ibuild-tools/standins']
            if p.suffix=='.m': flags += ['-DTVK_WINDOW_OFFLINE','-fobjc-arc']
        subprocess.run([tools/'clang.exe',*flags,'-c',p,'-o',out/(p.name+'.o')],check=True)
    def symbols(kind):
        return set(subprocess.check_output([tools/'llvm-nm.exe',kind,'-j',*[out/(p.name+'.o') for p in kernel]],text=True).split())
    missing = symbols('--undefined-only') - symbols('--defined-only')
    assert not any(s.startswith(('_gpu_', '_tvk_')) for s in missing), missing
    print("Legacy Mac objects compiled, kernel internal references resolved.")

"""Plain clang build for a local Tesla ICD, with a separate offline object audit."""
import sys,re,os,subprocess,argparse
from pathlib import Path
from reuse import Reuse
from concurrent.futures import ThreadPoolExecutor

opts=argparse.ArgumentParser()
opts.add_argument('--output',type=Path,default=Path('build'))
opts.add_argument('--cross',action='store_true')
opts.add_argument('--only',default='')
opts.add_argument('--retry',action='store_true')
opts.add_argument('--reuse',action='store_true',help='keep objects whose sources, headers and flags did not change')
args=opts.parse_args()
if not args.cross and sys.platform!='darwin':
    sys.exit('Mac required for SDK build. Use --cross for the Windows object check.')
if not args.cross and (args.only or args.retry):
    sys.exit('Partial builds are for cross checks only')
tools=Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))
out=Path('build-tools/audit' if args.cross else args.output/'mesa')
out.mkdir(exist_ok=True,parents=True)
includes="""generated/tesla generated/runtime generated/util generated/nir generated/src generated/compiler
generated/src/compiler/spirv mesa/include mesa/src mesa/src/gallium/include mesa/src/gallium/auxiliary
mesa/src/nouveau/drm mesa/src/gallium/drivers/nouveau mesa/src/vulkan/runtime mesa/src/vulkan/util
mesa/src/vulkan/wsi mesa/src/compiler mesa/src/compiler/nir mesa/src/compiler/spirv mesa/src/util
mesa/src/util/format driver backend core""".split()
flags=['--target=x86_64-apple-macos12','-march=core2','-fvisibility=hidden','-fno-strict-aliasing','-DVK_USE_PLATFORM_MACOS_MVK','-DVK_USE_PLATFORM_METAL_EXT','-DNDEBUG','-DMESA_VK_LOG=0','-DHAVE_BUILD_ID',
       '-DPACKAGE_VERSION="27.0.0-devel"','-DHAVE_STRUCT_TIMESPEC','-DHAVE_PTHREAD','-D_GNU_SOURCE',
       '-DBLAKE3_NO_AVX2','-DBLAKE3_NO_AVX512','-DBLAKE3_NO_SSE2','-DBLAKE3_NO_SSE41',
       '-DHAVE_POSIX_MEMALIGN','-DHAVE_ALLOCA_H','-DHAVE_STRNDUP','-DHAVE_TIMESPEC_GET','-DHAVE_CLOCK_GETTIME',
       '-Werror=implicit-function-declaration','-Wno-override-init']+['-I'+p for p in includes]
if args.cross:
    flags+=['-DTVK_CROSS','-O0','-Ibuild-tools/standins']
else:
    flags+=['-O2','-isysroot',subprocess.check_output(['xcrun','--sdk','macosx','--show-sdk-path'],text=True).strip()]
sources=sorted(p for d in ['driver','backend','generated','mesa'] for p in Path(d).rglob('*')
               if p.parent != Path('driver/checks') and p.suffix in {'.c','.cpp','.m'} and p.as_posix() not in {'driver/tvk_drm.c','driver/tvk_platform_iokit.c'}
               and (p.parts[0]!='backend' or p.name.startswith('tvk_')) and re.search(args.only,p.as_posix()))
reuse=None
if args.reuse:
    # A compiler or SDK update must rebuild everything. The SDK's own headers are not in the .d files.
    toolchain=subprocess.check_output([str(tools/'clang.exe') if args.cross else 'clang','--version'],text=True)
    if not args.cross:
        toolchain+=subprocess.check_output(['xcrun','--sdk','macosx','--show-sdk-build-version'],text=True)
    reuse=Reuse(toolchain,['generated','mesa','driver','backend','core']+(['build-tools/standins','build-tools/cxx'] if args.cross else []))
kept=[]
def objectpath(p):
    return out/(p.as_posix().replace('/','_')+'.o')
def compile_source(p):
    cpp=p.suffix=='.cpp'
    compiler='clang++' if cpp else 'clang'
    if args.cross:
        compiler=str(tools/(compiler+'.exe'))
    extra=['-std=gnu++17','-fno-exceptions','-fno-rtti'] if cpp else ['-std=gnu11']
    if p.suffix=='.m': extra+=['-fobjc-arc','-fblocks']
    if args.cross and cpp:
        wasi=tools.parents[1]/'sysroot-wasm32-wasi/include/wasm32-wasi'
        extra+=['-I'+str(wasi/'c++/v1'),'-Ibuild-tools/cxx']
    obj=objectpath(p)
    if obj.exists() and args.retry and p.stat().st_mtime_ns<obj.stat().st_mtime_ns:
        return True
    cmd=[compiler]+extra+flags+['-c',str(p),'-o',str(obj)]
    if reuse:
        cmd+=['-MMD','-MF',str(obj.with_suffix('.d'))]
        if reuse.current(obj,cmd):
            kept.append(p)
            return True
    obj.with_suffix('.key').unlink(missing_ok=True)
    obj.unlink(missing_ok=True)
    if args.cross:
        res=subprocess.run(cmd,capture_output=True)
        obj.with_suffix('.log').write_bytes((' '.join(cmd)+'\n').encode()+res.stderr)
        if res.returncode:
            print(p,next((ln for ln in res.stderr.decode(errors='replace').splitlines() if 'error:' in ln),'failed'),flush=True)
            return False
    else:
        print(p,flush=True)
        subprocess.run(cmd,check=True)
    if reuse: reuse.record(obj,cmd)
    return True

if not args.only: sources.append(Path("build-tools/probe.c"))
if not sources: sys.exit('No matching source files')
if args.cross:
    with ThreadPoolExecutor(max_workers=6) as pool:
        passed=sum(pool.map(compile_source,sources))
else:
    with ThreadPoolExecutor(max_workers=2) as pool:
        jobs = [pool.submit(compile_source,p) for p in sources]
        try:
            passed = sum(job.result() for job in jobs)
        except BaseException:
            for job in jobs: job.cancel()
            raise
print('Compiled',passed-len(kept),'and kept',len(kept),'of',len(sources),flush=True)
if passed!=len(sources): sys.exit(1)

if not args.cross:
    from link import link
    link([objectpath(p) for p in sources], args.output)

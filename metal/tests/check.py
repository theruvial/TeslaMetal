"""Verify AIR fixtures, CPU oracles and desktop Objective-C syntax offline."""
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
tools = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))
with tempfile.TemporaryDirectory(dir=here) as folder:
    tmp = Path(folder)
    env = dict(os.environ, TMP=folder, TEMP=folder)
    for stem in ('flat', 'color', 'cube', 'texture', 'fill', 'constants', 'paint', 'fetch', 'spread', 'volume'):
        target = tmp / (stem+'.air')
        subprocess.run([tools/'llvm-as.exe', stem+'.ll', '-o', target],
                       cwd=here, env=env, check=True)
        if target.read_bytes() != (here / target.name).read_bytes():
            raise SystemExit(f'{stem} bitcode changed, check LLVM version and source')
    print('AIR regeneration matches all ten binaries')
    exe = tmp/'reference.exe'
    subprocess.run([tools/'clang.exe','-std=c11','-O2',here/'oracle_test.c','-o',exe],
                   cwd=tmp,env=env,check=True)
    subprocess.run([exe],cwd=tmp,env=env,check=True)
    print('CPU cube matches indexed triangle rasterization. Corruption rejected for all probes.')
    blocks = tmp/'blocks.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', here/'blocks_test.c', '-o', blocks],
                   cwd=tmp, env=env, check=True)
    subprocess.run([blocks], cwd=tmp, env=env, check=True)
    volume = tmp/'volume.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', here/'volume_test.c', '-o', volume],
                   cwd=tmp, env=env, check=True)
    subprocess.run([volume], cwd=tmp, env=env, check=True)
    resolve = tmp/'resolve.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', here/'resolve_test.c', '-o', resolve],
                   cwd=tmp, env=env, check=True)
    subprocess.run([resolve], cwd=tmp, env=env, check=True)
    imports = tmp/'imports.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', here/'imports_test.c', '-o', imports],
                   cwd=tmp, env=env, check=True)
    subprocess.run([imports], cwd=tmp, env=env, check=True)
    slots = tmp/'slots.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', here/'slots_test.c', '-o', slots],
                   cwd=tmp, env=env, check=True)
    subprocess.run([slots], cwd=tmp, env=env, check=True)
    desktop = tmp/'desktop.exe'
    subprocess.run([tools/'clang.exe', '-std=c11', '-Wall', '-Werror', '-O2',
                    '-I'+str(here.parents[1]/'vulkan/mesa/include'), here/'desktop_test.c', '-o', desktop], cwd=tmp, env=env, check=True)
    subprocess.run([desktop], cwd=tmp, env=env, check=True)
    print('Sampler IDs, LOD, cache headers, viewport, layout and padded transfer passed.')

    root = here.parents[1]
    # Staging must not join the device-address list. Both directions still
    # need the correct Vulkan usage even on the arena fallback.
    source = (root/'metal/TVKMetal.m').read_text(encoding='utf8')
    assert 'if(upload)b=allocateBuffer(pitch*rows,NULL,VK_BUFFER_USAGE_TRANSFER_SRC_BIT)' in source
    assert 'b=allocateBuffer(pitch*rows,NULL,VK_BUFFER_USAGE_TRANSFER_DST_BIT)' in source
    assert 'if(!transferUsage)b->addr=vkGetBufferDeviceAddress' in source
    assert 'allocate(r,&b->mem,YES,!transferUsage,transferUsage?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:0)' in source
    assert 'if(!ok&&transferUsage)ok=allocate(r,&b->mem,YES,NO,0)' in source
    sdk = root/'check/sdk'
    flags = ('-target x86_64-apple-macos12 -ffreestanding -fobjc-arc -fblocks -DTVK_CHECK '
             '-Wall -Werror -Wno-unused-function -fsyntax-only').split()
    includes = [sdk, root/'vulkan/build-tools/standins', root/'vulkan/mesa/include',
                root/'translator/crates/tvk-m2v', root/'metal', root/'vulkan/driver', root/'vulkan/big']
    subprocess.run([tools/'clang.exe', *flags, *('-I'+str(p) for p in includes),
                    root/'metal/TVKMetal.m', here/'tests.m'], cwd=tmp, env=env, check=True)
    print('Objective-C syntax passed with local stand-ins only.')

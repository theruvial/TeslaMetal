"""Stage a subset of Mesa f4a7eabe and run generators here, never on the Mac."""
from pathlib import Path
import os,sys,re,shutil,subprocess
r=Path.cwd()
src=r.parent/'src/mesa'
dest=r/'mesa'
gen=r/'generated'
os.environ.update(PYTHONDONTWRITEBYTECODE='1',PYTHONUTF8='1',PYTHONHASHSEED='0')
def copy(p):
    d=dest/p.relative_to(src)
    d.parent.mkdir(exist_ok=True,parents=True)
    shutil.copyfile(p,d)
for p in ['VERSION','AGENTS.md']:
    copy(src/p)
for d in 'include licenses src/c11 src/gallium/drivers/nouveau src/gallium/include src/gallium/auxiliary src/nouveau/drm src/compiler src/util src/vulkan/runtime src/vulkan/util src/vulkan/wsi src/mesa/main'.split():
    for p in (src/d).rglob('*'):
        if p.is_file() and (p.suffix in ('.h','.hpp','.inl','.inc') or d=='licenses' or p.name.startswith(('LICENSE','COPYING'))):
            copy(p)
def selected(d,pattern=r"'([^']+?\.c)'",exclude='^$',before=None):
    content=(src/'src'/d/'meson.build').read_text('utf8').split(before)[0] if before else (src/'src'/d/'meson.build').read_text('utf8')
    for f in re.findall(pattern,content):
        p=src/'src'/d/f
        if p.is_file() and not re.search(exclude,f): copy(p)
for pattern in ['src/vulkan/runtime/vk_meta*.c','src/vulkan/runtime/rmv/*','src/util/build_id.c','src/util/u_qsort.cpp']:
    for p in src.glob(pattern): copy(p)
for p in (src/'src/gallium/drivers/nouveau/codegen').glob('nv50_ir*.cpp'): copy(p)
for f in 'gallium/auxiliary/tgsi/tgsi_from_mesa.c compiler/glsl_types.c compiler/shader_enums.c c11/impl/time.c c11/impl/threads_posix.c util/blake3/blake3.c util/blake3/blake3_dispatch.c util/blake3/blake3_portable.c'.split():
    p=src/'src'/f
    if p.exists(): copy(p)
selected('compiler/nir',exclude='stub|tests/')
selected('compiler/spirv',exclude='spirv2nir|bindgen|tests/')
selected('vulkan/runtime',exclude='rmv/|drm_syncobj|android|texcompress|acceleration|meta_|vk_meta.c|video|tests/')
selected('vulkan/util')
selected('util/format',exclude='tests|neon')
selected('util',exclude='^((anon_file|build_id|compress|thread_sched|disk_cache.*|fossilize_db|os_file_notify|os_memory_fd|os_socket|mesa_cache.*|cache_ops_(?!null).*|xmlconfig|u_sync_provider|u_debug_stack|u_debug_symbol|streaming-load-memcpy|parson|u_shader_variant_cache)\.c|perf/|tests/)')
print('staged',flush=True)
for d in ['generated/compiler','generated/src/compiler/spirv','build-tools/logs']:
    (r/d).mkdir(parents=True,exist_ok=True)
for script in ['generate','genbuiltin','genfmt','genspirv']:
    s=(r.parent/'wired-build/scripts'/(script+'.py')).read_text()
    s=s.replace("PROJ + r'\\wired-build", "PROJ + r'\\real-driver").replace('\\logs','\\build-tools\\logs').replace('\\standins','\\build-tools\\standins')
    s=s.replace('r = subprocess.run(', 'r = subprocess.run(check=True, args=')
    exec(s, {})
def run(d,script,*args,out=None):
    cwd=src/'src'/d
    print(script,flush=True)
    res=subprocess.run([sys.executable,script,*args],cwd=cwd,check=True,stdout=subprocess.PIPE)
    if out: (gen/out).write_bytes(res.stdout)
for n in ['nir_opcodes_c','nir_constant_expressions']:
    run('compiler/nir',n+'.py',out='nir/'+n.removesuffix('_c')+'.c')
for n in ['nir_intrinsics_c','nir_opt_algebraic']:
    run('compiler/nir',n+'.py','--out',gen/'nir'/(n.removesuffix('_c')+'.c'))
run('compiler','builtin_types_c.py',gen/'compiler/builtin_types.c')
for n,f in [('vtn_gather_types.c','spirv.core.grammar.json'),('vtn_generator_ids.h','spir-v.xml')]:
    run('compiler/spirv',n.replace('.','_')+'.py',f,gen/'src/compiler/spirv'/n)
for n in ['vk_dispatch_trampolines','vk_physical_device_spirv_caps','vk_synchronization_helpers','vk_format_info']:
    opts=['--out-h',gen/'runtime'/(n+'.h')] if n in ['vk_dispatch_trampolines','vk_format_info'] else []
    run('vulkan/runtime' if n=='vk_format_info' else 'vulkan/util',n+'_gen.py','--xml',src/'src/vulkan/registry/vk.xml','--out-c',gen/'runtime'/(n+'.c'),*opts)
run('util/format','u_format_table.py','u_format.yaml',out='util/u_format_table.c')
run('util/format','u_format_table.py','u_format.yaml','--header',out='util/u_format_pack.h')
run('util','format_srgb.py',out='util/format_srgb.c')
for n in ['u_format_gen.h','u_format_pack.h']:
    (gen/'src/util/format').mkdir(parents=True,exist_ok=True)
    shutil.copyfile(gen/'util'/n,gen/'src/util/format'/n)

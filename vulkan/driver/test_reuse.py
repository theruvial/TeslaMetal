"""Exercise real NV50 state emission without a Mac, shader compiler or channel."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = Path(os.environ.get('TVK_TEST_ROOT',here.parent))
tools = Path(os.environ.get('CLANG_BIN','C:/Program Files/LLVM/bin'))
cases = root.parent/'tests/cases/manifest.jsonl'
factors = 'Zero One SourceColor OneMinusSourceColor DestinationColor OneMinusDestinationColor SourceAlpha OneMinusSourceAlpha DestinationAlpha OneMinusDestinationAlpha BlendColor OneMinusBlendColor BlendAlpha OneMinusBlendAlpha SourceAlphaSaturated'.split()
rows = []
for line in cases.read_text().splitlines():
    item = json.loads(line)
    text = item['varies']
    if item['family']=='blend' and text.endswith('=Zero, op=Add') and text.startswith(('sourceRGBBlendFactor=', 'destinationRGBBlendFactor=')):
        v = factors.index(text.split('=')[1].split(',')[0])
        rows.append((v,0) if text.startswith('source') else (0,v))
assert len(rows)==30
frame = (root.parent/'metal/tests/frame118.inc').read_text()
assert '(j%19)*64,(j/19)*128,48,96' in frame and 'p<4?1u:38u' in frame
source = (root/'build-tools/build.py').read_text()
includes = source.split('includes="""')[1].split('"""')[0].split()
flags = ['-std=gnu11','-DTVK_CROSS','-Ibuild-tools/standins','-ffreestanding','-U_MSC_VER',
         '-U_WIN32','-U_WIN64','-D__APPLE__','-O2','-DNDEBUG','-DMESA_VK_LOG=0',
         '-DHAVE_STRUCT_TIMESPEC','-DHAVE_PTHREAD','-D_GNU_SOURCE','-DHAVE_POSIX_MEMALIGN',
         '-DHAVE_ALLOCA_H','-DHAVE_STRNDUP','-DHAVE_TIMESPEC_GET','-DHAVE_CLOCK_GETTIME',
         '-DVK_USE_PLATFORM_METAL_EXT','-DVK_USE_PLATFORM_MACOS_MVK','-Werror','-Wno-override-init']
with tempfile.TemporaryDirectory(dir=here) as tmp:
    meta = (here/'tvk_meta.c').read_text(encoding='utf8')
    query = (here/'tvk_query.c').read_text(encoding='utf8')
    def function(text, prefix):
        start = text.rindex(prefix)
        return text[start:text.index('\n}', start)+2]+'\n'
    Path(tmp,'boundaries.inc').write_text(
        meta[meta.index('struct tvk_meta_save {'):meta.index('void\ntvk_meta_blit(')] +
        function(query,'struct tvk_query_pool {').strip()+';\n' +
        function(query,'VK_DEFINE_NONDISP_HANDLE_CASTS(tvk_query_pool').split('\n')[0]+'\n' +
        function(query,'static void\nquery_get(') +
        function(query,'VKAPI_ATTR void VKAPI_CALL\ntvk_CmdWriteTimestamp2('),encoding='utf8')
    exe = Path(tmp)/'reuse.exe'
    Path(tmp,'blend.inc').write_text(','.join('{%d,%d}' % row for row in rows))
    env = dict(os.environ,TEMP=tmp,TMP=tmp,TMPDIR=tmp)
    subprocess.run([tools/'clang.exe',*flags,'-I'+tmp,*['-I'+p for p in includes],
                    here/'checks/reuse.c','-o',exe],env=env,cwd=root,check=True)
    subprocess.run([exe],env=env,cwd=tmp,check=True)

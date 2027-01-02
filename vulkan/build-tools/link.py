"""Resolve only absent weak Vulkan implementations dynamically on Monterey."""
from pathlib import Path
import ctypes
import re
import subprocess as sp

def missing_symbols(lines):
    defined, strong, weak = set(), set(), set()
    for line in lines:
        # Not "non-external": a static function cannot be what another file refers to (review 2027-01-01).
        m = re.search(r'(?<![-\w])external\s+(\S+)', line)
        if not m:
            continue
        symbol = m[1]
        if '(undefined)' not in line:
            defined.add(symbol)
        elif 'weak external' in line:
            weak.add(symbol)
        else:
            strong.add(symbol)
    return sorted(strong-defined), sorted(weak-defined-strong)

def link(objects, output):
    dest = (output / 'libvulkan_tesla.dylib')
    table = (output / 'mesa-symbols.txt')
    with table.open('w') as stream:
        sp.run(['nm','-m',*objects],stdout=stream,check=True)
    strong, weak = missing_symbols(table.read_text().splitlines())
    for group, names in [('required',strong),('weak',weak)]:
        (output / ('mesa-'+group+'.txt')).write_text('\n'.join(names)+'\n')
        print(group,len(names),flush=True)
    if '_tvk_CreateSharedSwapchainsKHR' not in weak or '_tvk_AcquireNextImageKHR' in weak:
        raise RuntimeError('Unexpected WSI symbol resolution')
    for name in weak:
        if not re.fullmatch(r'_(tvk|vk_common|vk_cmd_enqueue)_[A-Za-z0-9_]+',name):
            raise RuntimeError('Unexpected weak import '+name)
    sp.run(['clang++','-target','x86_64-apple-macos12','-march=core2','-dynamiclib',
            '-Wl,-install_name,@rpath/'+dest.name,*objects,
            *['-Wl,-U,'+symbol for symbol in weak],
            '-framework','IOKit','-framework','CoreFoundation',
            '-framework','AppKit','-framework','QuartzCore','-framework','CoreVideo',
            '-framework','IOSurface','-o',dest],check=True)
    lib = ctypes.CDLL(str(dest.resolve()))
    if lib.tvk_missing_slot_is_null() != 1:
        raise RuntimeError('Incorrect WSI entry points')
    print('ICD loaded. WSI slots checked.',flush=True)

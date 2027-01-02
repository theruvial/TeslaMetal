#!/usr/bin/env python3
"""heaps must not refuse the CPU cache mode hint.

Two gates refuse it today, on a device whose only memory is coherent host
RAM (every resource answers MTLCPUCacheModeDefaultCache):
  1. -[TVDevice newHeapWithDescriptor:] refuses any descriptor whose
     cpuCacheMode is not DefaultCache (TVKMetal.m).
  2. heapOptions() refuses resource options carrying MTLResourceCPUCacheMode
     bits, so heapBufferSizeAndAlignWithLength:options: answers {0,0} and
     heap allocations return nil for the same hint (HeapAllocation.inc).

The table at the end compiles the real heapOptions (clang and lld-link from
CLANG_BIN or PATH) and asks it about the public MTLResourceOptions bit layout.

Usage: test_heap_cachemode.py <project-root>
Exit 0 = PASS, 1 = FAIL (fails on the older code)."""
import _ctypes, ctypes, os, pathlib, re, shutil, subprocess, sys, tempfile

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
tvk = (root / "metal/TVKMetal.m").read_text(errors="replace")
heap = (root / "metal/HeapAllocation.inc").read_text(errors="replace")
bad = 0

# --- Gate 1: the heap descriptor refusal -----------------------------------
m = re.search(r"-\s*\(id<MTLHeap>\)newHeapWithDescriptor:.*?return refuse", tvk, re.S)
assert m, "newHeapWithDescriptor: not found in TVKMetal.m"
# Strip comment lines: only the refusal condition itself is evidence.
cond = "\n".join(line for line in m.group(0).splitlines()
                 if not line.strip().startswith("//"))
if "cpuCacheMode" in cond:
    print("FAIL: newHeapWithDescriptor: still refuses a non-default cpuCacheMode")
    bad += 1
else:
    print("OK: newHeapWithDescriptor: no longer refuses cpuCacheMode")
for guard in ("64*1024*1024", "MTLHeapTypePlacement", "MTLStorageModePrivate"):
    if guard in cond:
        print(f"OK: heap guard kept: {guard}")
    else:
        print(f"FAIL: heap guard lost: {guard}")
        bad += 1

# --- Gate 2: heapOptions allowed-mask ---------------------------------------
m = re.search(r"static BOOL heapOptions\(MTLResourceOptions o\)\{(.*?)\n\}", heap, re.S)
assert m, "heapOptions not found in HeapAllocation.inc"
body = m.group(1)
mask = re.search(r"!\(o&~\(([^)]*)\)\)", body)
assert mask, "allowed-mask expression not found in heapOptions"
allowed = mask.group(1)
if "MTLResourceCPUCacheModeMask" in allowed:
    print("OK: heapOptions allows MTLResourceCPUCacheModeMask bits")
else:
    print("FAIL: heapOptions still refuses options carrying CPU cache mode bits")
    bad += 1
if "MTLResourceStorageModeMask" in allowed and "MTLResourceHazardTrackingModeMask" in allowed:
    print("OK: heapOptions still allows storage-mode and hazard-tracking bits only beyond that")
else:
    print("FAIL: heapOptions allowed-mask changed shape unexpectedly")
    bad += 1

# --- The real heapOptions, compiled and asked -------------------------------
# Until 2027-01-01 this part only did arithmetic on its own constants and could not fail.
# CPUCacheMode is bits 0-3 (WriteCombined 1), StorageMode bits 4-7 (Shared 0, Managed 1,
# Private 2, Memoryless 3), HazardTracking bits 8-9.
TABLE = [
    (0x000, 1, "Shared"),
    (0x001, 1, "Shared|WriteCombined"),
    (0x121, 1, "Private|WriteCombined|Untracked"),
    (0x010, 0, "Managed"),
    (0x030, 0, "Memoryless"),
    (0x400, 0, "an unknown bit"),
]
source = """
typedef unsigned long long NSUInteger; typedef NSUInteger MTLResourceOptions; typedef int BOOL;
enum { MTLResourceCPUCacheModeMask = 0xF, MTLResourceStorageModeMask = 0xF0,
       MTLResourceHazardTrackingModeMask = 0x300, MTLResourceStorageModeShared = 0,
       MTLResourceStorageModePrivate = 0x20 };
""" + re.search(r"static BOOL heapOptions\(MTLResourceOptions o\)\{.*?\n\}", heap, re.S).group(0) + """
__declspec(dllexport) int ask(unsigned o) { return heapOptions(o); }
"""
folder = os.environ.get("CLANG_BIN")
clang, link = (shutil.which(name, path=folder or None) for name in ("clang", "lld-link"))
if not (clang and link):
    sys.exit("FAIL: heapOptions NOT CHECKED, no clang and lld-link: set CLANG_BIN")
with tempfile.TemporaryDirectory() as td:
    pathlib.Path(td, "h.c").write_text(source)
    subprocess.run([clang, "-ffreestanding", "-c", "h.c", "-o", "h.obj"], cwd=td, check=True)
    subprocess.run([link, "/dll", "/noentry", "/nodefaultlib", "/out:h.dll", "h.obj"], cwd=td, check=True)
    dll = ctypes.CDLL(str(pathlib.Path(td, "h.dll")))
    for options, want, what in TABLE:
        got = dll.ask(options)
        bad += got != want
        print(f"{'OK' if got == want else 'FAIL'}: heapOptions({what}) = {got}, expected {want}")
    _ctypes.FreeLibrary(dll._handle)

print("FAIL" if bad else "PASS")
sys.exit(1 if bad else 0)

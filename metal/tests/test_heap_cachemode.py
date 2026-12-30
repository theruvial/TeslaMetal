#!/usr/bin/env python3
"""heaps must not refuse the CPU cache mode hint.

Two gates refuse it today, on a device whose only memory is coherent host
RAM (every resource answers MTLCPUCacheModeDefaultCache):
  1. -[TVDevice newHeapWithDescriptor:] refuses any descriptor whose
     cpuCacheMode is not DefaultCache (TVKMetal.m).
  2. heapOptions() refuses resource options carrying MTLResourceCPUCacheMode
     bits, so heapBufferSizeAndAlignWithLength:options: answers {0,0} and
     heap allocations return nil for the same hint (HeapAllocation.inc).

The behavioural table at the end uses the public MTLResourceOptions bit
layout (Apple's public MTLResource.h: CPUCacheMode in bits 0-3,
StorageMode in bits 4-7, HazardTracking in bits 8-9;
MTLCPUCacheModeWriteCombined = 1, MTLStorageModeShared = 2).

Usage: test_heap_cachemode.py <project-root>
Exit 0 = PASS, 1 = FAIL (fails on the older code)."""
import pathlib, re, sys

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

# --- Behavioural table (public constants) ------------------------------------
CPU_CACHE_MASK, STORAGE_MASK, HAZARD_MASK = 0xF, 0xF0, 0x300
WRITE_COMBINED, SHARED = 1, 2 << 4
old_allowed = STORAGE_MASK | HAZARD_MASK
new_allowed = old_allowed | CPU_CACHE_MASK
opts = SHARED | WRITE_COMBINED
old_ok = not (opts & ~old_allowed)
new_ok = not (opts & ~new_allowed)
print(f"options Shared|WriteCombined = 0x{opts:03x}: live heapOptions -> "
      f"{'accept' if old_ok else 'REFUSE'}; patched -> {'accept' if new_ok else 'REFUSE'}")
if old_ok or not new_ok:
    print("FAIL: behavioural table does not show the expected change")
    bad += 1

print("FAIL" if bad else "PASS")
sys.exit(1 if bad else 0)

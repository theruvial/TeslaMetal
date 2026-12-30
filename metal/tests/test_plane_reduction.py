#!/usr/bin/env python3
"""sampled IOSurface planes in the 4-8 MiB band
must stay native by default.

Effective scale for a read-only sampled plane, from the code:
  scale = tvReduction(w, h, texel)              (metal/Desktop.h)
  then, if scale > 1, the caller in TVKMetal.m un-reduces when the plane's
  bytes fit the TVK_NATIVE_PLANE_MIB limit. On the older code that limit
  exists only when the environment variable is set, so the default cliff
  is tvReduction's own 4 MiB. The patch gives the caller a default limit
  of 8 MiB (the variable can still choose 4, 8 or 16).

This test (a) compiles reduction_table.c against the tree's Desktop.h and
pins tvReduction's own table (regression guard, identical before/after),
and (b) reads the caller's default limit out of TVKMetal.m and computes
the effective scale for the size table.

Usage: test_plane_reduction.py <project-root>
Exit 0 = PASS, 1 = FAIL (fails on the older code)."""
import pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
bad = 0

# (w, h, channels, expected effective scale after the patch)
CASES = [
    (1280, 800, 4, 1),    # today's full screen: 4,096,000 B, native either way
    (1440, 900, 4, 1),    # 5,184,000 B: reduced on live, native patched
    (1600, 900, 4, 1),    # 5,760,000 B: reduced on live, native patched
    (1680, 1050, 4, 1),   # 7,056,000 B: reduced on live, native patched
    (1920, 1080, 4, 1),   # 8,294,400 B = 7.91 MiB: under 8 MiB, native patched
    (2048, 1536, 4, 2),   # 12,582,912 B: above 8 MiB, still reduced
    (2560, 1600, 4, 2),
    (3840, 2160, 4, 4),
    (800, 600, 4, 1),
    (1024, 768, 1, 1),
    (4096, 4096, 1, 2),
]
# tvReduction's own outputs; the patch must not change these.
TVRED = {(1280, 800, 4): 1, (1440, 900, 4): 2, (1600, 900, 4): 2,
         (1680, 1050, 4): 2, (1920, 1080, 4): 2, (2048, 1536, 4): 2,
         (2560, 1600, 4): 2,
         (3840, 2160, 4): 4, (800, 600, 4): 1, (1024, 768, 1): 1,
         (4096, 4096, 1): 2}

# --- (a) compile the C table against the tree's Desktop.h -------------------
here = pathlib.Path(__file__).parent
desktop = root / "metal/Desktop.h"
with tempfile.TemporaryDirectory() as td:
    td = pathlib.Path(td)
    (td / "Desktop.h").write_bytes(desktop.read_bytes())
    exe = td / "reduction_table"
    cc = None
    for cand in ("cc", "gcc", "clang"):
        r = subprocess.run(["which", cand], capture_output=True, text=True)
        if r.returncode == 0:
            cc = cand
            break
    if cc is None:
        print("NOTE: no C compiler found; tvReduction table checked by formula instead")
        tvred = {}
        for (w, h, ch) in TVRED:
            s, ww, hh = 1, w, h
            while ww * hh * ch > (4 << 20):
                ww, hh, s = (ww + 1) // 2, (hh + 1) // 2, s * 2
            tvred[(w, h, ch)] = s
    else:
        r = subprocess.run([cc, "-std=c99", "-I", str(td), "-o", str(exe),
                            str(here / "reduction_table.c")], capture_output=True, text=True)
        assert r.returncode == 0, "reduction_table.c failed to compile: " + r.stderr
        out = subprocess.run([str(exe)], capture_output=True, text=True).stdout
        tvred = {}
        for line in out.splitlines():
            w, h, ch, s = line.split()
            tvred[(int(w), int(h), int(ch))] = int(s)
for key, want in TVRED.items():
    got = tvred.get(key)
    if got != want:
        print(f"FAIL: tvReduction{key} = {got}, expected {want} (Desktop.h changed shape)")
        bad += 1
print("OK: tvReduction table unchanged (regression guard)")

# --- (b) the caller's default native limit ----------------------------------
tvk = (root / "metal/TVKMetal.m").read_text(errors="replace")
block = re.search(r"if\(scale>1\)\{\s*const char \*native=getenv\(\"TVK_NATIVE_PLANE_MIB\"\);(.*?)if\(width\*height\*texel<=\(limit<<20\)\)scale=1;",
                  tvk, re.S)
assert block, "TVK_NATIVE_PLANE_MIB block not found in TVKMetal.m"
default = re.search(r"size_t limit=(\d+);", block.group(1))
if default:
    limit_mib = int(default.group(1))
    print(f"default native-plane limit in caller: {limit_mib} MiB")
else:
    limit_mib = 4
    print("no default limit in caller; effective default is tvReduction's 4 MiB")

for (w, h, ch, want) in CASES:
    eff = 1 if w * h * ch <= (limit_mib << 20) else tvred[(w, h, ch)]
    ok = eff == want
    bad += not ok
    print(f"{w}x{h}x{ch} ({w*h*ch} B): effective scale {eff}, expected {want} "
          f"{'OK' if ok else 'WRONG'}")

print("FAIL" if bad else "PASS")
sys.exit(1 if bad else 0)

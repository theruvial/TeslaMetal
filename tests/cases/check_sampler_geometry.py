#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline guard for the sampler corner geometry in cases.m.

run_sampler evaluates the case's uv affine at the FULL fullscreen
triangle's vertices, expressed in the harness's continuous pixel
coordinates (the same coordinates in which ref3.h's sampler_expected
evaluates u = f0 + f2*(px+0.5) per pixel: pixel centres sit at k+0.5,
and the runner's affine evaluation adds that +0.5 itself).

The vertex pixel positions are DERIVED here from the FULL definition
in cases.m and the viewport size in ref3.h, using the inverse of the
viewport mapping ref3.h itself uses per pixel
(ref3.h: xn = (px+0.5)*2/TVK_W - 1, yn = 1 - (py+0.5)*2/TVK_H):

    px = (x + 1) / 2 * TVK_W
    py = (1 - y) / 2 * TVK_H

Sanity anchor: this derivation reproduces the runner's existing vx
{0, 128, 0} from FULL's x coordinates exactly, which validates the
mapping; applied to y it gives {48, 48, -48} for FULL's {-1, -1, 3}.
(The pre-fix vy had -96 for the third vertex: (1-3)*TVK_H, the /2
dropped -- clip Y=3 is pixel row -48, not -96.)

This script parses FULL, vx, vy and the comment's claimed vertex
positions out of cases.m, and TVK_W/TVK_H out of ref3.h, and asserts
all four agree with the derivation -- so the constants, the comment
and FULL cannot drift apart again without this check failing.

Usage: python check_sampler_geometry.py [cases-dir]
  cases-dir defaults to this script's own directory.
Exit: 0 = agree, 1 = drift (differences printed).
"""
import re
import sys
from pathlib import Path


def fail(msg):
    print("FAIL: " + msg)
    return 1


def main():
    d = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent
    src = (d / "cases.m").read_text()
    ref = (d / "ref3.h").read_text()

    m = re.search(r"enum\s*\{\s*TVK_W\s*=\s*(\d+),\s*TVK_H\s*=\s*(\d+)\s*\}", ref)
    if not m:
        return fail("TVK_W/TVK_H enum not found in ref3.h")
    W, H = int(m.group(1)), int(m.group(2))

    m = re.search(
        r"FULL\[3\]\[4\]\s*=\s*\{\s*\{([^}]*)\},\s*\{([^}]*)\},\s*\{([^}]*)\}\s*\}",
        src)
    if not m:
        return fail("FULL definition not found in cases.m")
    full = [[float(v) for v in g.split(",")] for g in m.groups()]

    m = re.search(
        r"const double vx\[3\]\s*=\s*\{([^}]*)\},\s*vy\[3\]\s*=\s*\{([^}]*)\}",
        src)
    if not m:
        return fail("vx/vy constants not found in cases.m")
    vx = [float(v) for v in m.group(1).split(",")]
    vy = [float(v) for v in m.group(2).split(",")]

    m = re.search(
        r"vertices sit at pixel coords \(([^)]*)\),\s*\(([^)]*)\),\s*(?:\*\s*)?\(([^)]*)\)",
        src)
    if not m:
        return fail("vertex-coords comment not found in cases.m")
    comment = [[float(v) for v in g.split(",")] for g in m.groups()]

    derived = [((v[0] + 1.0) / 2.0 * W, (1.0 - v[1]) / 2.0 * H) for v in full]
    dvx = [p[0] for p in derived]
    dvy = [p[1] for p in derived]

    rc = 0
    if vx != dvx:
        rc = fail("vx %s != derived from FULL %s" % (vx, dvx))
    if vy != dvy:
        rc = fail("vy %s != derived from FULL %s" % (vy, dvy))
    for i, (cx, cy) in enumerate(comment):
        if [cx, cy] != [dvx[i], dvy[i]]:
            rc = fail("comment vertex %d (%s,%s) != derived (%s,%s)"
                      % (i, cx, cy, dvx[i], dvy[i]))
    if rc == 0:
        print("PASS: FULL %s at %dx%d -> vx %s, vy %s; comment agrees"
              % ([(v[0], v[1]) for v in full], W, H, dvx, dvy))
    return rc


if __name__ == "__main__":
    sys.exit(main())

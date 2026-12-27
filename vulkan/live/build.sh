#!/bin/bash
# Called from the source root with a new, empty output directory.
set -euo pipefail
out=$1
python3 -B build-tools/build.py --output "$out"
flags=(-target x86_64-apple-macos12 -march=core2 -O2 -Wall -Wextra -Imesa/include)
clang "${flags[@]}" features/run.c -o "$out/tvk-features"
clang "${flags[@]}" -fobjc-arc live/main.m -framework AppKit -framework QuartzCore -o "$out/tvk-live"
# The quad present guard, then the measuring programs.
clang "${flags[@]}" big/probe.c -o "$out/tvk-present-probe"
clang "${flags[@]}" big/bench.c -o "$out/tvk-bench"
clang "${flags[@]}" big/surface_bench.c -framework IOSurface -framework CoreFoundation -o "$out/tvk-surface-bench"
clang "${flags[@]}" -fobjc-arc -Ilive big/full.m -framework AppKit -framework QuartzCore -o "$out/tvk-full"

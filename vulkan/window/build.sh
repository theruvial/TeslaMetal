#!/bin/bash
# CLT only. Consume a completed readback without linking Mesa.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
clang -target x86_64-apple-macos12 -march=core2 -Wall -Wextra -O2 -fobjc-arc \
    window/main.m window/frame.c -o build/tvk-window \
    -framework AppKit -framework IOSurface -framework QuartzCore -framework CoreFoundation

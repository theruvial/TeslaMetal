#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
clang -target x86_64-apple-macos12 -march=core2 -O2 -Wall -Wextra -std=gnu11 \
  -Icore -Iinclude -Ibackend raw/raw.c raw/main.c backend/tvk*.c \
  -framework IOKit -framework CoreFoundation -framework IOSurface -o build/tvk-raw

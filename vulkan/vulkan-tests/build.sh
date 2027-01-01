#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
clang -target x86_64-apple-macos12 -march=core2 -O2 -Wall -Wextra -Imesa/include vulkan-tests/run.c -o build/tvk-vulkan
clang -target x86_64-apple-macos12 -march=core2 -O2 -Wall -Wextra -Wno-unused-variable -Imesa/include vulkan-tests/fault.c -o build/tvk-metal-vkfault

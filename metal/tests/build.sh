#!/bin/bash
# Run from the source root after building libTVKMetal.
set -eu
flags=(-arch x86_64 -mmacosx-version-min=12.0 -std=c11 -O2 -fobjc-arc -fblocks -Wall -Wextra
       -Wno-unused-function -Imetal -Lbuild -lTVKMetal -Wl,-rpath,@executable_path
       -framework Metal -framework Foundation -framework QuartzCore)
xcrun clang "${flags[@]}" metal/tests/tests.m -framework IOSurface -framework CoreFoundation -o build/tvk-metal-tests
xcrun clang "${flags[@]}" metal/tests/chip_review.m -o build/tvk-metal-chip-review
xcrun clang "${flags[@]}" -framework AppKit metal/tests/demo.m metal/tests/surface.m -o build/tvk-metal-cube

xcrun clang -arch x86_64 -mmacosx-version-min=12.0 -O2 -Wall metal/tests/cache_test.c -o build/tvk-metal-cache-test

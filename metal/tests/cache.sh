#!/bin/bash
# SPDX-License-Identifier: MIT
# Test Mac only. Run from the source root with the same privileges as the GPU probes.
set -eu
TVK_CACHE_DIR=$(mktemp -d /private/tmp/tvk-reuse.XXXXXX)
export TVK_CACHE_DIR
echo "Isolated test directory $TVK_CACHE_DIR"
./build/tvk-metal-cache-test
./build/tvk-metal-tests alpha
set -- "$TVK_CACHE_DIR"/tvk-v1-*.bin
test "$#" = 1 && test -s "$1" || exit 1
TVK_DEBUG_CACHE=1 ./build/tvk-metal-tests alpha 2>"$TVK_CACHE_DIR/hits.log"
grep -q 'de la cach' "$TVK_CACHE_DIR/hits.log"
printf 'broken' > "$1"
./build/tvk-metal-tests alpha
test "$(wc -c < "$1")" -gt 64
TVK_CACHE_DIR="" ./build/tvk-metal-tests alpha

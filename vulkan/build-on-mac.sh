#!/bin/bash
# A kernel-only build must remain usable when the experimental ICD fails.
set -euo pipefail
cd "$(dirname "$0")"
if [[ "${1:-all}" == live ]]; then
    # Keep the loader path relative and never reuse an old dylib.
    run=$(mktemp -d ./live-run.XXXXXX)
    mkdir "$run/build"
    bash live/build.sh "$run/build" 2>&1 | tee "$run/build/live.log"
    echo "Live programs ready. Run from $run"
    exit 0
fi
mkdir -p build
case "${1:-all}" in
    all) parts=(kext raw build-tools vulkan-tests window) ;;
    kext) parts=(kext raw) ;;
    vulkan) parts=(build-tools vulkan-tests window) ;;
    *) exit 2 ;;
esac
(
    for part in "${parts[@]}"; do
        echo "Building $part"
        bash "$part/build.sh" || exit $?
    done
) 2>&1 | tee "build/build-$(date +%Y%m%d-%H%M%S)-$$.log"

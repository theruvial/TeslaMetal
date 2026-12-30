#!/bin/bash
# Run on the Mac. Compiles and links only: nothing here opens the driver or the GPU.
#   ./build-on-mac.sh metal         Vulkan library, translator, Metal layer, tests, demo (into build/)
#   ./build-on-mac.sh metal layer   the same, keeping the Vulkan library already in build/
#   ./build-on-mac.sh live          the Vulkan live programs (vulkan/build-on-mac.sh live)
#   ./build-on-mac.sh kext          the kernel extension and raw tool; does not load anything
set -euo pipefail
cd "$(dirname "$0")"
case "${1:-}" in
    live|kext) exec bash vulkan/build-on-mac.sh "$1" ;;
    metal) ;;
    *) echo "usage: build-on-mac.sh metal [layer]|live|kext" >&2; exit 2 ;;
esac
mkdir -p build
if [[ "${2:-}" != layer ]]; then
    rm -f build/libvulkan_tesla.dylib
    (cd vulkan && python3 -B build-tools/build.py ${TVK_REUSE:+--reuse} --output ../build)
fi
[[ -f build/libvulkan_tesla.dylib ]] || { echo "build/libvulkan_tesla.dylib is missing" >&2; exit 1; }
rm -f build/*TVKMetal*.dylib build/libtvk_m2v.dylib build/tvk-metal-*
arch=(-arch x86_64 -mmacosx-version-min=12.0 -march=core2)
common=("${arch[@]}" -O2 -fobjc-arc -fblocks -Wall -Wextra -Wno-unused-function -Wl,-rpath,@loader_path)
# TVK_WATCH=1 adds a time and memory report every five seconds (metal/Watch.inc).
[[ -z "${TVK_WATCH:-}" ]] || common+=(-DTVK_WATCH)
[[ -z "${TVK_TIMELINE:-}" ]] || common+=(-DTVK_TIMELINE)
# On by default since 2026-12-30: waits for finished work and tries once more when graphics memory is full
# (a refused picture made WindowServer stop when a video opened). TVK_PRESSURE=0 leaves it out.
[[ "${TVK_PRESSURE:-1}" == 0 ]] || common+=(-DTVK_PRESSURE)
inc=(-Ivulkan/mesa/include -Itranslator/crates/tvk-m2v -Imetal -Ivulkan/driver -Ivulkan/big)
# The translator keeps its own dynamic library because of its licence (GPL/LGPL).
clang "${arch[@]}" -dynamiclib -Wl,-force_load,translator/libtvk_m2v.a \
    '-Wl,-exported_symbol,_tvk_m2v_*' -install_name @rpath/libtvk_m2v.dylib -o build/libtvk_m2v.dylib
# The presenter the Vulkan library also builds, under other class names so one process
# can hold both, and with weak references so a layer can own its presenter.
clang "${arch[@]}" -O2 -fobjc-arc -fblocks -Wall -Wextra -Wno-unused-function "${inc[@]}" \
    -DTVKGPUPresenter=TVKMetalPresenter -DTVKGPUTick=TVKMetalTick -DTVK_LAYER_REF=__weak \
    -c vulkan/driver/tvk_layer.m -o build/metal-presenter.o
clang "${common[@]}" "${inc[@]}" -dynamiclib metal/TVKMetal.m build/metal-presenter.o build/libtvk_m2v.dylib \
    -Wl,-exported_symbol,_TVKMetalCreateDevice -Wl,-exported_symbol,_TVKMetalCreateLayer -Wl,-exported_symbol,_TVKMetalSetPublicDevice -Wl,-exported_symbol,_TVKMetalDelayPanelSchedule \
    -install_name @rpath/libTVKMetal.dylib -framework Foundation -framework Metal \
    -framework QuartzCore -framework CoreGraphics -framework AppKit -framework IOSurface -framework IOKit \
    -framework CoreVideo -o build/libTVKMetal.dylib
clang "${common[@]}" "${inc[@]}" -dynamiclib metal/Insert.m build/libTVKMetal.dylib \
    -install_name @rpath/libTVKMetalInsert.dylib -framework Foundation -framework Metal \
    -o build/libTVKMetalInsert.dylib
# Included in TVKMetal.m and tests.m. Catch incomplete source bundles before the probes.
for part in Heap HeapAllocation Events EventCommands Queue Pass Blend Texture Stencil PipelineCache Linked Stitch Lazy Watch tests/compositor tests/round2; do
    test -r "metal/$part.inc" || { echo "missing metal/$part.inc" >&2; exit 1; }
done
bash metal/tests/build.sh
clang "${arch[@]}" -O2 -Wall -Wextra "${inc[@]}" metal/tests/translate.c build/libtvk_m2v.dylib \
    -Wl,-rpath,@loader_path -o build/tvk-metal-translate
./build/tvk-metal-translate
clang "${common[@]}" "${inc[@]}" metal/tests/descriptors.m build/libTVKMetal.dylib build/libtvk_m2v.dylib -framework Foundation -framework Metal \
    -o build/tvk-metal-descriptors
./build/tvk-metal-descriptors
echo "Built build/. No GPU access was made."

#!/bin/bash
# No operand may overflow its field (see half_registers.c). Linux or WSL with GCC.
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cp -r generated mesa "$work"
mkdir -p "$work"/{driver,backend,obj}
cp driver/*.h driver/tvk_shader.c driver/tvk_format.c driver/checks/half_registers.c "$work/driver"
cp backend/*.h "$work/backend"
cd "$work"
export flags="-O0 -ffunction-sections -fdata-sections -DHAVE_SYSCONF -DHAVE_SC_PHYS_PAGES -DHAVE_ENDIAN_H -DNDEBUG -D_GNU_SOURCE -DHAVE_STRUCT_TIMESPEC -DHAVE_PTHREAD -DHAVE_POSIX_MEMALIGN -DHAVE_ALLOCA_H -DHAVE_STRNDUP -DHAVE_TIMESPEC_GET -DHAVE_CLOCK_GETTIME -DMESA_VK_LOG=0 -DBLAKE3_NO_AVX2 -DBLAKE3_NO_AVX512 -DBLAKE3_NO_SSE2 -DBLAKE3_NO_SSE41"
for path in generated/{tesla,runtime,util,nir,src,compiler,src/compiler/spirv} mesa/{include,src,src/gallium/{include,auxiliary,drivers/nouveau},src/nouveau/drm,src/vulkan/{runtime,util,wsi},src/compiler{,/nir,/spirv},src/util{,/format}} driver backend; do
    flags+=" -I$path"
done
gcc $flags -c driver/half_registers.c -o obj/main.o
gcc $flags -c driver/tvk_format.c -o obj/format.o
gcc $flags -c mesa/src/vulkan/util/vk_format.c -o obj/vk_format.o
find mesa/src/{compiler,util} generated/{compiler,nir,src,util} -name '*.c' | xargs -P8 -n1 bash -c 'gcc $flags -c "$0" -o "obj/${0//\//_}.o"'
gcc $flags -c mesa/src/gallium/auxiliary/tgsi/tgsi_from_mesa.c -o obj/tgsi.o
find mesa/src/gallium/drivers/nouveau/codegen -name '*.cpp' | xargs -P6 -n1 bash -c 'g++ -std=gnu++17 -fno-rtti -fno-exceptions $flags -c "$0" -o "obj/${0##*/}.o"'
g++ -Wl,--gc-sections obj/*.o -lm -pthread -o probe
./probe

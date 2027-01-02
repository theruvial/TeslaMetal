#!/bin/bash
# bash screen/build.sh VULKAN_SOURCE_DIR (the folder that holds kext/display.h, include and core). On the test Mac.
set -euo pipefail
[[ $# == 1 ]] || { echo "usage: bash screen/build.sh VULKAN_DIR" >&2; exit 2; }
vulkan=$(cd "$1" && pwd)
cd -P "$(dirname "$0")/.."
[[ -f $vulkan/kext/display.h ]] || exit 1
sdk=/Library/Developer/CommandLineTools/SDKs/MacOSX12.3.sdk
headers="$sdk/System/Library/Frameworks/Kernel.framework/Headers"
resource=$(xcrun clang -print-resource-dir)
runtime="$resource/lib/darwin/libclang_rt.cc_kext.a"
if [[ ! -f "$runtime" ]]; then runtime="$sdk/usr/lib/libcc_kext.a"; fi
[[ -d $headers && -f $runtime ]] || exit 1
mkdir -p build-screen
[[ ! -e build-screen/TVKScreen.kext ]] || { echo "build-screen/TVKScreen.kext exists; move it away first" >&2; exit 1; }
k=build-screen/TVKScreen.kext
mkdir -p "$k/Contents/MacOS"
cp screen/Info.plist "$k/Contents/"
cpu=(-isysroot "$sdk" -arch x86_64 -march=core2 -mno-avx -mmacosx-version-min=12.0)
kernel=(-mkernel -fno-stack-protector -fno-common -nostdinc -DKERNEL -I"$headers" -isystem "$resource/include")
xcrun clang++ "${cpu[@]}" "${kernel[@]}" -std=c++14 -O2 -Wall -Werror=return-type \
    -fapple-kext -fno-exceptions -fno-rtti -I"$vulkan" -I"$vulkan/include" -I"$vulkan/core" -Iscreen \
    -c screen/TVKScreen.cpp -o build-screen/TVKScreen.o
xcrun clang++ "${cpu[@]}" -nostdlib -Wl,-kext build-screen/TVKScreen.o \
    -lkmodc++ -lkmod "$runtime" -o "$k/Contents/MacOS/TVKScreen"
codesign -s - --force "$k"
codesign --verify --strict "$k"
echo "Built $k. Check its links before installing: kmutil libraries -p $k"

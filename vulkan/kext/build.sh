#!/bin/bash
# Invoke at the bundle root, with Monterey CLT and no downloaded tools.
set -eu
cd "$(dirname "$0")/.."
sdk=$(xcrun --sdk macosx --show-sdk-path)
headers="$sdk/System/Library/Frameworks/Kernel.framework/Headers"
resource=$(xcrun clang -print-resource-dir)
runtime="$resource/lib/darwin/libclang_rt.cc_kext.a"
if [[ ! -f "$runtime" ]]; then runtime="$sdk/usr/lib/libcc_kext.a"; fi
test -d "$headers"
test -f "$runtime"
mkdir -p build
k="$PWD/build/TVKGPU.kext"
mkdir -p "$k/Contents/MacOS" build/kext-objects
# Without Windows line endings: macOS would not approve a kext whose plist had them (2027-01-01).
tr -d '\r' <kext/TVKGPU.plist >"$k/Contents/Info.plist"
cpu=(-isysroot "$sdk" -arch x86_64 -march=core2 -mno-avx -mmacosx-version-min=12.0)
common=("${cpu[@]}" -O2 -Wall -Werror=return-type -mkernel -fno-stack-protector -fno-common -nostdinc -DKERNEL -Icore -Iinclude -I"$headers" -isystem "$resource/include")
objects=()
for src in core/tvk_core.c hw/*.c; do
    obj="build/kext-objects/$(basename "$src").o"
    xcrun clang "${common[@]}" -std=c11 -c "$src" -o "$obj"
    objects+=("$obj")
done
xcrun clang++ "${common[@]}" -std=c++14 -fapple-kext -fno-exceptions -fno-rtti -c kext/TVKGPU.cpp -o build/kext-objects/TVKGPU.o
objects+=(build/kext-objects/TVKGPU.o)
xcrun nm -u "${objects[@]}" >build/kext-imports.txt
xcrun clang++ "${cpu[@]}" -nostdlib -Wl,-kext "${objects[@]}" -lkmodc++ -lkmod "$runtime" -o "$k/Contents/MacOS/TVKGPU"
xcrun nm -u "$k/Contents/MacOS/TVKGPU" >build/kext-unresolved.txt
if grep -E '_(gpu_|tvk_)' build/kext-unresolved.txt; then exit 1; fi
codesign -s - --force "$k"
codesign --verify --strict "$k"

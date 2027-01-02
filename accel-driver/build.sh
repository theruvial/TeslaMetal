#!/bin/bash
# A fresh directory prevents installing a previous build after a failed compile.
set -euo pipefail
cd -P "$(dirname "$0")"
sdk=/Library/Developer/CommandLineTools/SDKs/MacOSX12.3.sdk
headers="$sdk/System/Library/Frameworks/Kernel.framework/Headers"
resource=$(xcrun clang -print-resource-dir)
runtime="$resource/lib/darwin/libclang_rt.cc_kext.a"
if [[ ! -f "$runtime" ]]; then runtime="$sdk/usr/lib/libcc_kext.a"; fi
[[ -d $headers && -f $runtime ]] || exit 1
mkdir build
k=build/TVKAccel.kext
p=build/TVKAccelMetal.bundle
mkdir -p "$k/Contents/MacOS" "$p/Contents/MacOS"
cp kext/Info.plist "$k/Contents/"
cp plugin/Info.plist "$p/Contents/"
cpu=(-isysroot "$sdk" -arch x86_64 -march=core2 -mno-avx -mmacosx-version-min=12.0)
user=(-fobjc-arc -Wno-protocol -framework Foundation -framework Metal -framework IOKit)
xcrun clang "${cpu[@]}" "${user[@]}" -bundle -Wl,-undefined,dynamic_lookup \
    -framework IOSurface plugin/Device.m plugin/Answers.m plugin/Constants.m -o "$p/Contents/MacOS/TVKAccelMetal"
xcrun clang "${cpu[@]}" "${user[@]}" probe/main.m -o build/tvkaccelprobe
xcrun clang "${cpu[@]}" probe/desktop.c -framework IOKit -framework CoreFoundation -o build/tvkacceldesktop
xcrun clang "${cpu[@]}" probe/photo.c -framework IOKit -framework CoreFoundation -o build/tvkphoto
xcrun clang "${cpu[@]}" probe/colour.c -framework ApplicationServices -o build/tvkcolour
xcrun clang "${cpu[@]}" colour/follow.c -framework ApplicationServices -framework IOKit -o build/tvkcolourfollow
xcrun clang "${cpu[@]}" colour/night.c -framework CoreFoundation -o build/tvknightshift
xcrun clang++ "${cpu[@]}" -std=c++14 -O2 -mkernel -fapple-kext -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-common -nostdinc -DKERNEL -DNM_ERA=1200 \
    -I"$headers" -isystem "$resource/include" -Xclang -fdump-vtable-layouts -c kext/TVKAccel.cpp -o build/TVKAccel.o >build/layout.txt
xcrun clang++ "${cpu[@]}" -std=c++14 -O2 -mkernel -fapple-kext -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-common -nostdinc -DKERNEL -DNM_ERA=1200 \
    -I"$headers" -isystem "$resource/include" -Xclang -fdump-vtable-layouts -c kext/Display.cpp -o build/Display.o >>build/layout.txt
xcrun clang++ "${cpu[@]}" -std=c++14 -O2 -mkernel -fapple-kext -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-common -nostdinc -DKERNEL -DNM_ERA=1200 \
    -I"$headers" -isystem "$resource/include" -Xclang -fdump-vtable-layouts -c kext/Agdc.cpp -o build/Agdc.o >>build/layout.txt
xcrun clang++ "${cpu[@]}" -std=c++14 -O2 -mkernel -fapple-kext -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-common -nostdinc -DKERNEL -DNM_ERA=1200 \
    -I"$headers" -isystem "$resource/include" -Xclang -fdump-vtable-layouts -c kext/Surface.cpp -o build/Surface.o >>build/layout.txt
xcrun clang++ "${cpu[@]}" -std=c++14 -O2 -mkernel -fapple-kext -fno-exceptions \
    -fno-rtti -fno-stack-protector -fno-common -nostdinc -DKERNEL -DNM_ERA=1200 \
    -I"$headers" -isystem "$resource/include" -Xclang -fdump-vtable-layouts -c kext/Start.cpp -o build/Start.o >>build/layout.txt
awk -f tools/layout.awk build/layout.txt
xcrun clang++ "${cpu[@]}" -nostdlib -Wl,-kext build/TVKAccel.o build/Display.o build/Agdc.o build/Surface.o build/Start.o \
    -lkmodc++ -lkmod "$runtime" -o "$k/Contents/MacOS/TVKAccel"
xcrun nm -u "$k/Contents/MacOS/TVKAccel" >build/imports.txt
grep -q '__ZTV22IOGraphicsAccelerator2$' build/imports.txt
grep -q '__ZTV24IOAccelLegacyDisplayPipe$' build/imports.txt
grep -q '__ZN20IOAccelLegacySurfaceC2EPK11OSMetaClass$' build/imports.txt
grep -q '__ZN26AppleGraphicsDeviceControlC2EPK11OSMetaClass$' build/imports.txt
grep -q '__ZN16IOAccelResource2C2EPK11OSMetaClass$' build/imports.txt
grep -q '__ZN16IOAccelSysMemoryC2EPK11OSMetaClass$' build/imports.txt
grep -q '__ZN16IOAccelVidMemoryC2EPK11OSMetaClass$' build/imports.txt
grep -q '__ZN16IOAccelMemoryMapC2EPK11OSMetaClass$' build/imports.txt
for target in "$p" build/tvkaccelprobe "$k"; do
    codesign -s - --force "$target"
    codesign --verify --strict "$target"
done
touch build/complete

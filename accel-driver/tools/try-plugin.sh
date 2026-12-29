#!/bin/bash
# Swap only the plug-in on a running test Mac: user-space changes need no restart.
set -u
cd "$(dirname "$0")/.."
sdk=/Library/Developer/CommandLineTools/SDKs/MacOSX12.3.sdk
b=/Library/TVKAccelMetal.bundle; [[ -d /Library/GPUBundles/TVKAccelMetal.bundle ]] && b=/Library/GPUBundles/TVKAccelMetal.bundle
clang -isysroot $sdk -arch x86_64 -march=core2 -mno-avx -mmacosx-version-min=12.0 -fobjc-arc \
  -Wno-protocol -Wno-incomplete-implementation -Wno-objc-protocol-property-synthesis -framework Foundation \
  -framework Metal -framework IOKit -bundle -Wl,-undefined,dynamic_lookup -framework IOSurface plugin/Device.m plugin/Answers.m plugin/Constants.m -o build/new-plugin || exit 1
sudo rm -f "$b/Contents/MacOS/TVKAccelMetal"
sudo cp build/new-plugin "$b/Contents/MacOS/TVKAccelMetal"
sudo codesign -s - --force "$b"
s=$(date '+%Y-%m-%d %H:%M:%S')
./build/tvkaccelprobe; echo "probe rc $?"
sleep 2
sudo log show --start "$s" --style compact --predicate 'eventMessage BEGINSWITH "TVKAccelMetal" OR (process == "kernel" AND sender == "TVKAccel")' | sed 's/.*) //' | cut -c1-170

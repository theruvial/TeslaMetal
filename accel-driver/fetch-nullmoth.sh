#!/bin/bash
# Downloads the files of NullMoth's driver that this folder builds against, from
# the public repository (GPL-3.0-only, Copyright (c) 2026 NullMoth Systems).
# TeslaMetal hosts no copies: NullMoth's docs/PROVENANCE.md (P5) says the class
# layouts were read from Apple's binaries, so read that note first. The revision
# and checksums pin the exact files this code was tested with.
set -euo pipefail
cd "$(dirname "$0")"
base=https://raw.githubusercontent.com/nullmoth/nvidia-macos-driver/9b26f2568be635f99f492371d9d409112d43a1a7
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sha() { if command -v shasum >/dev/null; then shasum -a 256 "$1"; else sha256sum "$1"; fi | cut -d' ' -f1; }
files=$(cat <<'LIST'
a11214e09988bf32ce92d259acf059ae4de44b2e90fd938ffb2c683f69175126 kexts/NVRM/accel/re/IOAccelerator.h kext/re/IOAccelerator.h
f6ed8a3d081471d6141d609547bed7e4f53e71690640c1a3ae204cffaf321d7e kexts/NVRM/accel/re/IOGraphicsAccelerator2.h kext/re/IOGraphicsAccelerator2.h
0a1ee89bf90e6523387064b0fc749d11231821c887491a19a6c8c46ac45b85b2 kexts/NVRM/accel/iofam/IOAccel2DContext2.h kext/iofam/IOAccel2DContext2.h
21c227c5b5102420e0c58c83f86a90cc3d859b51f7b90f48e1f1e3a73d12998e kexts/NVRM/accel/iofam/IOAccelContext2.h kext/iofam/IOAccelContext2.h
fa5be1c6a05b944adc0ef2d28acae048fcb0eb800076001134bd32f89fde54ca kexts/NVRM/accel/iofam/IOAccelDisplayMachine.h kext/iofam/IOAccelDisplayMachine.h
0eb21d8316cd61b7b49064416ee6e5cd3d4d4688d1ae5d540cfe9f5e9ce7bbeb kexts/NVRM/accel/iofam/IOAccelDisplayPipe.h kext/iofam/IOAccelDisplayPipe.h
8af6f02e9b6de625af716fce7d5d4cd44ce546dc007bf36066c851aee58e5acf kexts/NVRM/accel/iofam/IOAccelEventMachine2.h kext/iofam/IOAccelEventMachine2.h
db8467844f8498253982cd49ec6553eda9113d88196b0fb571c6230e170e0d71 kexts/NVRM/accel/iofam/IOAccelEventMachineFast2.h kext/iofam/IOAccelEventMachineFast2.h
889bf95a9641c7518cd80637fcc9aa11b17d22e97c421bcf552dd08622e14695 kexts/NVRM/accel/iofam/IOAccelLegacyDisplayMachine.h kext/iofam/IOAccelLegacyDisplayMachine.h
0fefdd8c0f4e8bf392ef394bb1dba7058e56e9dec27d859c84c856ed224f041e kexts/NVRM/accel/iofam/IOAccelLegacyDisplayPipe.h kext/iofam/IOAccelLegacyDisplayPipe.h
9163d59fd3e6c99251501ddd8f8f5dedd7236ddeb6d4f6f25aea7abed229890a kexts/NVRM/accel/iofam/IOAccelLegacySurface.h kext/iofam/IOAccelLegacySurface.h
6d91517adf36bcbef1be333471bb35ea5a1c9d48fc81d356382fe3d150c872ad kexts/NVRM/accel/iofam/IOAccelMemory.h kext/iofam/IOAccelMemory.h
fb56bc4f8ac1e713a99d7ef0672b972d150ca6ed1e7c1a1fef4daed2c268edca kexts/NVRM/accel/iofam/IOAccelMemoryMap.h kext/iofam/IOAccelMemoryMap.h
976a68bc450d43d037f0d7e6cbaa329d5e3ba86af9a623f29844b775ea0d683e kexts/NVRM/accel/iofam/IOAccelResource2.h kext/iofam/IOAccelResource2.h
56cc5b79ee10ea000bac3cb0bccea0f0837abf10f740315212f78773fa39266c kexts/NVRM/accel/iofam/IOAccelSubmitter2.h kext/iofam/IOAccelSubmitter2.h
c93ad30e4125d42ec2729a3c302d24c44ff8578137b0dbc01f5cb0f9d57b6b3b kexts/NVRM/accel/iofam/IOAccelSurface.h kext/iofam/IOAccelSurface.h
68a2452b7bad5593e1177d5461874d3142c461aaf5fee97caffc3ff72ad8552d kexts/NVRM/accel/iofam/IOAccelSysMemory.h kext/iofam/IOAccelSysMemory.h
17b822be8eff97dc5b553034d496fdfc05c05de34b08b618b0d771322e2b5777 kexts/NVRM/accel/iofam/IOAccelTask.h kext/iofam/IOAccelTask.h
bcfff4cd4828cc6efcc7524d99761fc28c29c126c636b8ceca320c68d16073d6 kexts/NVRM/accel/iofam/IOAccelVidMemory.h kext/iofam/IOAccelVidMemory.h
5824acf7eb065b60895a126086e6c5f2e378ae2ce5c5ab6c033a6fbd4967b71a kexts/NVRM/accel/iofam/iofam_types.h kext/iofam/iofam_types.h
4b9a64e7a0bb20363e38e23ab777cb5161f95e631646984812b585d3ba96aa18 kexts/NVRMAGDC/AppleGraphicsDeviceControl_re.h kext/agdc/AppleGraphicsDeviceControl_re.h
57435f3bc302ffa6178e883c70c9adfb58f90d457506876377fa7cf4dc47f098 kexts/NVRMAGDC/nvrm-agdc-k5.h kext/agdc/nvrm-agdc-k5.h
LIST
)
while read -r sum src dst; do
    mkdir -p "$tmp/$(dirname "$dst")"
    curl -fsSL "$base/$src" -o "$tmp/$dst"
    [[ $(sha "$tmp/$dst") == "$sum" ]] || { echo "checksum mismatch: $src" >&2; exit 1; }
done <<<"$files"
# Nothing is put in place unless every file matched.
while read -r sum src dst; do
    mkdir -p "$(dirname "$dst")"
    cp "$tmp/$dst" "$dst"
done <<<"$files"
echo "Fetched NullMoth's files into accel-driver."

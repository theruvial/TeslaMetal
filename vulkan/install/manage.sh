#!/bin/bash
# An upgrade may replace the *disk* copy while 1.3.53, 1.3.54, 1.3.55 or 1.3.56 remains loaded.
# Never change boot settings, unload a driver or restart the machine.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
dst=/Library/Extensions/TVKGPU.kext
src="$PWD/build/TVKGPU.kext"
case "${1:-}" in
    install|upgrade|remove) ;;
    *) echo 'usage: bash install/manage.sh install|upgrade|remove [--apply]' >&2; exit 2 ;;
esac
if [[ $# == 1 ]]; then
    echo "Dry run only. $1 $dst. Apply requires --apply on MacBook7,1 with macOS 12.7.6."
    if [[ $1 == upgrade ]]; then
        echo 'Keep the old driver in /Library/TVKGPU-backup-<version>.XXXXXXXX and stage 1.3.57.'
        echo 'If loaded, leave the running driver alone until restart.'
    fi
    exit 0
fi
[[ $# == 2 && $2 == --apply && $EUID == 0 && $(uname) == Darwin ]]
[[ $(sysctl -n hw.model) == MacBook7,1 && $(sw_vers -productVersion) == 12.7.6 ]]
[[ ! -L $dst && ! -L /Library/Extensions ]]
loaded=$(kmutil showloaded)
# Match the bundle field exactly. Reject ambiguous or mismatched versions.
running=$(awk '{for (i=1; i<=NF; i++) if ($i=="org.thea.TVKGPU") print "version" $(i+1)}' <<< "$loaded")
if [[ -n $running && ( $1 != upgrade || ( $running != 'version(1.3.53)' && $running != 'version(1.3.54)' && $running != 'version(1.3.55)' && $running != 'version(1.3.56)' ) ) ]]; then
    echo 'Unexpected loaded driver. Restart through a disabled boot entry first.' >&2
    exit 1
fi
check_bundle() {
    local unsafe
    [[ -d $1 && ! -L $1 ]]
    unsafe=$(find "$1" ! -type d ! -type f -print)
    [[ -z $unsafe ]]
    [[ $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$1/Contents/Info.plist") == org.thea.TVKGPU ]]
}
check_version() {
    local version
    version=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$1/Contents/Info.plist")
    if [[ $version != "$2" ]]; then
        echo "Expected version $2 at $1. Stopping." >&2
        exit 1
    fi
}
if [[ $1 == remove ]]; then
    check_bundle "$dst"
    archive=$(mktemp -d "/Library/TVKGPU-disabled.XXXXXXXX")
    mv "$dst" "$archive/"
    echo "Moved to $archive. Restart through a disabled boot entry."
    exit 0
fi
if [[ $1 == upgrade ]]; then
    check_bundle "$dst"
    old=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$dst/Contents/Info.plist")
    [[ $old == 1.3.53 || $old == 1.3.54 || $old == 1.3.55 || $old == 1.3.56 ]] || { echo "Expected version 1.3.53, 1.3.54, 1.3.55 or 1.3.56 at $dst. Stopping." >&2; exit 1; }
else
    [[ ! -e $dst ]]
fi
if grep -Eq 'TVKSteps|TVKInventory|TVKProbe|TVKStub|GeForceTesla|NVDAResmanTesla|NVDANV50HalTesla' <<< "$loaded"; then
    echo 'Conflicting kext loaded. Stop here.' >&2
    exit 1
fi
check_bundle "$src"
codesign --verify --strict "$src"
stage=$(mktemp -d "/Library/TVKGPU-stage.XXXXXXXX")
ditto "$src" "$stage/TVKGPU.kext"
check_bundle "$stage/TVKGPU.kext"
chown -R root:wheel "$stage/TVKGPU.kext"
chmod -R go-w "$stage/TVKGPU.kext"
codesign --verify --strict "$stage/TVKGPU.kext"
check_version "$stage/TVKGPU.kext" 1.3.57
if [[ $1 == upgrade ]]; then
    archive=$(mktemp -d "/Library/TVKGPU-backup-$old.XXXXXXXX")
    echo "Backup destination $archive/TVKGPU.kext"
    # Restore the old name on interruption between the two renames. Once
    # installed, retain both copies even if a later approval request fails.
    restore() {
        if [[ ! -e $dst && ! -L $dst && -d $archive/TVKGPU.kext ]]; then
            mv "$archive/TVKGPU.kext" "$dst" || echo "Restore manually from $archive" >&2
        fi
    }
    trap restore EXIT
    trap 'exit 1' HUP INT TERM
    mv "$dst" "$archive/"
fi
mv "$stage/TVKGPU.kext" "$dst"
trap - EXIT HUP INT TERM
rmdir "$stage"
if [[ -n $running ]]; then
    echo "1.3.57 staged on disk. $old remains active. No load or unload requested."
    echo 'Check Security & Privacy for approval. Verify the loaded version after restart.'
    exit 0
fi
echo 'Requesting load. Approval may be required in Security & Privacy.'
kmutil load -p "$dst"

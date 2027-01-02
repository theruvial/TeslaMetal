#!/bin/bash
# Test Mac only. SIP bit 0x200 disables user approval for third-party
# kernel extensions system-wide. Untrusted code could run in the kernel.
# Replace the on-disk bundle and auxiliary collection. Never reboot here.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
if [[ $# == 0 ]]; then
    echo 'Dry run only. Replace TVKGPU with 1.3.63 and rebuild the auxiliary collection.'
    echo 'Requires a dedicated test Mac with kext approval disabled. Read install/README.md.'
    exit 0
fi
if [[ $# != 1 || $1 != --apply || $EUID != 0 ]]; then
    echo "usage: sudo bash $0 --apply" >&2
    exit 2
fi
cd "$(dirname "$0")/.."
[[ $(uname) == Darwin && $(sysctl -n hw.model) == MacBook7,1 && $(sw_vers -productVersion) == 12.7.6 ]] || exit 1
# Match only the test machine's recorded NVRAM value, including bit 0x200.
[[ $(nvram csr-active-config | cut -f2) == '%03%0a%00%00' ]] || {
    echo 'Unexpected SIP configuration. Stopping.' >&2
    exit 1
}
src="$PWD/build/TVKGPU.kext"
dst=/Library/Extensions/TVKGPU.kext
kc=/Library/KernelCollections/AuxiliaryKernelExtensions.kc
system=/System/Library/KernelCollections
[[ ! -L /Library/Extensions && ! -L /Library/KernelCollections && -f $kc && ! -L $kc ]] || exit 1
check_bundle() {
    # Joined with && because "set -e" is off inside an "if".
    local unsafe
    [[ -d $1 && ! -L $1 ]] &&
    unsafe=$(find "$1" ! -type d ! -type f -print) &&
    [[ -z $unsafe ]] &&
    [[ $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$1/Contents/Info.plist") == org.thea.TVKGPU ]]
}
version() { /usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$1/Contents/Info.plist"; }
check_bundle "$dst" || exit 1
old=$(version "$dst")
case "$old" in
    1.2.0|1.3.0|1.3.1|1.3.2|1.3.3|1.3.4|1.3.5|1.3.6|1.3.7|1.3.8|1.3.9|1.3.13|1.3.21|1.3.27|1.3.28|1.3.32|1.3.35|1.3.38|1.3.40|1.3.51|1.3.52|1.3.53|1.3.54|1.3.55|1.3.56|1.3.57|1.3.58|1.3.59|1.3.60|1.3.61|1.3.62) ;;
    *) echo 'Unexpected installed version.' >&2; exit 1 ;;
esac
check_bundle "$src" || exit 1
[[ $(version "$src") == 1.3.63 ]] || exit 1
codesign --verify --strict "$src"

backup=$(mktemp -d "/Library/TVKGPU-backup-$old.XXXXXXXX")
echo "Backup destination $backup"
cp -p "$kc" "$backup/AuxiliaryKernelExtensions.kc"
cmp "$kc" "$backup/AuxiliaryKernelExtensions.kc"
mkdir "$backup/stage"
new="$backup/stage/TVKGPU.kext"
ditto "$src" "$new"
check_bundle "$new" || exit 1
[[ $(version "$new") == 1.3.63 ]] || exit 1
chown -R root:wheel "$new"
chmod -R go-w "$new"
codesign --verify --strict "$new"

# Keep going through every step and ignore signals here: a half-done undo is
# worse than a slow one. Say what the files look like at the end.
restore() {
    trap '' HUP INT TERM
    trap - EXIT
    set +e
    local synced=1
    if [[ -d $backup/TVKGPU.kext ]]; then
        if [[ -e $dst ]]; then mv "$dst" "$backup/failed.kext"; fi
        if [[ ! -e $dst ]]; then mv "$backup/TVKGPU.kext" "$dst"; fi
    fi
    # Leave an untouched collection alone. Replace a changed one in one rename.
    if ! cmp -s "$backup/AuxiliaryKernelExtensions.kc" "$kc"; then
        cp -p "$backup/AuxiliaryKernelExtensions.kc" "$kc.restore" &&
            cmp -s "$backup/AuxiliaryKernelExtensions.kc" "$kc.restore" &&
            mv -f "$kc.restore" "$kc"
        rm -f "$kc.restore"
    fi
    sync || synced=0
    if check_bundle "$dst" && [[ $(version "$dst") == "$old" ]] &&
       cmp -s "$backup/AuxiliaryKernelExtensions.kc" "$kc"; then
        echo "Swap failed. $old and its collection are back in place. Backup at $backup." >&2
        if [[ $synced == 0 ]]; then echo "The disk did not confirm the write. Run sync before a restart." >&2; fi
    else
        echo "Swap failed and the old files are NOT fully back. Do not restart. Backup at $backup." >&2
    fi
    exit 1
}
trap restore EXIT
trap 'exit 1' HUP INT TERM
mv "$dst" "$backup/"
mv "$new" "$dst"
# Our other kexts stay in the collection, so a stop after this step does not leave the Mac without them.
others() { awk '{for(i=1;i<=NF;i++) if(index($i,"org.thea.")==1 && $i!="org.thea.TVKGPU") print $i}' | sort -u; }
listed=$(kmutil inspect -A "$kc")
keep=$(others <<<"$listed")
ids=(-b org.thea.TVKGPU)
for id in $keep; do ids+=(-b "$id"); done
kmutil create -n aux -a x86_64 -V release -B "$system/BootKernelExtensions.kc" \
    -S "$system/SystemKernelExtensions.kc" -A "$backup/new.kc" -r /Library/Extensions "${ids[@]}"
listed=$(kmutil inspect -A "$backup/new.kc")
[[ $(others <<<"$listed") == "$keep" ]] || exit 1
awk <<<"$listed" '
    { for (i=1; i<=NF; i++) if ($i=="org.thea.TVKGPU") { count++; version=$(i+1) } }
    END { exit !(count==1 && version=="1.3.63") }'
chown root:wheel "$backup/new.kc"
chmod 744 "$backup/new.kc"
mv "$backup/new.kc" "$kc"
sync
trap - EXIT HUP INT TERM
echo "1.3.63 installed on disk. Backup at $backup. Restart manually and verify the loaded version."

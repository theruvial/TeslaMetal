#!/bin/bash
# Test Mac only. Adds or removes TVKScreen in the auxiliary collection, keeping our other kexts. Never restarts.
# Dry run unless --apply or --remove. It stays off until the boot argument tvkscreen=1.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
if [[ $# == 0 ]]; then
    echo 'Dry run. --apply installs TVKScreen 0.1.0 from build-screen; --remove takes it out. Both back up first.'
    exit 0
fi
[[ $# == 1 && ( $1 == --apply || $1 == --remove ) && $EUID == 0 ]] || { echo "usage: sudo bash $0 --apply|--remove" >&2; exit 2; }
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin && $(sysctl -n hw.model) == MacBook7,1 && $(sw_vers -productVersion) == 12.7.6 ]] || exit 1
[[ $(nvram csr-active-config | cut -f2) == '%03%0a%00%00' ]] || { echo 'Unexpected SIP configuration. Stopping.' >&2; exit 1; }
dst=/Library/Extensions/TVKScreen.kext
kc=/Library/KernelCollections/AuxiliaryKernelExtensions.kc
system=/System/Library/KernelCollections
[[ ! -L /Library/Extensions && ! -L /Library/KernelCollections && -f $kc && ! -L $kc && ! -L $dst ]] || exit 1
src=$PWD/build-screen/TVKScreen.kext
[[ $1 == --apply ]] && { codesign --verify --strict "$src"; }
[[ $1 == --remove && ! -d $dst ]] && { echo 'TVKScreen is not installed.' >&2; exit 1; }
# Every org.thea kext in today's collection, so none is dropped by the rebuild.
ours() { kmutil inspect -A "$1" | awk '{for(i=1;i<=NF;i++) if($i ~ /^org\.thea\./) print $i}' | sort -u; }
keep=$(ours "$kc" | grep -v '^org\.thea\.TVKScreen$' || true)
[[ -n $keep ]] || { echo 'No org.thea kext in the collection. Stopping.' >&2; exit 1; }
ids=()
for id in $keep; do ids+=(-b "$id"); done

backup=$(mktemp -d /Library/TVKScreen-backup.XXXXXXXX)
echo "Backup at $backup"
cp -p "$kc" "$backup/original.kc"
cmp "$kc" "$backup/original.kc"
had=0; [[ -d $dst ]] && had=1
undo() {
    trap '' HUP INT TERM
    trap - EXIT
    set +e
    local failed=0
    if [[ -e $dst && ( $had == 0 || -d $backup/TVKScreen.kext ) ]]; then mv "$dst" "$backup/failed.kext" || failed=1; fi
    if [[ -d $backup/TVKScreen.kext ]]; then mv "$backup/TVKScreen.kext" "$dst" || failed=1; fi
    if ! cmp -s "$kc" "$backup/original.kc"; then
        cp -p "$backup/original.kc" "$backup/restore.kc" && mv -f "$backup/restore.kc" "$kc" || failed=1
    fi
    cmp "$kc" "$backup/original.kc" || failed=1
    sync || failed=1
    if [[ $failed == 0 ]]; then echo 'Failed. Previous disk state restored.' >&2
    else echo "Restore incomplete. DO NOT RESTART. Check $backup." >&2; fi
    exit 1
}
trap undo EXIT
trap 'exit 1' HUP INT TERM
[[ $had == 1 ]] && mv "$dst" "$backup/"
if [[ $1 == --apply ]]; then
    ditto "$src" "$dst"
    chown -R root:wheel "$dst"
    chmod -R go-w "$dst"
    codesign --verify --strict "$dst"
    ids+=(-b org.thea.TVKScreen)
fi
kmutil create -n aux -a x86_64 -V release -B "$system/BootKernelExtensions.kc" \
    -S "$system/SystemKernelExtensions.kc" -A "$backup/new.kc" -r /Library/Extensions "${ids[@]}"
want=$keep
[[ $1 == --apply ]] && want=$(printf '%s\norg.thea.TVKScreen\n' "$keep" | sort -u)
[[ $(ours "$backup/new.kc") == "$want" ]] || exit 1
chown root:wheel "$backup/new.kc"
chmod 744 "$backup/new.kc"
mv -f "$backup/new.kc" "$kc"
sync
trap - EXIT HUP INT TERM
echo "Finished $1 on disk. Restart manually. Backup at $backup."

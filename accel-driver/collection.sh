# Sourced from install.sh or remove.sh. The running driver and boot settings stay intact.
if [[ $# == 0 ]]; then
    echo "Dry run. $action TVKAccel and its Metal bundle, rebuild AuxKC keeping TVKGPU."
    exit 0
fi
[[ $# == 1 && $1 == --apply && $EUID == 0 && $(uname -s) == Darwin ]] || exit 1
[[ $(uname -r) == 21.6.0 && $(uname -m) == x86_64 && $(sysctl -n hw.model) == MacBook7,1 ]] || exit 1
[[ $(sw_vers -productVersion) == 12.7.6 && $(sw_vers -buildVersion) == 21H1320 ]] || exit 1
[[ $(nvram csr-active-config | cut -f2) == '%03%0a%00%00' ]] || {
    echo 'Unexpected test Mac SIP configuration. Stopping.' >&2
    exit 1
}
lib=/Library
ext=$lib/Extensions
system=/System/Library/KernelCollections
kc=$lib/KernelCollections/AuxiliaryKernelExtensions.kc
k=$ext/TVKAccel.kext
p=$lib/GPUBundles/TVKAccelMetal.bundle
gpu=$ext/TVKGPU.kext
[[ ! -L $lib && ! -L $ext && ! -L $lib/KernelCollections && -f $kc && ! -L $kc ]] || exit 1
[[ ! -L $k && ! -L $p && -d $lib/GPUBundles && ! -L $lib/GPUBundles ]] || exit 1
field() { /usr/libexec/PlistBuddy -c "Print :CFBundle$2" "$1/Contents/Info.plist"; }
bundle() {
    local unsafe
    [[ -d $1 && ! -L $1 ]] || exit 1
    unsafe=$(find "$1" ! -type d ! -type f -print)
    [[ -z $unsafe && $(field "$1" Identifier) == "org.thea.$2" ]] || exit 1
    [[ $(field "$1" Executable) == "$3" && -f $1/Contents/MacOS/$3 ]] || exit 1
}
pair() {
    bundle "$1" TVKAccel TVKAccel
    bundle "$2" TVKAccelMetal.Device TVKAccelMetal
    [[ $(field "$1" Version) == 1.0.0 && $(field "$2" Version) == 1.0.0 ]] || exit 1
}
bundle "$gpu" TVKGPU TVKGPU
version=$(field "$gpu" Version)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || exit 1
original=0
if [[ -e $k || -e $p ]]; then
    pair "$k" "$p"
    original=1
fi
[[ $action == install || ( $action == remove && $original == 1 ) ]] || exit 1
backup=$(mktemp -d "$lib/TVKAccel-backup.XXXXXXXX")
echo "Backup at $backup"
cp -p "$kc" "$backup/original.kc"
cmp "$kc" "$backup/original.kc"
stage=$backup/stage
mkdir "$stage"
ids=(-b org.thea.TVKGPU)
# Every other org.thea kext in today's collection (the screen driver), so the rebuild does not drop it without a
# word. Before this the list held only the two names below, and an install or a removal took TVKScreen out of the
# collection: the next start had no screen driver (review 2027-01-01).
ours() { kmutil inspect -A "$1" | awk '{for(i=1;i<=NF;i++) if(index($i,"org.thea.")==1) print $i}' | sort -u; }
now=$(ours "$kc")
others=$(grep -vxF -e org.thea.TVKGPU -e org.thea.TVKAccel <<<"$now" || true)
for id in $others; do ids+=(-b "$id"); done
[[ -z $others ]] || echo "Keeping $(echo $others)"
if [[ $action == install ]]; then
    [[ -f build/complete && ! -L build ]] || exit 1
    pair build/TVKAccel.kext build/TVKAccelMetal.bundle
    for name in TVKAccel.kext TVKAccelMetal.bundle; do
        ditto "build/$name" "$stage/$name"
    done
    pair "$stage/TVKAccel.kext" "$stage/TVKAccelMetal.bundle"
    chown -R root:wheel "$stage"
    chmod -R go-w "$stage"
    codesign --verify --strict "$stage/TVKAccel.kext"
    codesign --verify --strict "$stage/TVKAccelMetal.bundle"
    ids+=(-b org.thea.TVKAccel)
fi

# The backup paths themselves record which renames completed before a signal.
undo() {
    trap '' HUP INT TERM
    trap - EXIT
    set +e
    local path name failed=0
    for path in "$k" "$p"; do
        name=${path##*/}
        if [[ -d $backup/$name || $original == 0 ]]; then
            if [[ -e $path ]]; then mv "$path" "$backup/failed-$name" || failed=1; fi
            if [[ $original == 1 ]]; then
                [[ ! -e $path ]] && mv "$backup/$name" "$path" || failed=1
            fi
        fi
    done
    if ! cmp -s "$kc" "$backup/original.kc"; then
        cp -p "$backup/original.kc" "$backup/restore.kc" &&
            cmp "$backup/restore.kc" "$backup/original.kc" &&
            mv -f "$backup/restore.kc" "$kc" || failed=1
    fi
    cmp "$kc" "$backup/original.kc" || failed=1
    sync || failed=1
    if [[ $failed == 0 ]]; then
        echo 'Failed. Previous disk state restored.' >&2
    else
        echo "Restore incomplete. DO NOT RESTART. Check $backup." >&2
    fi
    exit 1
}
trap undo EXIT
trap 'exit 1' HUP INT TERM
if [[ $original == 1 ]]; then
    mv "$k" "$backup/"
    mv "$p" "$backup/"
fi
if [[ $action == install ]]; then
    mv "$stage/TVKAccelMetal.bundle" "$p"
    mv "$stage/TVKAccel.kext" "$k"
fi
kmutil create -n aux -a x86_64 -V release -B "$system/BootKernelExtensions.kc" \
    -S "$system/SystemKernelExtensions.kc" -A "$backup/new.kc" -r "$ext" "${ids[@]}"
[[ -s $backup/new.kc ]] || exit 1
kmutil inspect -A "$backup/new.kc" | awk -v gpu="$version" -v action="$action" '
    { for (i=1; i<=NF; i++) {
        if ($i=="org.thea.TVKGPU") { g++; gv=$(i+1) }
        if ($i=="org.thea.TVKAccel") { a++; av=$(i+1) }
    }}
    END { exit !(g==1 && gv==gpu && (action=="install" ? a==1 && av=="1.0.0" : a==0)) }'
[[ $(ours "$backup/new.kc" | grep -vxF -e org.thea.TVKGPU -e org.thea.TVKAccel) == "$others" ]] || exit 1
chown root:wheel "$backup/new.kc"
chmod 744 "$backup/new.kc"
mv -f "$backup/new.kc" "$kc"
sync
trap - EXIT HUP INT TERM
echo "Finished $action on disk. Restart manually. Backup at $backup."
if [[ $action == install ]]; then
    echo 'First boot without either argument. Then add: tvkaccel=1'
    echo 'Only after service checks, use: tvkaccel=1 tvkaccelmetal=1'
    echo 'Kill switch: tvkoff=1'
else
    echo 'Leave tvkaccel and tvkaccelmetal out of the next boot.'
fi

#!/bin/bash
# SPDX-License-Identifier: MIT
# Turn the video firmware start-up step off, or remove it. Dry run unless --apply.
# This never stops already-running engines and never changes boot arguments:
# loaded firmware stays loaded until restart or a root stop.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin

label=local.tvk.video
tvk_dir=/Library/TVK
video_dir=/Library/TVK/video
loader_dst=/Library/TVK/tvk-metal-video
wrapper_dst=/Library/TVK/tvk-video-load.sh
plist_dst=/Library/LaunchDaemons/local.tvk.video.plist
log_file=/var/log/local.tvk.video.log

usage() {
    echo "usage: bash $0 off|remove|status [--apply]" >&2
    echo "       sudo bash $0 off|remove --apply" >&2
    exit 2
}

mode=${1:-}
apply=0
case "$mode" in
    off|remove|status) ;;
    *) usage ;;
esac
if [[ $# == 2 && $2 == --apply ]]; then
    apply=1
elif [[ $# != 1 ]]; then
    usage
fi
[[ $mode != status || $apply == 0 ]] || usage

if [[ $mode == status ]]; then
    launchctl print "system/$label" 2>/dev/null | grep -E 'state|pid|path' || echo "$label: off"
    ls -ld "$video_dir" 2>/dev/null || echo "$video_dir: absent"
    ls -l "$video_dir" "$loader_dst" "$wrapper_dst" "$plist_dst" 2>/dev/null || true
    echo "Log: $log_file"
    exit 0
fi

if [[ $apply == 0 ]]; then
    echo 'Dry run only. Nothing will be changed.'
    if [[ $mode == off ]]; then
        echo "Would boot out system/$label and remove $plist_dst."
        echo 'Firmware, loader and wrapper would stay in place; reinstall to turn it back on.'
    else
        echo "Would boot out system/$label and remove:"
        echo "  $plist_dst"
        echo "  $wrapper_dst"
        echo "  $loader_dst"
        echo "  $video_dir (the four firmware files, then the directory)"
        echo 'Removed files are first copied to /Library/TVK-video-removed.XXXXXXXX.'
        echo "$tvk_dir itself and $log_file stay; other TVK pieces may use them."
    fi
    echo 'Already-loaded engines keep running until restart or a root stop.'
    echo "Apply: sudo bash $0 $mode --apply"
    exit 0
fi

refuse() {
    echo "$*" >&2
    exit 1
}

[[ $EUID == 0 ]] || refuse 'Apply must run as root (sudo).'
[[ $(uname) == Darwin ]] || refuse 'Apply only runs on macOS.'
[[ $(sysctl -n hw.model) == MacBook7,1 ]] || refuse 'Apply only runs on MacBook7,1.'
[[ $(sw_vers -productVersion) == 12.7.6 ]] || refuse 'Apply only runs on macOS 12.7.6.'

for path in /Library /Library/LaunchDaemons "$tvk_dir" "$video_dir" \
            "$plist_dst" "$wrapper_dst" "$loader_dst"; do
    [[ ! -L $path ]] || refuse "Refusing symlinked path: $path"
done

known=' nvaf_fuc084 nvaf_fuc085 nvaf_fuc086 vuc-h264-0 '
if [[ $mode == remove && -d $video_dir ]]; then
    for path in "$video_dir"/* "$video_dir"/.[!.]*; do
        [[ -e $path || -L $path ]] || continue
        name=${path##*/}
        case "$known" in
            *" $name "*) ;;
            *) refuse "Unknown file in $video_dir: $name. Nothing removed." ;;
        esac
        [[ -f $path && ! -L $path ]] || refuse "Expected a regular file: $path"
    done
fi

launchctl bootout "system/$label" 2>/dev/null || true

if [[ $mode == off ]]; then
    rm -f "$plist_dst"
    sync
    echo "$label is off. Firmware and loader remain; reinstall to turn it back on."
    echo 'Already-loaded engines keep running until restart or a root stop.'
    exit 0
fi

backup=
targets=(
    "$video_dir/nvaf_fuc084"
    "$video_dir/nvaf_fuc085"
    "$video_dir/nvaf_fuc086"
    "$video_dir/vuc-h264-0"
    "$loader_dst"
    "$wrapper_dst"
    "$plist_dst"
)
for target in "${targets[@]}"; do
    if [[ -e $target ]]; then
        if [[ -z $backup ]]; then
            backup=$(mktemp -d /Library/TVK-video-removed.XXXXXXXX)
            chmod 700 "$backup"
        fi
        cp -p "$target" "$backup/${target##*/}"
        cmp "$target" "$backup/${target##*/}"
    fi
done

rm -f "${targets[@]}"
if [[ -d $video_dir ]]; then
    rmdir "$video_dir"
fi
sync

if [[ -n $backup ]]; then
    echo "Removed. Copies kept at $backup (delete them when no longer needed)."
else
    echo 'Nothing was installed; already removed.'
fi
echo "$tvk_dir and $log_file were left in place."
echo 'Already-loaded engines keep running until restart or a root stop.'

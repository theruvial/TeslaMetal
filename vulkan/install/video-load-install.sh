#!/bin/bash
# SPDX-License-Identifier: MIT
# Install the video-engine firmware start-up step. Dry run unless --apply.
# Never reboots, never changes boot arguments, never stops the engines.
# Firmware is NVIDIA's and is never in this repository: FIRMWARE_FOLDER is a
# pre-fetched folder (see vulkan/video/fetch-video-firmware.py).
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin

label=local.tvk.video
tvk_dir=/Library/TVK
video_dir=/Library/TVK/video
loader_dst=/Library/TVK/tvk-metal-video
wrapper_dst=/Library/TVK/tvk-video-load.sh
plist_dst=/Library/LaunchDaemons/local.tvk.video.plist
log_file=/var/log/local.tvk.video.log

script_dir=$(cd "$(dirname "$0")" && pwd)
vulkan_dir=$(cd "$script_dir/.." && pwd)
wrapper_src=$script_dir/tvk-video-load.sh
plist_src=$script_dir/local.tvk.video.plist

usage() {
    echo "usage: bash $0 FIRMWARE_FOLDER [--loader PATH] [--apply]" >&2
    echo "       sudo bash $0 FIRMWARE_FOLDER [--loader PATH] --apply" >&2
    exit 2
}

firmware_dir=
loader_src=
apply=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --apply) apply=1; shift ;;
        --loader)
            [[ $# -ge 2 ]] || usage
            loader_src=$2; shift 2 ;;
        --*) usage ;;
        *)
            [[ -z $firmware_dir ]] || usage
            firmware_dir=$1; shift ;;
    esac
done
[[ -n $firmware_dir ]] || usage

refuse() {
    echo "$*" >&2
    exit 1
}

file_size() {
    wc -c <"$1" | tr -d '[:space:]'
}

check_regular() {
    [[ -f $1 && ! -L $1 ]] || refuse "Expected a regular file, not a symlink: $1"
}

check_firmware() {
    local name expected actual
    [[ -d $firmware_dir ]] || refuse "Firmware folder does not exist: $firmware_dir"
    for pair in 'nvaf_fuc084 66048' 'nvaf_fuc085 50688' 'nvaf_fuc086 16128' 'vuc-h264-0 6400'; do
        name=${pair% *}
        expected=${pair#* }
        check_regular "$firmware_dir/$name"
        actual=$(file_size "$firmware_dir/$name")
        [[ $actual == "$expected" ]] ||
            refuse "$firmware_dir/$name is $actual bytes, expected exactly $expected. Nothing installed."
    done
}

check_sources() {
    check_regular "$wrapper_src"
    check_regular "$plist_src"
    if [[ -n $loader_src ]]; then
        check_regular "$loader_src"
        [[ -x $loader_src ]] || refuse "Loader is not executable: $loader_src"
        if [[ $(uname) == Darwin ]]; then
            file "$loader_src" | grep -q 'Mach-O.*x86_64' ||
                refuse "Loader is not an x86_64 Mach-O executable: $loader_src"
            if xattr -p com.apple.quarantine "$loader_src" >/dev/null 2>&1; then
                refuse "Loader is quarantined: $loader_src. Build it locally or clear quarantine yourself first."
            fi
        fi
    else
        local src
        for src in video/tvkvideo.c video/decode.c video/h264.c video/vp4.c backend/tvk_iokit.c; do
            check_regular "$vulkan_dir/$src"
        done
    fi
}

bootarg_warning() {
    local bootargs
    bootargs=$(sysctl -n kern.bootargs 2>/dev/null || true)
    case " $bootargs " in
        *' tvkvideo=1 '*) ;;
        *)
            echo 'Warning: tvkvideo=1 was not seen in kern.bootargs.'
            echo 'The daemon will log that and stop until the boot argument is set and the Mac restarted.'
            echo 'This script does not change boot arguments.'
            ;;
    esac
}

check_firmware
check_sources

if [[ $apply == 0 ]]; then
    echo 'Dry run only. Nothing will be changed.'
    echo "Firmware folder: $firmware_dir (all four exact sizes verified)"
    if [[ -n $loader_src ]]; then
        echo "Loader: prebuilt $loader_src -> $loader_dst (root:wheel 755)"
    else
        echo "Loader: build vulkan/video/tvkvideo.c as the sudo user, then install as $loader_dst (root:wheel 755)"
    fi
    echo "Install $video_dir/nvaf_fuc084, nvaf_fuc085, nvaf_fuc086 (root:wheel 600)"
    echo "Install $video_dir/vuc-h264-0 (root:wheel 644, readable by the decoding process)"
    echo "Install $wrapper_dst (root:wheel 755) and $plist_dst (root:wheel 644)"
    echo "Back up any replaced files under /Library/TVK-video-backup.XXXXXXXX, then bootstrap system/$label"
    echo "Daemon log: $log_file"
    bootarg_warning
    echo 'Apply requires root on MacBook7,1 with macOS 12.7.6:'
    echo "  sudo bash $0 $firmware_dir${loader_src:+ --loader $loader_src} --apply"
    exit 0
fi

[[ $EUID == 0 ]] || refuse 'Apply must run as root (sudo).'
[[ $(uname) == Darwin ]] || refuse 'Apply only runs on macOS.'
[[ $(sysctl -n hw.model) == MacBook7,1 ]] || refuse 'Apply only runs on MacBook7,1.'
[[ $(sw_vers -productVersion) == 12.7.6 ]] || refuse 'Apply only runs on macOS 12.7.6.'

for path in /Library /Library/LaunchDaemons "$tvk_dir" "$video_dir"; do
    [[ ! -L $path ]] || refuse "Refusing symlinked directory: $path"
    if [[ -e $path && ! -d $path ]]; then
        refuse "Expected a directory: $path"
    fi
done

targets=(
    "$video_dir/nvaf_fuc084"
    "$video_dir/nvaf_fuc085"
    "$video_dir/nvaf_fuc086"
    "$video_dir/vuc-h264-0"
    "$loader_dst"
    "$wrapper_dst"
    "$plist_dst"
)
backup_names=(nvaf_fuc084 nvaf_fuc085 nvaf_fuc086 vuc-h264-0 tvk-metal-video tvk-video-load.sh local.tvk.video.plist)
for target in "${targets[@]}"; do
    [[ ! -L $target ]] || refuse "Refusing symlinked target: $target"
    if [[ -e $target && ! -f $target ]]; then
        refuse "Expected a regular file or nothing: $target"
    fi
done

build_dir=
cleanup_build() {
    if [[ -n $build_dir && -d $build_dir ]]; then
        rm -rf "$build_dir"
    fi
}

# Build the loader as the person who ran sudo, never as root. A prebuilt
# --loader skips the compiler entirely. Either way the installed name is
# exactly tvk-metal-video, which the kext's root gate requires.
if [[ -z $loader_src ]]; then
    [[ -n ${SUDO_USER:-} && -n ${SUDO_UID:-} && $SUDO_UID != 0 ]] ||
        refuse 'Building the loader needs sudo from a regular user, or pass --loader PATH with a prebuilt tvk-metal-video.'
    case "$SUDO_USER" in
        *[!A-Za-z0-9._-]*) refuse "Unexpected sudo user name: $SUDO_USER" ;;
    esac
    [[ -x /usr/bin/clang ]] || refuse '/usr/bin/clang is missing; install the Command Line Tools or pass --loader PATH.'
    build_dir=$(mktemp -d /tmp/tvk-video-build.XXXXXXXX)
    trap cleanup_build EXIT
    trap 'exit 1' HUP INT TERM
    chown "$SUDO_UID" "$build_dir"
    chmod 700 "$build_dir"
    sudo -u "$SUDO_USER" /usr/bin/clang -arch x86_64 -mmacosx-version-min=12.0 -march=core2 \
        -O2 -Wall -Wextra -I"$vulkan_dir/core" -I"$vulkan_dir/backend" \
        "$vulkan_dir/video/tvkvideo.c" "$vulkan_dir/video/decode.c" \
        "$vulkan_dir/video/h264.c" "$vulkan_dir/video/vp4.c" \
        "$vulkan_dir/backend/tvk_iokit.c" \
        -framework IOKit -framework CoreFoundation \
        -o "$build_dir/tvk-metal-video"
    loader_src=$build_dir/tvk-metal-video
    check_regular "$loader_src"
    [[ -x $loader_src && $(file_size "$loader_src") -gt 0 ]] ||
        refuse 'The built loader is missing or empty. Nothing installed.'
fi

backup=$(mktemp -d /Library/TVK-video-backup.XXXXXXXX)
chmod 700 "$backup"
echo "Backup destination $backup"
existed=()
i=0
while [[ $i -lt ${#targets[@]} ]]; do
    if [[ -e ${targets[$i]} ]]; then
        cp -p "${targets[$i]}" "$backup/${backup_names[$i]}"
        cmp "${targets[$i]}" "$backup/${backup_names[$i]}"
        existed+=("${backup_names[$i]}")
    fi
    i=$((i + 1))
done
printf '%s\n' "${existed[@]:-}" >"$backup/existed"

committed=0
restore() {
    if [[ $committed == 1 ]]; then
        cleanup_build
        return
    fi
    trap '' HUP INT TERM
    trap - EXIT
    set +e
    launchctl bootout "system/$label" 2>/dev/null
    local j name target ok=1
    j=0
    while [[ $j -lt ${#targets[@]} ]]; do
        name=${backup_names[$j]}
        target=${targets[$j]}
        rm -f "$target"
        if [[ -f $backup/$name ]]; then
            cp -p "$backup/$name" "$target" && cmp -s "$backup/$name" "$target" || ok=0
        fi
        j=$((j + 1))
    done
    if [[ -f $backup/local.tvk.video.plist ]]; then
        launchctl bootstrap system "$plist_dst" 2>/dev/null || ok=0
    fi
    sync || ok=0
    cleanup_build
    if [[ $ok == 1 ]]; then
        echo "Install failed. Previous files are back in place. Backup at $backup." >&2
    else
        echo "Install failed and restore is INCOMPLETE. Check $backup before restarting." >&2
    fi
    exit 1
}
trap restore EXIT
trap 'exit 1' HUP INT TERM

install -d -o root -g wheel -m 755 "$tvk_dir" "$video_dir"
install -o root -g wheel -m 600 "$firmware_dir/nvaf_fuc084" "$video_dir/nvaf_fuc084"
install -o root -g wheel -m 600 "$firmware_dir/nvaf_fuc085" "$video_dir/nvaf_fuc085"
install -o root -g wheel -m 600 "$firmware_dir/nvaf_fuc086" "$video_dir/nvaf_fuc086"
install -o root -g wheel -m 644 "$firmware_dir/vuc-h264-0" "$video_dir/vuc-h264-0"
install -o root -g wheel -m 755 "$loader_src" "$loader_dst"
install -o root -g wheel -m 755 "$wrapper_src" "$wrapper_dst"
install -o root -g wheel -m 644 "$plist_src" "$plist_dst"

check_installed() {
    local path mode owner
    path=$1
    mode=$(stat -f '%Lp' "$path")
    owner=$(stat -f '%Su:%Sg' "$path")
    [[ $mode == "$2" && $owner == root:wheel ]] ||
        refuse "Installed $path has mode $mode owner $owner, expected $2 root:wheel."
}
check_installed "$video_dir/nvaf_fuc084" 600
check_installed "$video_dir/nvaf_fuc085" 600
check_installed "$video_dir/nvaf_fuc086" 600
check_installed "$video_dir/vuc-h264-0" 644
check_installed "$loader_dst" 755
check_installed "$wrapper_dst" 755
check_installed "$plist_dst" 644
cmp "$firmware_dir/nvaf_fuc084" "$video_dir/nvaf_fuc084"
cmp "$firmware_dir/nvaf_fuc085" "$video_dir/nvaf_fuc085"
cmp "$firmware_dir/nvaf_fuc086" "$video_dir/nvaf_fuc086"
cmp "$firmware_dir/vuc-h264-0" "$video_dir/vuc-h264-0"
cmp "$wrapper_src" "$wrapper_dst"
cmp "$plist_src" "$plist_dst"

launchctl bootout "system/$label" 2>/dev/null || true
launchctl bootstrap system "$plist_dst"
launchctl print "system/$label" >/dev/null
sync

committed=1
trap - EXIT HUP INT TERM
cleanup_build

echo "Video firmware start-up installed. Backup at $backup."
echo "Daemon system/$label runs now and at every start; log: $log_file"
bootarg_warning
echo 'Next: check the log for "video load: ok" or "video load: already on".'
echo 'Patina hardware decode stays off until its own preference is enabled.'
echo "Remove with: sudo bash $script_dir/video-load-remove.sh remove --apply"

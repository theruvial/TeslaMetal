#!/bin/bash
# SPDX-License-Identifier: MIT
# Root start-up step for the video engines. Installed as /Library/TVK/tvk-video-load.sh
# and run by the local.tvk.video LaunchDaemon. It only asks the loader to hand the
# engine firmware to TVKGPU; it does not touch the desktop start path.
set -uo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin

loader=/Library/TVK/tvk-metal-video
firmware_dir=/Library/TVK/video
retry_seconds=180
retry_interval=2

log() {
    printf '%s tvk-video: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*"
}

file_size() {
    wc -c <"$1" 2>/dev/null | tr -d '[:space:]'
}

check_firmware() {
    local name expected actual
    for pair in 'nvaf_fuc084 66048' 'nvaf_fuc085 50688' 'nvaf_fuc086 16128' 'vuc-h264-0 6400'; do
        name=${pair% *}
        expected=${pair#* }
        if [[ ! -f $firmware_dir/$name || -L $firmware_dir/$name ]]; then
            log "firmware file $firmware_dir/$name is missing; not retrying"
            return 1
        fi
        actual=$(file_size "$firmware_dir/$name")
        if [[ $actual != "$expected" ]]; then
            log "firmware file $firmware_dir/$name is $actual bytes, expected $expected; not retrying"
            return 1
        fi
    done
}

# tvkvideo=1 is a boot argument. If the running kernel plainly does not have it,
# retrying cannot help. If the value cannot be read, fall through to the loader.
bootargs=$(sysctl -n kern.bootargs 2>/dev/null || true)
if [[ -n $bootargs ]]; then
    case " $bootargs " in
        *' tvkvideo=1 '*) ;;
        *)
            log 'tvkvideo=1 is not in kern.bootargs; video firmware not loaded'
            exit 0
            ;;
    esac
fi

if [[ ! -x $loader || -L $loader ]]; then
    log "loader $loader is missing or not executable; not retrying"
    exit 0
fi
check_firmware || exit 0

deadline=$((SECONDS + retry_seconds))
attempt=0
while :; do
    attempt=$((attempt + 1))
    output=$("$loader" load "$firmware_dir" 2>&1)
    status=$?
    if [[ $status == 0 ]]; then
        # Includes "already on" (rc 5): a second load is success, not a failure.
        log "$output (attempt $attempt)"
        exit 0
    fi

    lower=$(printf '%s' "$output" | tr '[:upper:]' '[:lower:]')
    case "$lower" in
        *'off until restart'*|*'disabled until restart'*|*latched*|*'video load: failed'*)
            # The video-off latch is deliberate. Do not fight it; a restart clears it.
            # A generic "failed" is an unknown/permanent driver answer, not a
            # known transient one, so it is treated the same way.
            log "$output; video stays off until restart, not retrying"
            exit 0
            ;;
        *'no firmware'*|*'must be exactly'*|*'firmware missing'*|*'wrong size'*)
            log "$output; firmware problem, not retrying"
            exit 0
            ;;
    esac

    if (( SECONDS >= deadline )); then
        log "$output; giving up after $attempt attempts over ${retry_seconds}s"
        exit 1
    fi
    if (( attempt == 1 || attempt % 15 == 0 )); then
        log "$output; retrying (attempt $attempt)"
    fi
    sleep "$retry_interval"
done

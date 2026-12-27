#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
case "${1:-}" in [1-7]) ;; *) echo 'usage: bash raw/run.sh LAST NEW_DIRECTORY' >&2; exit 2;; esac
[[ $# == 2 || ( $# == 3 && $1 == 7 && $3 == --require-system ) ]] || exit 2
umask 077
mkdir -- "$2"
for ((step=1; step<=$1; ++step)); do
    build/tvk-raw "$step" "$2" || { cat "$2/raw-$step.json" >&2; exit 1; }
    cat "$2/raw-$step.json"
    if [[ $step == 6 ]]; then
        python3 -B raw/compare.py "$2" > "$2/pixels.json"
        cat "$2/pixels.json"
    fi
done
if [[ $1 == 7 ]]; then
    rc=0
    build/tvk-raw "${3:---system}" "$2" || rc=$?
    for step in 8 9 10 11 12; do
        [[ -f "$2/raw-$step.json" ]] || break
        cat "$2/raw-$step.json"
    done
    if [[ $rc != 0 ]]; then echo "system-memory probe failed or unavailable" >&2; exit "$rc"; fi
    if [[ ! -f "$2/raw-8.json" ]]; then echo "system memory disabled or legacy kernel, skipped" >&2; fi
fi

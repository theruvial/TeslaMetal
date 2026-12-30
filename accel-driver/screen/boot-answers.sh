#!/bin/bash
# bash screen/boot-answers.sh OUTDIR (new folder). Reads only; no sudo. Run before and after a swap and diff.
set -u
[[ $# == 1 && ! -e $1 ]] || { echo "usage: bash $0 NEW_OUTPUT_DIR" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1" || exit 1
o=$(cd "$1" && pwd)
xcrun clang "$here/boot-answers.c" -framework ApplicationServices -o "$o/answers" 2>"$o/build.txt" &&
    "$o/answers" >"$o/coregraphics.txt" 2>&1
ioreg -l -w0 -r -c IOFramebuffer >"$o/ioreg-framebuffers.txt"
ioreg -l -w0 -r -c IONDRVDevice >"$o/ioreg-nubs.txt"
ioreg -w0 -l -p IOPower >"$o/ioreg-power.txt"
# Registry ids rise with creation order: was our auxiliary collection there before the boot framebuffer?
ioreg -w0 | grep -E 'IGPU@0|NVDA,Display|\.Display_boot|IONDRVFramebuffer|TVKGPU|TVKAccel|TVKScreen' >"$o/order.txt"
kmutil inspect -B /System/Library/KernelCollections/BootKernelExtensions.kc 2>&1 | grep -E 'IOGraphics|IONDRV|IOPCIFamily' >"$o/boot-collection.txt"
kmutil showloaded 2>/dev/null | grep -E 'IOGraphics|IONDRV|IOPCIFamily|org\.thea' >"$o/loaded.txt"
log show --last boot --style compact 2>/dev/null |
    grep -E 'TVKScreen|TVKGPU::|TVKAccel::probe|Display_boot|IONDRV|kernelmanagerd.*(load|[Aa]ux)' | head -400 >"$o/boot-log.txt"
{ sysctl -n kern.bootargs; sysctl -n kern.boottime; pmset -g assertions; } >"$o/state.txt" 2>&1
rm -f "$o/answers"
echo "Written to $o"

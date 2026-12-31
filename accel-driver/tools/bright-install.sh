#!/bin/bash
# Test Mac only. sudo bash tools/bright-install.sh [remove]: builds tvk-bright and has it start at every login.
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
[[ $EUID == 0 && $(uname -s) == Darwin ]] || { echo "usage: sudo bash $0 [remove]" >&2; exit 2; }
cd "$(dirname "$0")"
agent=/Library/LaunchAgents/org.thea.tvkbright.plist
program=/usr/local/bin/tvk-bright
user=$(stat -f %u /dev/console) # who is logged in at the screen
launchctl bootout "gui/$user/org.thea.tvkbright" 2>/dev/null || true
if [[ ${1-} == remove ]]; then
    rm -f "$agent" "$program"
    echo Removed.
    exit 0
fi
build=$(mktemp -d)
clang -O2 -Wall -framework IOKit -framework CoreFoundation -framework CoreGraphics tvk-bright.c -o "$build/tvk-bright"
mkdir -p /usr/local/bin
install -o root -g wheel -m 755 "$build/tvk-bright" "$program"
install -o root -g wheel -m 644 org.thea.tvkbright.plist "$agent"
rm -rf "$build"
[[ $user == 0 ]] || launchctl bootstrap "gui/$user" "$agent"
echo Installed.

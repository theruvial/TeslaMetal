#!/bin/bash
# Switches the Night Shift reader on or off.  sudo nightshift.sh on [PROGRAM] | off      nightshift.sh status
# It serves the user who ran sudo.
set -euo pipefail
label=local.tvk.nightshift
program=/Library/TVK/tvknightshift
plist=/Library/LaunchDaemons/$label.plist
case "${1:-status}" in
on)
    uid=${SUDO_UID:?run it with sudo as the person whose Night Shift it is}
    source=${2:-"$(dirname "$0")/../build/tvknightshift"}
    mkdir -p /Library/TVK
    launchctl bootout "system/$label" 2>/dev/null || true
    install -o root -g wheel -m 755 "$source" "$program"
    cat >"$plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>Label</key><string>$label</string>
    <key>ProgramArguments</key><array><string>$program</string><string>$uid</string></array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
</dict></plist>
PLIST
    chown root:wheel "$plist"; chmod 644 "$plist"
    launchctl bootstrap system "$plist" ;;
off)
    launchctl bootout "system/$label" 2>/dev/null || true
    rm -f "$plist" "$program" /Library/TVK/nightshift ;;
status)
    launchctl print "system/$label" 2>/dev/null | grep -E 'state|pid' || echo off
    cat /Library/TVK/nightshift 2>/dev/null || true ;;
*) echo "usage: sudo $0 on [PROGRAM] | off; $0 status" >&2; exit 2 ;;
esac

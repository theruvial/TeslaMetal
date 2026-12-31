#!/bin/bash
# Switches the colour table follower on or off for the logged-in user. No sudo.  follow.sh on [PROGRAM] | off | status
set -euo pipefail
label=local.tvk.colourfollow
dir="$HOME/Library/TVK"
plist="$HOME/Library/LaunchAgents/$label.plist"
domain="gui/$(id -u)"
case "${1:-status}" in
on)
    program=${2:-"$(dirname "$0")/../build/tvkcolourfollow"}
    mkdir -p "$dir" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"
    launchctl bootout "$domain/$label" 2>/dev/null || true
    cp "$program" "$dir/tvkcolourfollow"
    cat >"$plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>Label</key><string>$label</string>
    <key>ProgramArguments</key><array><string>$dir/tvkcolourfollow</string></array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>
    <key>LimitLoadToSessionType</key><string>Aqua</string>
    <key>ProcessType</key><string>Background</string>
    <key>StandardOutPath</key><string>$HOME/Library/Logs/tvkcolourfollow.log</string>
</dict></plist>
PLIST
    launchctl bootstrap "$domain" "$plist" ;;
off)
    launchctl bootout "$domain/$label" 2>/dev/null || true
    rm -f "$plist" "$dir/tvkcolourfollow" ;;
status)
    launchctl print "$domain/$label" 2>/dev/null | grep -E 'state|pid' || echo off
    tail -5 "$HOME/Library/Logs/tvkcolourfollow.log" 2>/dev/null || true ;;
*) echo "usage: $0 on [PROGRAM] | off | status" >&2; exit 2 ;;
esac

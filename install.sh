#!/usr/bin/env bash
set -euo pipefail

LABEL="com.local.op1-wake-reset"
INSTALL_DIR="$HOME/Library/Application Support/op1-wake-reset"
PLIST_PATH="$HOME/Library/LaunchAgents/$LABEL.plist"
LOG_PATH="$HOME/Library/Logs/op1-wake-reset.log"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

VID="${1:-0x3367}"
PID="${2:-0x1964}"

mkdir -p "$INSTALL_DIR" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"

clang -O2 -Wall -Wextra -Werror \
  -framework CoreFoundation \
  -framework CoreGraphics \
  -framework IOKit \
  "$SCRIPT_DIR/op1-wake-reset.c" \
  -o "$INSTALL_DIR/op1-wake-reset"

cat > "$PLIST_PATH" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$LABEL</string>
    <key>ProgramArguments</key>
    <array>
        <string>$INSTALL_DIR/op1-wake-reset</string>
        <string>--vid</string>
        <string>$VID</string>
        <string>--pid</string>
        <string>$PID</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <true/>
    <key>ProcessType</key>
    <string>Background</string>
    <key>StandardOutPath</key>
    <string>$LOG_PATH</string>
    <key>StandardErrorPath</key>
    <string>$LOG_PATH</string>
</dict>
</plist>
EOF

plutil -lint "$PLIST_PATH"
launchctl bootout "gui/$(id -u)/$LABEL" 2>/dev/null || true
launchctl bootstrap "gui/$(id -u)" "$PLIST_PATH"

echo "Installed and started $LABEL (VID=$VID PID=$PID)"
echo "Logs: $LOG_PATH"

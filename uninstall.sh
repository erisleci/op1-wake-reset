#!/usr/bin/env bash
set -euo pipefail

LABEL="com.local.op1-wake-reset"
launchctl bootout "gui/$(id -u)/$LABEL" 2>/dev/null || true
rm -rf \
  "$HOME/Library/LaunchAgents/$LABEL.plist" \
  "$HOME/Library/Application Support/op1-wake-reset" \
  "$HOME/Library/Logs/op1-wake-reset.log"

echo "Uninstalled $LABEL"

#!/usr/bin/env bash
set -euo pipefail

PLIST_PATH="$HOME/Library/LaunchAgents/com.powera.macadapter.plist"
APP_PATH="$HOME/Applications/PowerA MacAdapter.app"
LEGACY_DIR="$HOME/Library/Application Support/PowerAMacAdapter"

echo "1) Unloading LaunchAgent..."
launchctl bootout "gui/$(id -u)" "$PLIST_PATH" 2>/dev/null || true
pkill -TERM -x "PowerA MacAdapter" 2>/dev/null || true

echo "2) Removing installed files..."
rm -f "$PLIST_PATH"
rm -rf "$APP_PATH" "$LEGACY_DIR"

echo "PowerA MacAdapter LaunchAgent uninstalled."

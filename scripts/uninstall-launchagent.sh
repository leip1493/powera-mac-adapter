#!/usr/bin/env bash
set -euo pipefail

PLIST_PATH="$HOME/Library/LaunchAgents/com.powera.macadapter.plist"
INSTALL_DIR="$HOME/Library/Application Support/PowerAMacAdapter"

echo "1) Descargando LaunchAgent..."
launchctl bootout "gui/$(id -u)" "$PLIST_PATH" 2>/dev/null || true

echo "2) Eliminando archivos instalados..."
rm -f "$PLIST_PATH"
rm -rf "$INSTALL_DIR"

echo "PowerA MacAdapter LaunchAgent desinstalado correctamente."

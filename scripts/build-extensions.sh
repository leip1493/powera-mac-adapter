#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXT_SRC="$REPO_DIR/extension"
OUT_CHROMIUM="$REPO_DIR/build/extension-chromium"
OUT_FIREFOX="$REPO_DIR/build/extension-firefox"

echo "Building browser extensions..."

rm -rf "$OUT_CHROMIUM" "$OUT_FIREFOX"
mkdir -p "$OUT_CHROMIUM" "$OUT_FIREFOX"

# Chromium (Chrome / Edge / Brave / Arc / Vivaldi)
cp -R "$EXT_SRC/"* "$OUT_CHROMIUM/"
rm -f "$OUT_CHROMIUM/manifest.firefox.json"

# Firefox (MV3 event page)
cp -R "$EXT_SRC/"* "$OUT_FIREFOX/"
mv "$OUT_FIREFOX/manifest.firefox.json" "$OUT_FIREFOX/manifest.json"

# Validate manifests
python3 -m json.tool "$OUT_CHROMIUM/manifest.json" >/dev/null
python3 -m json.tool "$OUT_FIREFOX/manifest.json" >/dev/null

echo "  Chromium: $OUT_CHROMIUM"
echo "  Firefox : $OUT_FIREFOX"

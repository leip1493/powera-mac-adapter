#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$REPO_DIR/resources/Info.plist")"
UNIVERSAL=false
SKIP_DMG=false

while [ $# -gt 0 ]; do
	case "$1" in
		--version)
			VERSION="${2:-}"
			VERSION="${VERSION#v}"
			shift 2
			;;
		--universal)
			UNIVERSAL=true
			shift
			;;
		--skip-dmg)
			SKIP_DMG=true
			shift
			;;
		-h|--help)
			cat <<EOF
Usage: $0 [--version <ver>] [--universal] [--skip-dmg]

Builds and packages release artifacts into dist/:
  - PowerA-MacAdapter-v<ver>-macos.zip
  - PowerA-MacAdapter-v<ver>-macos.dmg   (unless --skip-dmg)
  - powera-extension-chromium-v<ver>.zip
  - powera-extension-firefox-v<ver>.xpi
  - SHA256SUMS.txt
EOF
			exit 0
			;;
		*)
			echo "Error: unknown option '$1'" >&2
			exit 2
			;;
	esac
done

if [ -z "$VERSION" ]; then
	echo "Error: empty version." >&2
	exit 1
fi

ARCH_FLAGS=""
if [ "$UNIVERSAL" = true ]; then
	ARCH_FLAGS="-arch arm64 -arch x86_64"
fi

echo "==> Packaging PowerA MacAdapter v$VERSION (universal=$UNIVERSAL, skip_dmg=$SKIP_DMG)"

make -C "$REPO_DIR" clean
if [ -n "$ARCH_FLAGS" ]; then
	make -C "$REPO_DIR" ARCH_FLAGS="$ARCH_FLAGS" all
else
	make -C "$REPO_DIR" all
fi
"$REPO_DIR/scripts/build-extensions.sh"

codesign --verify --deep --strict "$REPO_DIR/build/PowerA MacAdapter.app"

STAGE_ROOT="$REPO_DIR/build/release-stage"
STAGE_NAME="PowerA-MacAdapter-v$VERSION"
STAGE_DIR="$STAGE_ROOT/$STAGE_NAME"
DIST_DIR="$REPO_DIR/dist"

rm -rf "$STAGE_ROOT" "$DIST_DIR"
mkdir -p "$STAGE_DIR/bin" "$STAGE_DIR/profiles" "$DIST_DIR"

cp -R "$REPO_DIR/build/PowerA MacAdapter.app" "$STAGE_DIR/"
cp "$REPO_DIR/build/powera_bridge" "$REPO_DIR/build/powera_keys" "$REPO_DIR/build/usb_probe" "$STAGE_DIR/bin/"
cp "$REPO_DIR/profiles/"*.json "$STAGE_DIR/profiles/"
cp "$REPO_DIR/scripts/install-launchagent.sh" "$REPO_DIR/scripts/uninstall-launchagent.sh" "$REPO_DIR/scripts/setup-local-cert.sh" "$STAGE_DIR/"
chmod +x "$STAGE_DIR/install-launchagent.sh" "$STAGE_DIR/uninstall-launchagent.sh" "$STAGE_DIR/setup-local-cert.sh"
cp "$REPO_DIR/README.md" "$REPO_DIR/README.es.md" "$STAGE_DIR/"
mkdir -p "$STAGE_DIR/web"
cp "$REPO_DIR/web/tester.html" "$STAGE_DIR/web/"

MACOS_ZIP="$DIST_DIR/${STAGE_NAME}-macos.zip"
echo "==> Creating $MACOS_ZIP"
ditto -c -k --sequesterRsrc --keepParent "$STAGE_DIR" "$MACOS_ZIP"

if [ "$SKIP_DMG" = false ]; then
	MACOS_DMG="$DIST_DIR/${STAGE_NAME}-macos.dmg"
	echo "==> Creating $MACOS_DMG"
	hdiutil create -volname "PowerA MacAdapter $VERSION" -srcfolder "$STAGE_DIR" -ov -format UDZO "$MACOS_DMG"
fi

CHROMIUM_ZIP="$DIST_DIR/powera-extension-chromium-v${VERSION}.zip"
echo "==> Creating $CHROMIUM_ZIP"
(cd "$REPO_DIR/build/extension-chromium" && zip -qr "$CHROMIUM_ZIP" .)

FIREFOX_XPI="$DIST_DIR/powera-extension-firefox-v${VERSION}.xpi"
echo "==> Creating $FIREFOX_XPI"
(cd "$REPO_DIR/build/extension-firefox" && zip -qr "$FIREFOX_XPI" .)

echo "==> Generating SHA256SUMS.txt"
(cd "$DIST_DIR" && shasum -a 256 ./* > SHA256SUMS.txt)

echo "==> Done:"
ls -lh "$DIST_DIR"

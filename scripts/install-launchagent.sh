#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_NAME="PowerA MacAdapter.app"
DEFAULT_SIGN_IDENTITY="PowerA MacAdapter Local"
PREBUILT_ONLY=false
SIGN_IDENTITY="${POWERA_SIGN_IDENTITY:-}"
RESET_TCC=true
NO_RELAUNCH=false
TCC_WAS_RESET=false
DID_RELAUNCH=false

while [ $# -gt 0 ]; do
	case "$1" in
		--prebuilt)
			PREBUILT_ONLY=true
			shift
			;;
		--sign-identity)
			if [ $# -lt 2 ]; then
				echo "Error: --sign-identity requires a certificate name." >&2
				exit 2
			fi
			SIGN_IDENTITY="$2"
			shift 2
			;;
		--no-reset-tcc)
			RESET_TCC=false
			shift
			;;
		--no-relaunch)
			NO_RELAUNCH=true
			shift
			;;
		-h|--help)
			cat <<EOF
Usage: $0 [--prebuilt] [--sign-identity <name>] [--no-reset-tcc] [--no-relaunch]

Installs PowerA MacAdapter.app to ~/Applications/ and registers the launchd USB auto-launch agent.
  --prebuilt              Skip compilation and install an existing $APP_NAME bundle.
  --sign-identity <name>  Sign with a Keychain code-signing certificate so macOS preserves
                          Accessibility permission across rebuilds (env: POWERA_SIGN_IDENTITY).
                          Auto-uses "$DEFAULT_SIGN_IDENTITY" if present in your Keychain.
  --no-reset-tcc          Do not automatically clear stale Accessibility entries on ad-hoc upgrades.
  --no-relaunch           Do not automatically relaunch the updated app after installing.
EOF
			exit 0
			;;
		*)
			echo "Error: unknown option '$1'" >&2
			exit 2
			;;
	esac
done

INSTALL_DIR="$HOME/Applications"
INSTALL_APP="$INSTALL_DIR/$APP_NAME"
INSTALL_BIN="$INSTALL_APP/Contents/MacOS/PowerA MacAdapter"
LEGACY_DIR="$HOME/Library/Application Support/PowerAMacAdapter"
LEGACY_APP="$LEGACY_DIR/$APP_NAME"
PLIST_DIR="$HOME/Library/LaunchAgents"
PLIST_PATH="$PLIST_DIR/com.powera.macadapter.plist"
LOG_DIR="$HOME/Library/Logs"
LOG_PATH="$LOG_DIR/powera-mac-adapter.log"
LABEL="com.powera.macadapter"

SOURCE_APP=""
if [ -d "$SCRIPT_DIR/$APP_NAME" ]; then
	SOURCE_APP="$SCRIPT_DIR/$APP_NAME"
	PREBUILT_ONLY=true
elif [ "$PREBUILT_ONLY" = true ] && [ -d "$SCRIPT_DIR/../build/$APP_NAME" ]; then
	SOURCE_APP="$(cd "$SCRIPT_DIR/.." && pwd)/build/$APP_NAME"
elif [ -f "$SCRIPT_DIR/../Makefile" ] && [ "$PREBUILT_ONLY" = false ]; then
	REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
	echo "1) Building $APP_NAME..."
	make -C "$REPO_DIR" app
	SOURCE_APP="$REPO_DIR/build/$APP_NAME"
elif [ -d "$SCRIPT_DIR/../build/$APP_NAME" ]; then
	SOURCE_APP="$(cd "$SCRIPT_DIR/.." && pwd)/build/$APP_NAME"
else
	echo "Error: could not find $APP_NAME or Makefile to build it." >&2
	exit 1
fi

if [ "$PREBUILT_ONLY" = true ]; then
	echo "1) Using prebuilt $SOURCE_APP..."
fi

if [ -z "$SIGN_IDENTITY" ]; then
	if security find-identity -v -p codesigning 2>/dev/null | grep -qF "\"$DEFAULT_SIGN_IDENTITY\""; then
		SIGN_IDENTITY="$DEFAULT_SIGN_IDENTITY"
	else
		SIGN_IDENTITY="-"
	fi
fi

OLD_REQ=""
if [ -d "$INSTALL_APP" ]; then
	OLD_REQ="$(codesign -dv -r - "$INSTALL_APP" 2>&1 | grep '^# designated =>' || true)"
elif [ -d "$LEGACY_APP" ]; then
	OLD_REQ="$(codesign -dv -r - "$LEGACY_APP" 2>&1 | grep '^# designated =>' || true)"
fi

WAS_RUNNING=false
if pgrep -x "PowerA MacAdapter" >/dev/null 2>&1; then
	WAS_RUNNING=true
fi

USB_PRESENT=false
if ioreg -p IOUSB -l -w 0 2>/dev/null | grep -q '"idProduct" = 8202'; then
	USB_PRESENT=true
fi

if [ "$WAS_RUNNING" = true ]; then
	echo "   Stopping running instance..."
	launchctl bootout "gui/$(id -u)" "$PLIST_PATH" 2>/dev/null || true
	pkill -TERM -x "PowerA MacAdapter" 2>/dev/null || true
	for _ in 1 2 3 4 5; do
		if ! pgrep -x "PowerA MacAdapter" >/dev/null 2>&1; then
			break
		fi
		sleep 0.2
	done
fi

echo "2) Installing to $INSTALL_APP..."
mkdir -p "$INSTALL_DIR" "$PLIST_DIR" "$LOG_DIR"
rm -rf "$INSTALL_APP"
cp -R "$SOURCE_APP" "$INSTALL_APP"
if [ -d "$LEGACY_APP" ]; then
	echo "   Removing legacy copy at $LEGACY_APP..."
	rm -rf "$LEGACY_APP"
	rmdir "$LEGACY_DIR" 2>/dev/null || true
fi
xattr -dr com.apple.quarantine "$INSTALL_APP" 2>/dev/null || true

if [ "$SIGN_IDENTITY" != "-" ]; then
	echo "   Signing with certificate: $SIGN_IDENTITY"
	codesign --force --deep --sign "$SIGN_IDENTITY" --identifier "$LABEL" "$INSTALL_APP"
else
	echo "   Signing ad-hoc (-)"
	codesign --force --deep --sign - "$INSTALL_APP"
fi

NEW_REQ="$(codesign -dv -r - "$INSTALL_APP" 2>&1 | grep '^# designated =>' || true)"
if [ "$SIGN_IDENTITY" = "-" ] && [ -n "$OLD_REQ" ] && [ "$OLD_REQ" != "$NEW_REQ" ] && [ "$RESET_TCC" = true ]; then
	echo "   Clearing stale Accessibility entry (ad-hoc signature changed)..."
	tccutil reset Accessibility "$LABEL" 2>/dev/null || true
	TCC_WAS_RESET=true
fi

echo "3) Writing LaunchAgent USB listener to $PLIST_PATH..."
cat > "$PLIST_PATH" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>Label</key>
	<string>$LABEL</string>
	<key>ProgramArguments</key>
	<array>
		<string>$INSTALL_BIN</string>
		<string>--launchd</string>
		<string>--exit-on-disconnect</string>
	</array>
	<key>LaunchEvents</key>
	<dict>
		<key>com.apple.iokit.matching</key>
		<dict>
			<key>PowerA-20d6-200a</key>
			<dict>
				<key>IOProviderClass</key>
				<string>IOUSBHostDevice</string>
				<key>idVendor</key>
				<integer>8406</integer>
				<key>idProduct</key>
				<integer>8202</integer>
				<key>IOMatchLaunchStream</key>
				<true/>
			</dict>
		</dict>
	</dict>
	<key>StandardOutPath</key>
	<string>$LOG_PATH</string>
	<key>StandardErrorPath</key>
	<string>$LOG_PATH</string>
</dict>
</plist>
EOF

plutil -lint "$PLIST_PATH"

echo "4) Registering LaunchAgent with launchd..."
launchctl bootout "gui/$(id -u)" "$PLIST_PATH" 2>/dev/null || true
launchctl bootstrap "gui/$(id -u)" "$PLIST_PATH"

if [ "$NO_RELAUNCH" = false ] && { [ "$WAS_RUNNING" = true ] || [ "$USB_PRESENT" = true ]; }; then
	echo "5) Relaunching updated app (no need to unplug USB)..."
	if launchctl kickstart -k "gui/$(id -u)/$LABEL" 2>/dev/null; then
		DID_RELAUNCH=true
	elif open -g "$INSTALL_APP" --args --exit-on-disconnect 2>/dev/null; then
		DID_RELAUNCH=true
	fi
fi

if [ "$SIGN_IDENTITY" != "-" ]; then
	SIGN_SUMMARY="Certificate ($SIGN_IDENTITY)"
else
	SIGN_SUMMARY="Ad-hoc (-)"
fi

cat <<EOF

Installed successfully:
  App     : $INSTALL_APP
  Signing : $SIGN_SUMMARY
  Agent   : $PLIST_PATH
  Log     : $LOG_PATH
EOF

if [ "$DID_RELAUNCH" = true ]; then
	echo "  Status  : Relaunched automatically."
fi

if [ "$TCC_WAS_RESET" = true ]; then
	cat <<EOF

Note: The previous Accessibility entry was reset because the ad-hoc build hash changed.
      Re-enable "PowerA MacAdapter" in System Settings → Privacy & Security → Accessibility.
EOF
fi

if [ "$SIGN_IDENTITY" = "-" ]; then
	cat <<EOF

Tip: Run './scripts/setup-local-cert.sh' (or 'make cert') once to keep Accessibility
     permission permanently across all future updates.
EOF
fi

cat <<EOF

Next steps:
  1. In Edge/Chrome/Firefox, keep the PowerA MacAdapter extension in "Auto" mode.
  2. The first time the controller icon appears next to the clock, click it and
     grant Accessibility permission to "PowerA MacAdapter" for keyboard/mouse mapping.
EOF

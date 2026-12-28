#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_NAME="PowerA MacAdapter.app"
BUILD_APP="$REPO_DIR/build/$APP_NAME"
INSTALL_DIR="$HOME/Library/Application Support/PowerAMacAdapter"
INSTALL_APP="$INSTALL_DIR/$APP_NAME"
INSTALL_BIN="$INSTALL_APP/Contents/MacOS/PowerA MacAdapter"
PLIST_DIR="$HOME/Library/LaunchAgents"
PLIST_PATH="$PLIST_DIR/com.powera.macadapter.plist"
LOG_DIR="$HOME/Library/Logs"
LOG_PATH="$LOG_DIR/powera-mac-adapter.log"
LABEL="com.powera.macadapter"

echo "1) Compilando $APP_NAME..."
make -C "$REPO_DIR" app

echo "2) Instalando en $INSTALL_APP..."
mkdir -p "$INSTALL_DIR" "$PLIST_DIR" "$LOG_DIR"
rm -rf "$INSTALL_APP"
cp -R "$BUILD_APP" "$INSTALL_APP"
codesign --force --deep --sign - "$INSTALL_APP"

echo "3) Generando LaunchAgent USB en $PLIST_PATH..."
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

echo "4) Registrando LaunchAgent en launchd..."
launchctl bootout "gui/$(id -u)" "$PLIST_PATH" 2>/dev/null || true
launchctl bootstrap "gui/$(id -u)" "$PLIST_PATH"

cat <<EOF

Instalado correctamente:
  App     : $INSTALL_APP
  Agent   : $PLIST_PATH
  Log     : $LOG_PATH

Siguientes pasos:
  1. En Edge/Chrome, deja la extension PowerA MacAdapter en modo "Bridge WebSocket".
  2. La primera vez que se abra el icono de mando junto al reloj, haz clic en el y
     otorga permiso de Accesibilidad a "PowerA MacAdapter" si quieres teclado/raton.
  3. Desenchufa y vuelve a enchufar el control PowerA por USB: el icono aparecera
     automaticamente al conectar y se cerrara solo al desconectar.
EOF

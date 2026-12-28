#!/usr/bin/env bash
set -euo pipefail

CERT_NAME="PowerA MacAdapter Local"
KEYCHAIN="$HOME/Library/Keychains/login.keychain-db"
FORCE=false

while [ $# -gt 0 ]; do
	case "$1" in
		--name)
			if [ $# -lt 2 ]; then
				echo "Error: --name requires a certificate name." >&2
				exit 2
			fi
			CERT_NAME="$2"
			shift 2
			;;
		--keychain)
			if [ $# -lt 2 ]; then
				echo "Error: --keychain requires a keychain path." >&2
				exit 2
			fi
			KEYCHAIN="$2"
			shift 2
			;;
		--force)
			FORCE=true
			shift
			;;
		-h|--help)
			cat <<EOF
Usage: $0 [--name <cert-name>] [--keychain <path>] [--force]

Creates a free, local, self-signed Code Signing certificate in your login Keychain
so macOS preserves Accessibility permission permanently across rebuilds/updates.

Options:
  --name <cert-name>  Certificate Common Name (default: "PowerA MacAdapter Local").
  --keychain <path>   Target keychain (default: ~/Library/Keychains/login.keychain-db).
  --force             Create a new certificate even if one with this name already exists.
EOF
			exit 0
			;;
		*)
			echo "Error: unknown option '$1'" >&2
			exit 2
			;;
	esac
done

if [ "$FORCE" = false ] && security find-identity -v -p codesigning "$KEYCHAIN" 2>/dev/null | grep -qF "\"$CERT_NAME\""; then
	echo "Certificate \"$CERT_NAME\" is already installed and ready for code signing."
	echo "Run 'make update' (or ./scripts/install-launchagent.sh) to build and install with it."
	exit 0
fi

OPENSSL_BIN="/usr/bin/openssl"
if [ ! -x "$OPENSSL_BIN" ]; then
	OPENSSL_BIN="$(command -v openssl)"
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

CFG="$TMP_DIR/cert.cnf"
KEY="$TMP_DIR/cert.key"
CRT="$TMP_DIR/cert.crt"
P12="$TMP_DIR/cert.p12"
P12_PASS="$("$OPENSSL_BIN" rand -hex 16)"

cat > "$CFG" <<EOF
[req]
distinguished_name = dn
x509_extensions = v3_codesign
prompt = no

[dn]
CN = $CERT_NAME

[v3_codesign]
basicConstraints = CA:FALSE
keyUsage = critical, digitalSignature
extendedKeyUsage = critical, codeSigning
subjectKeyIdentifier = hash
EOF

echo "1) Generating local Code Signing certificate: \"$CERT_NAME\"..."
"$OPENSSL_BIN" req -x509 -newkey rsa:2048 -nodes -days 3650 \
	-config "$CFG" -extensions v3_codesign \
	-keyout "$KEY" -out "$CRT" 2>/dev/null

"$OPENSSL_BIN" pkcs12 -export \
	-inkey "$KEY" -in "$CRT" -out "$P12" \
	-passout "pass:$P12_PASS"

echo "2) Importing into Keychain ($KEYCHAIN)..."
security import "$P12" -k "$KEYCHAIN" -P "$P12_PASS" \
	-T /usr/bin/codesign -T /usr/bin/security >/dev/null

echo "3) Trusting certificate for code signing (macOS may ask for Touch ID / password once)..."
security add-trusted-cert -r trustRoot -p codeSign -k "$KEYCHAIN" "$CRT"

if security find-identity -v -p codesigning "$KEYCHAIN" 2>/dev/null | grep -qF "\"$CERT_NAME\""; then
	echo ""
	echo "Success! \"$CERT_NAME\" is ready."
	echo "Next step: run 'make update' (or ./scripts/install-launchagent.sh)."
	echo "macOS will now keep Accessibility permission across future updates."
else
	echo "Warning: certificate was imported, but is not yet listed as a valid code-signing identity." >&2
	echo "Check Keychain Access for \"$CERT_NAME\" and ensure it is trusted for Code Signing." >&2
	exit 1
fi

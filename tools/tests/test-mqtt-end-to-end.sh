#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
CORE_LIB=${TELAVIVA_CORE_LIB:-"$ROOT/target/aarch64-apple-darwin/release/libtelaviva_core.a"}
if [ ! -f "$CORE_LIB" ]; then
  printf '%s\n' "Missing Rust core library: $CORE_LIB" >&2
  printf '%s\n' "Build it with: cargo build --release --target aarch64-apple-darwin -p telaviva-core" >&2
  exit 2
fi
if ! command -v node >/dev/null 2>&1; then
  printf '%s\n' "Node.js is required to run tools/tests/mqtt-test-server.mjs" >&2
  exit 2
fi
if ! command -v openssl >/dev/null 2>&1; then
  printf '%s\n' "openssl is required to make the self-signed certificate of the TLS test" >&2
  exit 2
fi
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
# A self-signed certificate for 127.0.0.1, made for this run only inside the temporary directory, which is removed on exit.
# The client must refuse it, so the key is never committed and never leaves the run.
cat > "$TEMP_DIR/openssl.cnf" <<'EOF'
[req]
distinguished_name = req_dn
prompt = no
x509_extensions = tls_ext
[req_dn]
CN = 127.0.0.1
[tls_ext]
subjectAltName = IP:127.0.0.1
extendedKeyUsage = serverAuth
EOF
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -config "$TEMP_DIR/openssl.cnf" \
  -keyout "$TEMP_DIR/tls-key.pem" -out "$TEMP_DIR/tls-cert.pem"
swiftc -D TELAVIVA_CORE \
  -import-objc-header "$ROOT/native/macos/TelaViva/TelaViva-Bridging-Header.h" \
  -I "$ROOT/include" \
  "$ROOT/native/macos/TelaViva/SensorSettings.swift" \
  "$ROOT/native/macos/TelaViva/MqttBridge.swift" \
  "$ROOT/native/macos/TelaViva/MqttTransport.swift" \
  "$ROOT/native/macos/TelaViva/MqttDriver.swift" \
  "$ROOT/native/macos/Tests/MqttEndToEndTests.swift" \
  "$CORE_LIB" -lc++ -lz \
  -framework Network -framework Security \
  -o "$TEMP_DIR/mqtt-end-to-end-tests"
"$TEMP_DIR/mqtt-end-to-end-tests" "$ROOT/tools/tests/mqtt-test-server.mjs" \
  "$TEMP_DIR/tls-cert.pem" "$TEMP_DIR/tls-key.pem"

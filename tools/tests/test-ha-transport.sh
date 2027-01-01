#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/SensorSettings.swift" \
  "$ROOT/native/macos/TelaViva/HaBridge.swift" \
  "$ROOT/native/macos/TelaViva/HaTransport.swift" \
  "$ROOT/native/macos/Tests/HaTransportTests.swift" \
  -framework Network -framework Security \
  -o "$TEMP_DIR/ha-transport-tests"
"$TEMP_DIR/ha-transport-tests"

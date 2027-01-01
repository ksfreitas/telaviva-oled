#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/SensorSettings.swift" \
  "$ROOT/native/macos/TelaViva/SensorTokenStore.swift" \
  "$ROOT/native/macos/TelaViva/HaBridge.swift" \
  "$ROOT/native/macos/TelaViva/HaTransport.swift" \
  "$ROOT/native/macos/TelaViva/HaDriver.swift" \
  "$ROOT/native/macos/TelaViva/SensorService.swift" \
  "$ROOT/native/macos/Tests/SensorServiceTests.swift" \
  -framework Network -framework Security \
  -o "$TEMP_DIR/sensor-service-tests"
"$TEMP_DIR/sensor-service-tests"

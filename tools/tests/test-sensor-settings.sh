#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/SensorSettings.swift" \
  "$ROOT/native/macos/Tests/SensorSettingsTests.swift" \
  -o "$TEMP_DIR/sensor-settings-tests"
"$TEMP_DIR/sensor-settings-tests"

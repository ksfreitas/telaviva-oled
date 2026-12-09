#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/Theme.swift" \
  "$ROOT/native/macos/TelaViva/StepperValue.swift" \
  "$ROOT/native/macos/Tests/ThemeTests.swift" \
  -o "$TEMP_DIR/theme-tests"
"$TEMP_DIR/theme-tests"

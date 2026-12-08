#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/CapsuleSliderMath.swift" \
  "$ROOT/native/macos/Tests/CapsuleSliderTests.swift" \
  -o "$TEMP_DIR/capsule-slider-tests"
"$TEMP_DIR/capsule-slider-tests"

#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/FaceConfidence.swift" \
  "$ROOT/native/macos/Tests/FaceConfidenceTests.swift" \
  -o "$TEMP_DIR/face-confidence-tests"
"$TEMP_DIR/face-confidence-tests"

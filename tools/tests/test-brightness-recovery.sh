#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/BrightnessRecoveryPolicy.swift" \
  "$ROOT/native/macos/Tests/BrightnessRecoveryPolicyTests.swift" \
  -o "$TEMP_DIR/brightness-recovery-tests"
"$TEMP_DIR/brightness-recovery-tests"

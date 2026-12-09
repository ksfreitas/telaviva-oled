#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/OsdLogic.swift" \
  "$ROOT/native/macos/Tests/OsdLogicTests.swift" \
  -o "$TEMP_DIR/osd-logic-tests"
"$TEMP_DIR/osd-logic-tests"

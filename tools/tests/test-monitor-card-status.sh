#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/MonitorCardStatus.swift" \
  "$ROOT/native/macos/Tests/MonitorCardStatusTests.swift" \
  -o "$TEMP_DIR/monitor-card-status-tests"
"$TEMP_DIR/monitor-card-status-tests"

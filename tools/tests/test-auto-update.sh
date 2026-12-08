#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/AutoUpdateScheduler.swift" \
  "$ROOT/native/macos/Tests/AutoUpdateSchedulerTests.swift" \
  -o "$TEMP_DIR/auto-update-scheduler-tests"
"$TEMP_DIR/auto-update-scheduler-tests"

#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/SettingsNavigation.swift" \
  "$ROOT/native/macos/Tests/SettingsNavigationTests.swift" \
  -o "$TEMP_DIR/settings-navigation-tests"
"$TEMP_DIR/settings-navigation-tests"

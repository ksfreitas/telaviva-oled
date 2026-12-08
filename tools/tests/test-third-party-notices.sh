#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/ThirdPartyNotices.swift" \
  "$ROOT/native/macos/Tests/ThirdPartyNoticesTests.swift" \
  -o "$TEMP_DIR/third-party-notices-tests"
"$TEMP_DIR/third-party-notices-tests"

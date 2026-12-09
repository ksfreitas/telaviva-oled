#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TEMP_DIR=$(mktemp -d)
trap 'rm -rf "$TEMP_DIR"' EXIT HUP INT TERM
swiftc "$ROOT/native/macos/TelaViva/MonitorIdentity.swift" \
  "$ROOT/native/macos/Tests/MonitorIdentityTests.swift" \
  -o "$TEMP_DIR/monitor-identity-tests"
"$TEMP_DIR/monitor-identity-tests"

# Source guard: MacDDCController.swift must build both monitor ids with
# MonitorIdentity.id, and no monitor id may interpolate the connector location.
MAC_DDC="$ROOT/native/macos/TelaViva/MacDDCController.swift"
if [ ! -f "$MAC_DDC" ]; then
  echo "monitor identity guard: missing $MAC_DDC" >&2
  exit 1
fi
id_sites=$(grep -c 'MonitorIdentity.id(' "$MAC_DDC" || true)
if [ "$id_sites" -lt 2 ]; then
  echo "monitor identity guard: MacDDCController.swift must call MonitorIdentity.id( at both id sites (found $id_sites)" >&2
  exit 1
fi
if grep -n -F -e '-\(location)"' -e '-\(transport.location)"' "$MAC_DDC"; then
  echo "monitor identity guard: MacDDCController.swift builds a monitor id from the connector location (lines above)" >&2
  exit 1
fi

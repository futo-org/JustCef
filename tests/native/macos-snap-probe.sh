#!/bin/bash
set -euo pipefail

work=$(mktemp -d "${TMPDIR:-/tmp}/justcef-snap.XXXXXX")
trap 'rm -rf "$work"' EXIT
app="$work/Snap.app"
mkdir -p "$app/Contents/MacOS"
cat > "$app/Contents/Info.plist" <<'PLIST'
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>Snap</string>
<key>CFBundleIdentifier</key><string>org.justcef.SnapTest</string>
<key>CFBundleName</key><string>Snap</string>
<key>CFBundlePackageType</key><string>APPL</string>
</dict></plist>
PLIST
xcrun swiftc -warnings-as-errors "$(dirname "$0")/macos-snap-probe.swift" -o "$app/Contents/MacOS/Snap"
open -n -W --env "SNAP_OUTPUT=$work" --stdout "$work/log" --stderr "$work/errors" "$app" --args "$@"
cat "$work/errors" >&2
cat "$work/log"
if [[ -n "${SNAP_OUTPUT:-}" && -f "$work/initial.png" ]]; then
    mkdir -p "$SNAP_OUTPUT"
    cp "$work"/*.png "$SNAP_OUTPUT/"
fi
if [[ " $* " == *" --manual "* ]]; then
    grep -q '^Manual mode' "$work/log"
    exit
fi
grep -qx 'PASS complete' "$work/log"

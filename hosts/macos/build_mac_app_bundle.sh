#!/usr/bin/env bash
# Builds BriansTriadOS.app. usage: build_mac_app_bundle.sh [output directory]
# TRIADOS_SIGN_ID selects a signing identity; the default signs for this Mac only.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
out=${1:-$repo/build}
mkdir -p "$out"; out=$(cd "$out" && pwd)
work=$out/mac-build app=$out/BriansTriadOS.app
arch=$(uname -m) min=14.0

cmake -S "$repo" -B "$work" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=$min >/dev/null
cmake --build "$work" --parallel

rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/GuestTools"
cp "$here/Info.plist" "$app/Contents/Info.plist"
cp "$work/triados" "$app/Contents/MacOS/triados"
flags=(-O -swift-version 5 -target "$arch-apple-macos$min" -import-objc-header "$here/Bridging.h" -L "$work" -ltriados_core -lz -lc++)
swiftc "${flags[@]}" -parse-as-library -framework SwiftUI -framework AppKit -framework Virtualization \
  "$here"/*.swift -o "$app/Contents/MacOS/BriansTriadOS"
swiftc "${flags[@]}" -framework AppKit "$here/Pasteboard.swift" "$here/agent/main.swift" -o "$app/Contents/Resources/GuestTools/triados-agent"
cp "$here/agent/install.command" "$app/Contents/Resources/GuestTools/"

icons=$work/AppIcon.iconset; rm -rf "$icons"; mkdir -p "$icons"
for s in 16 32 128 256 512; do
  sips -z $s $s "$repo/assets/brianstriados.png" --out "$icons/icon_${s}x$s.png" >/dev/null
  sips -z $((s*2)) $((s*2)) "$repo/assets/brianstriados.png" --out "$icons/icon_${s}x$s@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$app/Contents/Resources/AppIcon.icns"

sign=(codesign --force --sign "${TRIADOS_SIGN_ID:--}")
[ -n "${TRIADOS_SIGN_ID:-}" ] && sign+=(--options runtime --timestamp)
"${sign[@]}" "$app/Contents/Resources/GuestTools/triados-agent"
"${sign[@]}" "$app/Contents/MacOS/triados"
"${sign[@]}" --entitlements "$here/TriadOS.entitlements" "$app"
codesign --verify --strict "$app"
echo "Built $app"

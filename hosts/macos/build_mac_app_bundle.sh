#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${1:-${SCRIPT_DIR}/../../build}"
APP_BUNDLE="${OUT_DIR}/BriansTriadOS.app"

mkdir -p "${APP_BUNDLE}/Contents/MacOS" "${APP_BUNDLE}/Contents/Resources"
cp "${SCRIPT_DIR}/Info.plist" "${APP_BUNDLE}/Contents/Info.plist"

echo "[1/2] Compiling BriansTriadOS SwiftUI + Virtualization.framework binary..."
swiftc \
    -framework SwiftUI \
    -framework AppKit \
    -framework Virtualization \
    "${SCRIPT_DIR}/TriadMacHost.swift" \
    "${SCRIPT_DIR}/TriadApp.swift" \
    -o "${APP_BUNDLE}/Contents/MacOS/BriansTriadOS"

echo "[2/2] Applying ad-hoc codesign with com.apple.security.virtualization entitlement..."
codesign --force --sign - \
    --entitlements "${SCRIPT_DIR}/TriadOS.entitlements" \
    "${APP_BUNDLE}"

echo "[PASS] Signed macOS application bundle ready at: ${APP_BUNDLE}"

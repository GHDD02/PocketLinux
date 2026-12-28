#!/usr/bin/env bash
# Installs PocketLinux.apk on a connected Android ARM64 device via ADB and runs Stage 1 probe.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APK="$ROOT/build-apk/PocketLinux.apk"
[[ -f "$APK" ]] || { echo "Run ./scripts/build_apk.sh first" >&2; exit 1; }

echo "[adb] checking device..."
adb wait-for-device
echo "[adb] model=$(adb shell getprop ro.product.model) android=$(adb shell getprop ro.build.version.release) abi=$(adb shell getprop ro.product.cpu.abi) pagesize=$(adb shell getconf PAGESIZE)"

echo "[adb] installing $APK"
adb install -r "$APK"

echo "[adb] locating libpocketlinux.so"
LIB_PATH=$(adb shell pm path com.pocketlinux.app | sed 's/^package://' | tr -d '\r' | xargs dirname)/lib/arm64/libpocketlinux.so
echo "[adb] running --probe on $LIB_PATH"
adb shell run-as com.pocketlinux.app "$LIB_PATH" --probe
echo "[adb] OK — launch MainActivity:"
adb shell am start -n com.pocketlinux.app/.MainActivity

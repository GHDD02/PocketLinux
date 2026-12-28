#!/usr/bin/env bash
# Installs PocketLinux.apk on a connected Android ARM64 device via ADB and runs Stage 1 probe.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APK="$ROOT/build-apk/PocketLinux.apk"
[[ -f "$APK" ]] || { echo "Run ./scripts/build_apk.sh first" >&2; exit 1; }

SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/android-sdk}}"
BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
BADGING="$("$BT/aapt2" dump badging "$APK")"
ID="$(sed -n "s/^package: name='\([^']*\)'.*/\1/p" <<<"$BADGING")"
[[ -n "$ID" && "$BADGING" == *application-debuggable* ]] || {
  echo "This probe needs a debug build for adb run-as." >&2
  exit 1
}

echo "[adb] checking device..."
adb wait-for-device
echo "[adb] model=$(adb shell getprop ro.product.model) android=$(adb shell getprop ro.build.version.release) abi=$(adb shell getprop ro.product.cpu.abi) pagesize=$(adb shell getconf PAGESIZE)"

echo "[adb] installing $APK"
adb install -r "$APK"

echo "[adb] locating libpocketlinux.so"
BASE="$(adb shell pm path "$ID" | tr -d '\r' | sed -n 's/^package:\(.*\)\/base.apk$/\1/p')"
[[ -n "$BASE" ]] || { echo "Missing base.apk for $ID" >&2; exit 1; }
LIB_PATH="$BASE/lib/arm64/libpocketlinux.so"
echo "[adb] running --probe on $LIB_PATH"
adb shell run-as "$ID" "$LIB_PATH" --probe
echo "[adb] OK — launch MainActivity:"
adb shell am start -n "$ID/com.pocketlinux.app.MainActivity"

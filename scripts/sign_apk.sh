#!/usr/bin/env bash
# Signs what build_apk.sh made with the key of the releases. It asks for the password, unless POCKETLINUX_KS_PASS has it.
#
#   POCKETLINUX_RELEASE=1 scripts/build_apk.sh
#   scripts/sign_apk.sh ~/pocketlinux-release.jks
#
# Android takes an update only with the key of the version before: whoever loses the key cannot update the app any more.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
if [[ -z "${JAVA_HOME:-}" && -d "/Applications/Android Studio.app/Contents/jbr/Contents/Home" ]]; then
  export JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"
fi
[[ $# = 1 && -f "$1" ]] || { echo "usage: scripts/sign_apk.sh KEYSTORE" >&2; exit 2; }
IN="$ROOT/build-apk/aligned.apk" OUT="$ROOT/build-apk/PocketLinux.apk"
[[ -f "$IN" ]] || { echo "Run scripts/build_apk.sh first" >&2; exit 1; }
BADGING="$("$BT/aapt2" dump badging "$IN")"
if grep -q application-debuggable <<<"$BADGING"; then
  echo "This is a debug build. Build it with POCKETLINUX_RELEASE=1." >&2
  exit 1
fi
"$BT/apksigner" sign --ks "$1" ${POCKETLINUX_KS_PASS:+--ks-pass env:POCKETLINUX_KS_PASS} --out "$OUT" "$IN"
"$BT/apksigner" verify --print-certs "$OUT" | grep -E "certificate (DN|SHA-256)"
echo "[apk] $OUT"

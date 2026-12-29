#!/usr/bin/env bash
# Package the small Wayland background client for existing v0.4.0 installs.
# No package manager, network, or changes to /etc or /root on the phone.
set -euo pipefail
src="$(cd "$(dirname "$0")/.." && pwd)/desktop"
out="${1:?output directory}"
case "$2" in
  arm64-v8a) pkg=swaybg_1.2.1-1+b1_arm64.deb; sha=80f8f9897dd85a509f54e33aad3e870fcfe24736e866dc691bdeb18f33367cce ;;
  x86_64) pkg=swaybg_1.2.1-1_amd64.deb; sha=ed00dfbed090d2cfbac56affe9e9fd7a8303586f3f1ff4f884f623c9dfa58efa ;;
  *) exit 2 ;;
esac
cache="${XDG_CACHE_HOME:-$(dirname "$src")/build/cache}/pocketlinux"
mkdir -p "$cache" "$out"
work="$(mktemp -d "$cache/build.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
if ! echo "$sha  $cache/$pkg" | sha256sum --check --status 2>/dev/null; then
    curl -fsSL --retry 3 "https://deb.debian.org/debian/pool/main/s/swaybg/$pkg" -o "$work/$pkg"
    echo "$sha  $work/$pkg" | sha256sum -c
    mv "$work/$pkg" "$cache/$pkg"
fi
dpkg-deb -x "$cache/$pkg" "$work/deb"
cp "$work/deb/usr/bin/swaybg" "$out/"
cp "$work/deb/usr/share/doc/swaybg/copyright" "$out/swaybg-copyright"
if [[ "${3:-}" == --background-only ]]; then exit 0; fi
mkdir -p "$out/labwc" "$out/waybar"
cp "$src/horizon.png" "$src/browser" "$src/launcher" "$out/"
cp "$src/labwc/autostart" "$src/labwc/rc.xml" "$out/labwc/"
cp "$src/waybar/"* "$out/waybar/"
sed -e 's/"Web"/"Браузер"/' -e 's/☰   Apps/☰   Меню/' -e 's/"Files"/"Файлы"/' -e 's/›_  Terminal/›_  Терминал/' \
    "$src/waybar/config.jsonc" > "$out/waybar/config-ru.jsonc"

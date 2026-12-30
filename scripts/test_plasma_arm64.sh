#!/usr/bin/env bash
# Use a clean installation of the native ARM64 image, never a user's desktop.
set -euo pipefail
cd "$(dirname "$0")/.."
base="$(realpath "$1")"
runtime="$(realpath "$2")"
work="$(mktemp -d)"
# KWin and its clients may finish writing preferences after the display host
# exits. Wait for the disposable session to finish before removing its files.
cleanup() {
    for attempt in 1 2 3 4; do
        sleep 1
        if rm -rf "$work"; then return; fi
    done
    return 1
}
trap cleanup EXIT
img=debian13-arm64-plasma.tar.zst
sha=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["sha256"])' "$base/manifest.json")
[[ "$sha" =~ ^[a-f0-9]{64}$ ]]
build="$PWD/build/host"
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target plxsetup pocketlinux_host
r="$work/rootfs"
mkdir -p "$r.importing" build/plasma-check
"$build/plxsetup" --extract "$base/$img" --sha256 "$sha" --dest "$r.importing" >"$work/extract.log"
tail -3 "$work/extract.log"
javac --release 17 -sourcepath app/src -d "$work" tests/app/InstallImage.java
java -ea -cp "$work" com.pocketlinux.app.InstallImage "$work" desktop/plasma/defaults plasma
cmp desktop/plasma/sources.list "$r/etc/apt/sources.list"
cmp desktop/plasma/pocketlinux-session "$r/usr/local/bin/pocketlinux-session"
"$runtime" --root "$r" -- /bin/bash -ec '
  . /etc/os-release
  [[ $ID == debian && $VERSION_ID == 13 && $(dpkg --print-architecture) == arm64 ]]
  test -z "$(dpkg --audit)"
  apt-get check
  dpkg-query -W kde-plasma-desktop plasma-desktop plasma-workspace kwin-wayland dolphin konsole libreoffice firefox-esr
  echo PLASMA_PACKAGES_PASS'
limit=400
if [[ "${PLX_SOAK:-false}" == true ]]; then limit=800; fi
PYTHONPATH="$PWD/tests/stage2" timeout "$limit" /usr/bin/python3 -B tests/xfce/arm64.py \
    "$build" "$r" "$runtime" "$PWD/build/plasma-check" plasma

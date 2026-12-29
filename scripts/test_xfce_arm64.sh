#!/usr/bin/env bash
# Verify a real, disposable install, including the Android-compiled runtime.
set -euo pipefail
cd "$(dirname "$0")/.."
base="$(realpath "$1")"
runtime="$(realpath "$2")"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
img=debian13-arm64-xfce.tar.zst
sha="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["sha256"])' "$base/manifest.json")"
[[ "$sha" =~ ^[a-f0-9]{64}$ ]]
build="$PWD/build/host"
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target plxsetup pocketlinux_host
r="$work/rootfs"
mkdir -p "$r.importing" build/xfce-check
"$build/plxsetup" --extract "$base/$img" --sha256 "$sha" --dest "$r.importing" >"$work/extract.log"
tail -3 "$work/extract.log"
javac --release 17 -sourcepath app/src -d "$work" tests/app/InstallImage.java
cp -R desktop/xfce/defaults "$work/assets"
./scripts/desktop_assets.sh "$work/assets" arm64-v8a --background-only
java -ea -cp "$work" com.pocketlinux.app.InstallImage "$work" "$work/assets"
cmp desktop/xfce/sources.list "$r/etc/apt/sources.list"
cmp desktop/xfce/pocketlinux-session "$r/usr/local/bin/pocketlinux-session"
"$runtime" --root "$r" -- /bin/bash -ec '
  . /etc/os-release
  [[ $ID == debian && $VERSION_ID == 13 && $(dpkg --print-architecture) == arm64 ]]
  test -z "$(dpkg --audit)"
  apt-get check
  dpkg-query -W task-xfce-desktop xfce4 xfce4-panel thunar libreoffice firefox-esr git build-essential
  python3 -c "print(2+2)"
  echo XFCE_ARM64_PACKAGES_PASS'
desktop_status=0
PYTHONPATH="$PWD/tests/stage2" timeout 120 /usr/bin/python3 -B tests/xfce/arm64.py \
    "$build" "$r" "$runtime" "$PWD/build/xfce-check" || desktop_status=$?
# The disposable image still has its stock sources and the host's session DNS.
timeout 150 "$runtime" --root "$r" -- /bin/bash -ec '
  export DEBIAN_FRONTEND=noninteractive
  apt-get -o Acquire::Languages=none --error-on=any update
  apt-get -o Dpkg::Use-Pty=0 -y --no-install-recommends install hello
  test "$(LC_ALL=C /usr/bin/hello)" = "Hello, world!"
  apt-get -o Dpkg::Use-Pty=0 -y purge hello
  test -z "$(dpkg --audit)"
  apt-get check
  echo XFCE_ARM64_APT_MIRRORS_PASS'
exit "$desktop_status"

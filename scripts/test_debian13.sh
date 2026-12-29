#!/usr/bin/env bash
# Use a trusted Debian 13 image for the host CPU. Never modify an installed rootfs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
usage() {
  echo "Usage: $0 ROOTFS_ARCHIVE SHA256 [--online] [--desktop]" >&2
  exit 2
}
[[ $# -ge 2 && "$2" =~ ^[0-9a-f]{64}$ ]] || usage
online=false
desktop=false
for option in "${@:3}"; do
  case "$option" in
    --online) online=true ;;
    --desktop) desktop=true ;;
    *) usage ;;
  esac
done
printf '%s  %s\n' "$2" "$1" | sha256sum --check
BUILD="$ROOT/build/host"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" --target pocketlinux plxsetup
WORK="$(mktemp -d "${TMPDIR:-/tmp}/plx-debian.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT
RFS="$WORK/rootfs"
mkdir "$RFS.importing"
"$BUILD/plxsetup" --extract "$1" --dest "$RFS.importing" --sha256 "$2" >"$WORK/extract.log"
case "$(uname -m)" in
  x86_64) arch=amd64 ;;
  aarch64) arch=arm64 ;;
  *) echo "Unsupported CPU" >&2; exit 2 ;;
esac
if [[ "$arch" == arm64 && -f "$RFS.importing/usr/local/bin/pocketlinux-session" ]]; then
  "$ROOT/scripts/check_elf_pages.py" "$RFS.importing"
  javac --release 17 -sourcepath "$ROOT/app/src" -d "$WORK" "$ROOT/tests/app/InstallImage.java"
  java -ea -cp "$WORK" com.pocketlinux.app.InstallImage "$WORK"
else
  mv "$RFS.importing" "$RFS"
fi
gcc -Wall -O2 "$ROOT/tests/debian/no_hardlinks.c" -o "$WORK/no-hardlinks"
"$WORK/no-hardlinks" "$BUILD/pocketlinux" --root "$RFS" -- /bin/bash -eu -s -- "$arch" <<'GUEST'
. /etc/os-release
test "$ID" = debian
test "$VERSION_ID" = 13
test "$(dpkg --print-architecture)" = "$1"
test "$HOME" = /root
test "$(id -u)" = 0
echo "$PRETTY_NAME ($1) — $(getconf GNU_LIBC_VERSION)"
dpkg-query -W bash libc6 apt
export DEBIAN_FRONTEND=noninteractive
dir="$(mktemp -d /tmp/plx-apt.XXXXXXXX)"
cd "$dir"
umask 0022
mkdir -p sources.d pkg/DEBIAN pkg/usr/share/plx-smoke pkg/usr/bin pkg/etc
echo "default" > pkg/etc/plx-smoke.conf
echo "/etc/plx-smoke.conf" > pkg/DEBIAN/conffiles
cat >pkg/DEBIAN/postinst <<'POSTINST'
#!/bin/sh
set -eu
test "$1" = configure
cat /usr/share/plx-smoke/version > /var/lib/plx-smoke-installed
POSTINST
cat >pkg/DEBIAN/postrm <<'POSTRM'
#!/bin/sh
set -eu
if [ "$1" = purge ]; then rm -f /var/lib/plx-smoke-installed; fi
POSTRM
chmod 0755 pkg/DEBIAN/postinst pkg/DEBIAN/postrm
ln -s /usr/share/plx-smoke/version pkg/usr/share/plx-smoke/current
cat >pkg/usr/bin/plx-smoke <<'COMMAND'
#!/bin/sh
cat /usr/share/plx-smoke/current
COMMAND
chmod 0755 pkg/usr/bin/plx-smoke
touch sources.list
if ln sources.list duplicate 2>/dev/null; then echo "unexpected hard link"; exit 1; fi
chmod 755 pkg/DEBIAN
apt_local() {
  apt-get -o APT::Sandbox::User=root -o Dpkg::Use-Pty=0 \
    -o Dir::Etc::sourcelist="$dir/sources.list" -o Dir::Etc::sourceparts="$dir/sources.d" -y "$@"
}
for version in 1.0 2.0; do
  cat >pkg/DEBIAN/control <<CONTROL
Package: plx-smoke
Version: $version
Architecture: all
Maintainer: Test <test@example.invalid>
Description: PocketLinux local package test
CONTROL
  echo "$version" >pkg/usr/share/plx-smoke/version
  dpkg-deb --build --root-owner-group pkg "$dir/test-$version.deb"
  apt_local install "$dir/test-$version.deb"
  test -s /var/lib/dpkg/status-old
  grep -qx 'Package: dpkg' /var/lib/dpkg/status-old
  test "$(dpkg-query -W -f='${Version}' plx-smoke)" = "$version"
  test "$(cat /usr/share/plx-smoke/version)" = "$version"
  test "$(cat /var/lib/plx-smoke-installed)" = "$version"
  test "$(stat -c '%u:%g:%a' /usr/bin/plx-smoke)" = "0:0:755"
  test "$(/usr/bin/plx-smoke)" = "$version"
  if [[ "$version" = 1.0 ]]; then
    test "$(cat /etc/plx-smoke.conf)" = default
    echo personal > /etc/plx-smoke.conf
  fi
  test "$(cat /etc/plx-smoke.conf)" = personal
done
apt_local remove plx-smoke
test ! -e /usr/bin/plx-smoke
test ! -L /usr/share/plx-smoke/current
test ! -e /usr/share/plx-smoke/version
test "$(cat /etc/plx-smoke.conf)" = personal
apt_local purge plx-smoke
test ! -e /etc/plx-smoke.conf
test ! -e /var/lib/plx-smoke-installed
test -z "$(dpkg --audit)"
apt_local check
echo DEBIAN13_APT_PASS
GUEST

# Only this opt-in test needs a mirror. Supply DNS to the disposable guest and
# a CA bundle if the minimal image lacks one. Do not copy the host environment.
if "$online"; then
  cp --remove-destination /etc/resolv.conf "$RFS/etc/resolv.conf"
  if [[ ! -s "$RFS/etc/ssl/certs/ca-certificates.crt" ]]; then
    mkdir -p "$RFS/etc/ssl/certs"
    cp --remove-destination /etc/ssl/certs/ca-certificates.crt "$RFS/etc/ssl/certs/ca-certificates.crt"
  fi
  guest="${PLX_ANDROID_RUNTIME:-$BUILD/pocketlinux}"
  env -i HOME=/root USER=root LOGNAME=root LANG=C.UTF-8 \
    PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt https_proxy="${PLX_TEST_HTTPS_PROXY:-}" \
    "$guest" --root "$RFS" --inherit-env -- /bin/bash -eu -s <<'MIRROR'
export DEBIAN_FRONTEND=noninteractive
dir="$(mktemp -d /tmp/plx-mirror.XXXXXXXX)"
mkdir "$dir/sources.d"
echo 'deb [signed-by=/usr/share/keyrings/debian-archive-keyring.gpg] https://deb.debian.org/debian trixie main' >"$dir/sources.list"
apt_mirror() {
  apt-get -o APT::Sandbox::User=root -o Dpkg::Use-Pty=0 \
    -o Dir::Etc::sourcelist="$dir/sources.list" -o Dir::Etc::sourceparts="$dir/sources.d" \
    -o Acquire::Languages=none -o Acquire::Retries=2 -o Acquire::https::Timeout=15 -y "$@"
}
test ! -e /usr/bin/hello
apt_mirror update --error-on=any
apt_mirror install --no-install-recommends hello git python3 build-essential netsurf-gtk
test "$(LC_ALL=C /usr/bin/hello)" = "Hello, world!"
dpkg-query -W hello
apt_mirror purge hello
test ! -e /usr/bin/hello
apt_mirror check
echo DEBIAN13_MIRROR_PASS
MIRROR
  # The first process tree has exited. Verify packages and files in two
  # fresh launches, using the exact Android runtime if supplied by CI.
  timeout 60 "$guest" --root "$RFS" -- /bin/bash -eu -s <<'TOOLS'
dpkg-query -W git python3 build-essential netsurf-gtk
dir=$(mktemp -d /root/project.XXXXXXXX)
cd "$dir"
git init -q
python3 -c 'from pathlib import Path; Path("main.c").write_text("#include <stdio.h>\nint main(void) { puts(\"Debian 13\"); }\n")'
make main
git add main.c
git -c user.name=Tester -c user.email=test@example.invalid commit -qm initial
echo "$dir" > /tmp/plx-project-path
TOOLS
  timeout 45 "$guest" --root "$RFS" -- /bin/bash -eu -s <<'PERSIST'
cd "$(cat /tmp/plx-project-path)"
test "$(./main)" = "Debian 13"
test "$(git log -1 --format=%s)" = initial
test -z "$(dpkg --audit)"
echo DEBIAN13_DEVELOPMENT_PERSISTENCE_PASS
PERSIST
fi

if "$desktop"; then
  test -x "$RFS/usr/local/bin/pocketlinux-session"
  cmake --build "$BUILD" --target pocketlinux_host
  if [[ -n "${PLX_ANDROID_RUNTIME:-}" ]]; then
    echo "[ndk] checking the Android binary on the extracted Debian rootfs"
    timeout -k 2 15 "$PLX_ANDROID_RUNTIME" --root "$RFS" -- /bin/sh -ec '
      echo NDK_SHELL_PASS
      /usr/bin/id -u
      exec dbus-run-session -- dbus-send --session --print-reply --dest=org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus.ListNames'
    echo NDK_DBUS_PASS
    "$ROOT/scripts/desktop_assets.sh" "$RFS/run/pocket/desktop" arm64-v8a
    python3 -B "$ROOT/tests/stage2/test_desktop.py" "$BUILD" "$RFS" "$PLX_ANDROID_RUNTIME"
  fi
  python3 -B "$ROOT/tests/stage2/test_desktop.py" "$BUILD" "$RFS"
fi

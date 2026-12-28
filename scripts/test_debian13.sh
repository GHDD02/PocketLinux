#!/usr/bin/env bash
# Use a trusted Debian 13 image for the host CPU. Never modify an installed rootfs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [[ $# != 2 || ! "$2" =~ ^[0-9a-f]{64}$ ]]; then
  echo "Usage: $0 ROOTFS_ARCHIVE SHA256" >&2
  exit 2
fi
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
"$BUILD/pocketlinux" --root "$RFS" -- /bin/bash -eu -s -- "$arch" <<'GUEST'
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
mkdir -p sources.d pkg/DEBIAN pkg/usr/share/plx-smoke
touch sources.list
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
  test "$(dpkg-query -W -f='${Version}' plx-smoke)" = "$version"
  test "$(cat /usr/share/plx-smoke/version)" = "$version"
done
apt_local purge plx-smoke
test ! -e /usr/share/plx-smoke/version
apt_local check
echo DEBIAN13_APT_PASS
GUEST

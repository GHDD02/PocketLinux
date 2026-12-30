#!/usr/bin/env bash
# Build the EGL-only vtest server as one Bionic executable, without X11, DRM or GBM.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
arch=${1:?expected aarch64 or x86_64}
[[ "$arch" = aarch64 || "$arch" = x86_64 ]]
dest=${2:?expected output directory}
mkdir -p "$dest" "$root/build/cache"
dest=$(cd "$dest" && pwd)
work=$(mktemp -d "$root/build/virgl.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
source_archive() {
  local name="$1" path="$2" hash="$3" cache
  cache="$root/build/cache/${path##*/}"
  if [[ ! -f "$cache" ]]; then
    curl -fsSL --retry 3 "https://deb.debian.org/debian/pool/main/$path" -o "$work/archive"
    echo "$hash  $work/archive" | sha256sum -c -
    mv "$work/archive" "$cache"
  fi
  echo "$hash  $cache" | sha256sum -c -
  mkdir "$name"
  tar xf "$cache" --strip-components=1 -C "$name"
}
source_archive e libe/libepoxy/libepoxy_1.5.10.orig.tar.gz a7ced37f4102b745ac86d6a70a9da399cc139ff168ba6b8002b4d8d43c900c15
source_archive v v/virglrenderer/virglrenderer_1.3.0.orig.tar.bz2 088040d130eaa0458a978fe7867fbfb1fcf1fdff52bf3b27a00658828bc4189f
patch -s -d v -p1 < "$root/driver/virgl/android.patch"
if [[ "$arch" == x86_64 && "${PLX_GEARS_TEST:-false}" == true ]]; then
  patch -s -d v -p1 < "$root/tests/gpu/readback.patch"
fi
base="$PWD/$arch"
mkdir -p "$base"
bin="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin"
cat > "$base/cross.ini" <<END
[binaries]
c = '$bin/$arch-linux-android29-clang'
cpp = '$bin/$arch-linux-android29-clang++'
ar = '$bin/llvm-ar'
strip = '$bin/llvm-strip'
pkg-config = 'pkg-config'
[host_machine]
system = 'android'
cpu_family = '$arch'
cpu = '$arch'
endian = 'little'
[properties]
needs_exe_wrapper = true
pkg_config_libdir = '$base/lib/pkgconfig'
[built-in options]
c_args = ['-Wno-error=gnu-offsetof-extensions', '-ffunction-sections', '-fdata-sections']
c_link_args = ['-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-ldl']
END
opts=(--cross-file "$base/cross.ini" --prefix "$base" --libdir lib --buildtype release --default-library static -Dtests=false --wrap-mode=nodownload)
meson setup "$base/epoxy" e "${opts[@]}" -Dx11=false -Degl=yes
ninja -C "$base/epoxy" -j4 install
meson setup "$base/virgl" v "${opts[@]}" -Dplatforms=egl -Dvenus=false
ninja -C "$base/virgl" -j4 vtest/virgl_test_server
"$bin/llvm-strip" -o "$dest/libplxvirgl.so" "$base/virgl/vtest/virgl_test_server"
cp v/COPYING "$dest/virglrenderer.txt"
cp e/COPYING "$dest/libepoxy.txt"

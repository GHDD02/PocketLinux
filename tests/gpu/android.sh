# Sourced only by the disposable Android emulator workflow.
id=com.pocketlinux.app.plasma
docker run --name plx-test-image -e DEBIAN_FRONTEND=noninteractive debian:trixie-slim \
  sh -ec 'apt-get update -qq && apt-get install -y --no-install-recommends \
    python3 libegl1 libegl-mesa0 libgles2 libgl1-mesa-dri && apt-get clean' >"$work/packages.log"
docker cp desktop/plasma/defaults/draw.py plx-test-image:/tmp/draw.py
docker cp tests/gpu/debug_draw.py plx-test-image:/tmp/debug_draw.py
docker export plx-test-image | zstd -1 -T2 -o "$work/root.tar.zst"
export PLX_TEST_SIZE="$(stat -c %s "$work/root.tar.zst")"
export PLX_TEST_SHA256="$(sha256sum "$work/root.tar.zst" | cut -d' ' -f1)"
scripts/build_apk.sh --emulator
timeout 120 adb wait-for-device
timeout 150 bash -c 'until [[ "$(adb shell getprop sys.boot_completed | tr -d "\r")" == 1 ]]; do sleep 2; done'
adb install -g build/emulator-apk/PocketLinux.apk
base="$(adb shell pm path "$id" | tr -d '\r' | sed -n 's/^package:\(.*\)\/base.apk$/\1/p')"
[[ -n "$base" ]]
lib="$base/lib/x86_64"
timeout 65 adb shell am instrument -w "$id/com.pocketlinux.app.CodecTest" | tee "$work/codec.log"
for driver in pntgl pntvk; do
  timeout 30 adb shell run-as "$id" "$lib/lib$driver.so" --probe
  timeout 30 adb shell run-as "$id" "$lib/lib$driver.so" --triangle
  echo "ANDROID_TRIANGLE_PASS $driver"
done
adb shell run-as "$id" mkdir -p files
adb shell -T "run-as $id $lib/libplxsetup.so --extract - --sha256 $PLX_TEST_SHA256 --dest files/rootfs" < "$work/root.tar.zst" >"$work/extract.log"
adb logcat -c
timeout 70 adb shell -T "run-as $id sh -s $lib" <<'DEVICE' || { adb logcat -d -t 800 | grep -Ei 'GL_INVALID|shader|EGL_|virgl|GL error' | tail -50; exit 1; }
set -eu
lib=$1
root=$PWD/files/rootfs
umask 077
export VIRGL_LOG_LEVEL=debug VREND_DEBUG=glsl,gles,khr
"$lib/libplxvirgl.so" --no-fork --multi-clients --use-egl-surfaceless --use-gles --socket-path "$root/tmp/plx.sock" &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
sleep 1
for d in llvmpipe virpipe virpipe; do
  echo "TEST_DRIVER $d"
  "$lib/libpocketlinux.so" --root "$root" -- /usr/bin/env LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless \
    GALLIUM_DRIVER="$d" VTEST_SOCKET_NAME=/tmp/plx.sock /usr/bin/python3 -S /tmp/debug_draw.py
done
echo ANDROID_DEBIAN_VIRGL_PASS
DEVICE
grep -q ANDROID_CODEC_PASS "$work/codec.log"

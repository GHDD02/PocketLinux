#!/usr/bin/env bash
# Run only on an isolated GitHub Actions machine with a fresh x86_64 AVD.
set -euo pipefail
[[ "${GITHUB_ACTIONS:-}" == true && "${RUNNER_OS:-}" == Linux ]]
cd "$(dirname "$0")/.."
SDK="$ANDROID_HOME"
export PATH="$SDK/platform-tools:$SDK/emulator:$SDK/cmdline-tools/latest/bin:$PATH"
export ANDROID_SERIAL=emulator-5564
export ANDROID_AVD_HOME="$RUNNER_TEMP/avd"
profile=labwc
if [[ "${PLX_TEST_XFCE:-false}" == true ]]; then profile=xfce; fi
if [[ "${PLX_TEST_PLASMA:-false}" == true ]]; then profile=plasma; fi
work="$RUNNER_TEMP/plx-emulator"
mkdir -p "$ANDROID_AVD_HOME" "$work"
id=com.pocketlinux.app.test
image="system-images;android-36;google_apis;x86_64"
export ANDROID_NDK_HOME="$SDK/ndk/29.0.14206865"
sdkmanager "ndk;29.0.14206865" "platforms;android-36" "build-tools;35.0.0" "platform-tools" "emulator" "$image" > "$work/sdk.log"
echo no | avdmanager create avd -n plx -k "$image" -d pixel_6
if [[ "$profile" == plasma ]]; then
  # The AVD represents a phone without an attached physical keyboard.
  sed -i 's/^hw.keyboard *=.*/hw.keyboard=no/' "$ANDROID_AVD_HOME/plx.avd/config.ini"
fi
adb start-server
graphics=swiftshader_indirect
if [[ "${PLX_ANGLE_TEST:-false}" == true ]]; then
  graphics=swangle
fi
echo "AVD GPU backend: $graphics"
emulator -avd plx -port 5564 -no-window -no-audio -no-snapshot -no-boot-anim \
  -gpu "$graphics" -memory 4096 -cores 2 -partition-size 11000 >"$work/avd.log" 2>&1 &
emu=$!
cleanup() {
  result=$?
  if [[ "$result" != 0 ]]; then
    tail -25 "$work/avd.log"
    adb exec-out screencap -p > "$work/failure.png" || true
    if [[ -f "$work/http.log" ]]; then cat "$work/http.log"; fi
    if [[ "$profile" != labwc ]]; then
      {
        timeout 10 adb shell run-as "$id" cat files/rootfs/tmp/probe.log | tail -45 || true
        timeout 10 adb shell run-as "$id" cat files/rootfs/tmp/browser.log | tail -25 || true
        timeout 10 adb shell run-as "$id" cat files/rootfs/tmp/office.log | tail -20 || true
        timeout 10 adb logcat -d | grep -Ei 'firefox|segfault|kwin|plasmashell|soffice|libreoffice|oosplash|signal 11' | tail -30 || true
      } | tee "$work/xfce-debug.txt"
    fi
    timeout 10 adb shell run-as "$id" tail -c 9000 files/pocketlinux.log || true
    timeout 10 adb shell run-as "$id" cat files/rootfs/tmp/waybar.log || true
    for app in menu files wallpaper; do
      timeout 10 adb shell run-as "$id" cat "files/rootfs/tmp/pocket-$app.log" | tail -10 || true
    done
    timeout 10 adb logcat -d -b crash | tail -35 || true
    timeout 10 adb logcat -d -t 2000 | grep -Ei 'PocketLinux|avc: denied|fatal signal|AndroidRuntime|seccomp' | tail -50 || true
  fi
  kill "$emu" 2>/dev/null || true
  docker rm -f plx-test-image >/dev/null 2>&1 || true
}
trap cleanup EXIT
mkdir -p "$HOME/.android"
export POCKETLINUX_KEYSTORE="$work/test.keystore"
keytool -genkeypair -keystore "$POCKETLINUX_KEYSTORE" -alias emitter -keyalg RSA \
  -storepass android -keypass android -validity 10 -dname "CN=Emulator Test"

if [[ "${PLX_GPU_TEST:-false}" == true ]]; then
  source tests/gpu/android.sh
  exit 0
fi

if [[ "${PLX_DISPLAY_ONLY:-false}" == true ]]; then
  [[ "$profile" == plasma ]]
  id=com.pocketlinux.app.plasma
  PLX_TEST_SIZE=1 PLX_TEST_SHA256="$(printf x | sha256sum | cut -d' ' -f1)" scripts/build_apk.sh --emulator
  timeout 120 adb wait-for-device
  timeout 150 bash -c 'until [[ "$(adb shell getprop sys.boot_completed | tr -d "\r")" == 1 ]]; do sleep 2; done'
  adb shell input keyevent 82
  adb shell wm size 1080x2340
  adb shell wm density 448
  adb shell settings put secure immersive_mode_confirmations confirmed
  adb install -g build/emulator-apk/PocketLinux.apk
  timeout 90 adb shell am instrument -w -e otherSizes true "$id/com.pocketlinux.app.FrameTest" | tee "$work/frame.log"
  grep -q GLES_PIXELS_PASS "$work/frame.log"
  /usr/bin/python3 -Bu tests/plasma/display.py "$work"
  exit 0
fi

if [[ "$profile" != labwc ]]; then
  id="com.pocketlinux.app.$profile"
  docker run --name plx-test-image -e DEBIAN_FRONTEND=noninteractive -e PROFILE="$profile" -e PLX_GEARS_TEST -e PLX_LAPTOP_TEST \
    -v "$PWD/desktop/$profile:/profile:ro" -v "$PWD/tests:/test:ro" debian:trixie-slim \
    sh -ec 'apt-get update -qq
      xargs apt-get install -y --no-install-recommends < /profile/packages
      if [ "${PLX_GEARS_TEST:-false}" = true ]; then apt-get install -y --no-install-recommends mesa-utils-bin; fi
      echo "ru_RU.UTF-8 UTF-8" > /etc/locale.gen
      locale-gen
      echo KEYMAP=us > /etc/vconsole.conf
      install -Dm755 /profile/pocketlinux-session /usr/local/bin/pocketlinux-session
      if [ "$PROFILE" = xfce ]; then
        install -Dm644 /test/xfce/probe.desktop /root/.config/autostart/probe.desktop
        cp /test/xfce/browser.html /tmp/
      fi
      cp /test/$PROFILE/probe /tmp/
      if [ "$PLX_LAPTOP_TEST" = true ]; then touch /tmp/test-laptop; fi
      if [ "$PROFILE" = plasma ]; then cp /test/plasma/scroll.py /tmp/; fi
      rm -f /etc/machine-id
      apt-get clean' > "$work/packages.log"
else
  # Use Debian's matching userspace and the desktop files from the same
  # PocketLinux image as the native ARM64 test. No host paths in the guest.
  docker run --name plx-test-image -e DEBIAN_FRONTEND=noninteractive debian:trixie-slim \
    sh -ec 'apt-get update -qq && apt-get install -y --no-install-recommends \
      labwc waybar foot dbus-x11 dbus-daemon dbus-bin fonts-dejavu-core xkb-data xwayland \
      adwaita-icon-theme wlr-randr curl ca-certificates fuzzel pcmanfm && apt-get clean && rm -f /etc/apt/sources.list.d/debian.sources' > "$work/packages.log"
  curl -fsSL --retry 3 https://github.com/GHDD02/PocketLinux/releases/download/v0.4.0/debian13-arm64-labwc.tar.zst \
    -o "$work/arm64.tar.zst"
  echo "2960dc06fdbc88f596c8c41a740d4af936c10f7764b6d07e1d86ae220eb1fea1  $work/arm64.tar.zst" | sha256sum -c
  mkdir -p "$work/config"
  tar --zstd -xf "$work/arm64.tar.zst" -C "$work/config" --wildcards \
    '*usr/local/bin/pocketlinux-session' '*etc/xdg/labwc/*' '*etc/xdg/waybar/*' \
    '*etc/apt/sources.list' '*etc/apt/apt.conf.d/99pocketlinux'
  docker cp "$work/config/." plx-test-image:/
fi
docker export plx-test-image | zstd -1 -T2 -o "$work/root.tar.zst"

archive_sha="$(sha256sum "$work/root.tar.zst" | cut -d' ' -f1)"
export PLX_TEST_SIZE="$(stat -c %s "$work/root.tar.zst")" PLX_TEST_SHA256="$archive_sha"
scripts/build_apk.sh --emulator
apk=build/emulator-apk/PocketLinux.apk
if [[ "$profile" == plasma && -d build/plasma-rc1 ]]; then
    build/plasma-rc1/scripts/build_apk.sh --emulator
    apk=build/plasma-rc1/build/emulator-apk/PocketLinux.apk
elif [[ "$profile" == plasma && -d build/plasma-rc3 ]]; then
    build/plasma-rc3/scripts/build_apk.sh --emulator
    apk=build/plasma-rc3/build/emulator-apk/PocketLinux.apk
fi
timeout 120 adb wait-for-device
timeout 150 bash -c 'until [[ "$(adb shell getprop sys.boot_completed | tr -d "\r")" == 1 ]]; do sleep 2; done'
adb shell getprop ro.build.version.release
adb shell getenforce
adb shell input keyevent 82
adb shell wm size 1080x2340
adb shell wm density 448
# A fresh AVD may dim the entire surface behind the immersive-mode tutorial.
adb shell settings put secure immersive_mode_confirmations confirmed
adb install -g "$apk"
test_frame_copy() {
    timeout 45 adb shell am instrument -w "$id/com.pocketlinux.app.FrameTest" | tee "$work/frame.log"
    grep -q FRAME_COPY_PASS "$work/frame.log"
}
if [[ "$profile" == plasma && ! -d build/plasma-rc1 ]]; then test_frame_copy; fi
adb shell cmd locale set-app-locales "$id" --user 0 --locales ru-RU
base="$(adb shell pm path "$id" | tr -d '\r' | sed -n 's/^package:\(.*\)\/base.apk$/\1/p')"
[[ -n "$base" ]]
lib="$base/lib/x86_64"
if [[ "$profile" != labwc ]]; then
  source tests/xfce/one-tap.sh
else
  adb shell run-as "$id" mkdir -p files
  adb shell -T "run-as $id $lib/libplxsetup.so --extract - --sha256 $archive_sha --dest files/rootfs" < "$work/root.tar.zst" >"$work/extract.log"
  tail -3 "$work/extract.log"
fi
# Isolate loader failures from any Android lifecycle or graphics issues.
timeout 12 adb shell "run-as $id $lib/libpocketlinux.so -v --root files/rootfs -- /bin/sh -c 'exec /bin/true'" \
  >"$work/loader.log" 2>&1 || { tail -45 "$work/loader.log"; exit 1; }
grep 'platform denied' "$work/loader.log" | sort | uniq -c || true
echo ANDROID_SHELL_PASS
if [[ "$profile" == labwc ]]; then
  adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity" --es gpu off
fi
for i in {1..35}; do
  if adb shell run-as "$id" grep -q -e the.desktop.is.seen -e ended.with files/pocketlinux.log; then break; fi
  sleep 1
done
adb shell run-as "$id" tail -c 8000 files/pocketlinux.log
# Wait for the first-run dialogs. Dismiss only the known system tutorial
# and the Vulkan notice for this CPU-only build. Keep the pixel checks strict.
sleep 4
for i in 1 2; do
  timeout 12 adb shell uiautomator dump /sdcard/window.xml >/dev/null || break
  adb exec-out cat /sdcard/window.xml > "$work/window.xml"
  position="$(python3 - "$work/window.xml" <<'PY'
import re, sys, xml.etree.ElementTree as ET
nodes = list(ET.parse(sys.argv[1]).iter('node'))
texts = {n.get('text', '').lower() for n in nodes}
for title, label in [('viewing full screen', 'got it'), ('vulkan is unavailable', 'continue'), ('vulkan недоступен', 'продолжить')]:
    if title not in texts:
        continue
    for node in nodes:
        if node.get('text', '').lower() == label:
            x, y, right, bottom = map(int, re.findall(r'\d+', node.get('bounds')))
            print((x + right) // 2, (y + bottom) // 2)
            sys.exit(0)
PY
  )"
  [[ -n "$position" ]] || break
  read -r x y <<<"$position"
  adb shell input tap "$x" "$y"
  sleep 1
done
if [[ "$profile" != labwc ]]; then
  if [[ "$profile" == plasma && -d build/plasma-rc1 ]]; then
    source tests/plasma/upgrade.sh
  fi
  if [[ "$profile" == plasma && -d build/plasma-rc3 ]]; then
    python3 -Bu tests/plasma/profile.py "$id" "$work" rc3 | tee "$work/rc3-profile.log"
    adb shell am force-stop "$id"
    adb shell run-as "$id" rm -f files/rootfs/tmp/plasma-ready files/pocketlinux.log
    adb install -r -g build/emulator-apk/PocketLinux.apk
    test_frame_copy
    grep -q GLES_PIXELS_PASS "$work/frame.log"
    adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity" --es gpu off
    python3 -Bu tests/plasma/profile.py "$id" "$work" rc4 | tee "$work/rc4-profile.log"
    adb logcat -d -t 8000 | grep -E 'GLES_PRESENT|GLES_SOFTWARE|GLES presentation failed' | tail -15 > "$work/gles.log"
    cat "$work/gles.log"
    grep -q 'GLES_SOFTWARE .*using bitmap' "$work/gles.log"
    ! grep -q 'presentation failed' "$work/gles.log" || exit 1
    echo PLASMA_RC3_OFFLINE_UPGRADE_PASS
  elif [[ "${PLX_PROFILE:-false}" == true && "$profile" == plasma ]]; then
    python3 -Bu tests/plasma/profile.py "$id" "$work" current
  fi
  source tests/xfce/emulator.sh
  exit 0
fi
adb exec-out screencap -p > "$work/frame.png"
adb shell run-as "$id" cat files/pocketlinux.log | grep 'the desktop is seen'
/usr/bin/python3 - "$work/frame.png" <<'PY'
from PIL import Image
import sys
frame = Image.open(sys.argv[1]).convert("RGB")
colors = frame.getcolors(frame.width * frame.height)
def count(rgb):
    return sum(n for n, c in colors if max(abs(x-y) for x, y in zip(rgb, c)) <= 4)
panel, menu = count((16,30,50)), count((99,227,211))
assert frame.size == (2340, 1080)
assert count((0,0,0)) < frame.width * frame.height // 3, "missing wallpaper"
print("Android screen", frame.size, "Waybar", panel, "menu", menu)
assert panel > 1000 and menu > 100, "Waybar missing from Android surface"
PY
adb shell dumpsys activity services "$id" | grep 'isForeground=true'
echo "ANDROID_DESKTOP_PASS"

# Use actual Android taps with the Russian desktop profile at 200%.
adb shell input tap 100 1034
sleep 2
adb exec-out screencap -p > "$work/menu.png"
# Dismiss via the wallpaper, then switch directly from a reopened menu.
adb shell input tap 1870 650
sleep 1
adb exec-out screencap -p > "$work/desktop.png"
/usr/bin/python3 - "$work/desktop.png" <<'PYTHON'
from PIL import Image
import sys
desk = Image.open(sys.argv[1]).convert("RGB")
# Neither the search window nor Labwc's alternate context menu should be left open.
area = desk.crop((0, 0, desk.width, 975))
assert sum(n for n, rgb in area.getcolors(area.width * area.height)
           if min(rgb) > 243 or rgb == (16, 30, 50)) < 8000, "menu stayed on screen"
PYTHON
adb shell input tap 100 1034
sleep 1
adb shell input tap 290 1034
sleep 4
adb exec-out screencap -p > "$work/files.png"
adb shell input tap 500 1034
sleep 3
adb exec-out screencap -p > "$work/terminal.png"
# Exercise Android keyboard events, Bash, and foreground PTY job control.
adb shell "input text 'set%s-o%s>%s/tmp/pl-options'"
adb shell input keyevent KEYCODE_ENTER
sleep 1
# The existing public image has no browser. Exercise the consent path and
# the unmodified Debian package sources instead of installing through Docker.
adb shell input tap 690 1034
sleep 3
adb exec-out screencap -p > "$work/install.png"
adb shell input keyevent KEYCODE_Y KEYCODE_ENTER
for i in {1..100}; do
  if adb shell "run-as $id sh -c 'test -s files/rootfs/usr/bin/netsurf-gtk'"; then break; fi
  sleep 1
done
sleep 12
adb exec-out screencap -p > "$work/browser.png"
adb shell "run-as $id sh -c 'test -s files/rootfs/usr/bin/netsurf-gtk'"
# An unpacked binary can exist after a failed dpkg transaction.
check_install() {
  adb exec-out run-as "$id" cat files/rootfs/var/lib/dpkg/status | awk '
    /^Package: / {browser = ($2 == "netsurf-gtk")}
    browser && /^Status: install ok installed$/ {ok = 1}
    END {exit !ok}'
}
check_install
adb shell "run-as $id sh -c 'test -s files/rootfs/var/lib/dpkg/status-old'"
echo ANDROID_APT_BROWSER_PASS
# Pixel deltas alone also pass when a tooltip disappears or when the
# launcher obscures an error page. Verify the app and actual page content.
for scene in menu files terminal install browser; do
  OMP_THREAD_LIMIT=1 tesseract "$work/$scene.png" "$work/$scene" -l eng --psm 11 2>/dev/null
  head -c 800 "$work/$scene.txt"
  echo
done
grep -Eiq 'PCMan|Foot Client|Foot Server' "$work/menu.txt"
grep -Eiq 'Places|Bookmarks|Free space' "$work/files.txt"
if grep -Eiq 'Foot Client|Foot Server' "$work/files.txt"; then exit 1; fi
grep -qi 'foot' "$work/terminal.txt"
adb shell run-as "$id" cat files/rootfs/tmp/pl-options | grep -E '^monitor[[:space:]]+on'
grep -qi 'NetSurf' "$work/install.txt"
grep -qi 'NetSurf' "$work/browser.txt"
grep -Eiq 'Universal Operating System|Debian is a complete' "$work/browser.txt"
echo ANDROID_NETSURF_HTTPS_PASS
echo "ANDROID_DESKTOP_BUTTONS_PASS"

# Isolate the repeated start/stop sequence from the screenshot run.
adb shell am force-stop "$id"
timeout 130 adb shell am instrument -w "$id/com.pocketlinux.app.RestartTest" | tee "$work/restart.log"
grep -q 'download=ANDROID_DEBIAN_HTTPS_PASS' "$work/restart.log"
grep -q 'result=ANDROID_RESTART_PASS' "$work/restart.log"
check_install
echo ANDROID_BROWSER_PERSISTENCE_PASS

# Sourced by test_emulator.sh after the initial Android dialogs are dismissed.
guest() { adb shell run-as "$id" "$@"; }
for i in {1..65}; do
    if guest ls "files/rootfs/tmp/$profile-ready" >/dev/null 2>&1; then break; fi
    sleep 1
done
sleep 5
adb exec-out screencap -p > "$work/desktop.png"
guest cat files/rootfs/tmp/probe.log
guest ls "files/rootfs/tmp/$profile-ready"
adb shell dumpsys activity services "$id" | grep 'isForeground=true'
guest grep the.desktop.is.seen files/pocketlinux.log
guest ls "files/rootfs/run/pocket/$profile/session-ready"
echo "${profile^^}"_AUTOSTART_PASS
if [[ "$profile" == plasma ]]; then
    guest grep "first.Wayland.frame.2340x1080" files/pocketlinux.log
    guest grep "input.method.bound" files/pocketlinux.log
    # Avoid the first-run help bubble, which opens the side menu on tap.
    adb shell input tap 1880 650
    adb shell am get-config | head -1
    sleep 1
    if adb shell dumpsys input_method | grep -E 'mInputShown=true|mIsInputViewShown=true'; then
        echo 'Unexpected keyboard on the desktop'
        exit 1
    fi
    echo PLASMA_NO_KEYBOARD_ON_DESKTOP_PASS
    if [[ "${PLX_LAPTOP_TEST:-false}" == true ]]; then
        timeout 130 xvfb-run -a -s '-screen 0 1280x720x24' bash tests/plasma/laptop.sh "$id" "$work"
        exit 0
    fi
    if [[ "${PLX_VIDEO_TEST:-false}" == true ]]; then source tests/gpu/playback.sh; fi
    if [[ "${PLX_GRAPHICS_LAB:-false}" == true ]]; then source tests/gpu/fallback.sh; fi
    if [[ "${PLX_GEARS_TEST:-false}" == true ]]; then source tests/gpu/gears.sh; exit 0; fi
    if [[ "${PLX_SETTINGS_TEST:-false}" == true ]]; then python3 tests/gpu/settings.py "$work"; exit 0; fi
fi
for app in files term web firefox office; do
    if [[ "$app" == web && "$profile" == plasma ]]; then continue; fi
    guest touch "files/rootfs/tmp/show-$app"
    if [[ "$app" == firefox && "$profile" == plasma ]]; then
        timeout 380 /usr/bin/python3 -Bu tests/plasma/android_browser.py "$work" "$id" 2>&1 | tee "$work/browser.log" || browser_failed=1
        continue
    fi
    if [[ "$app" == firefox ]]; then
        for i in {1..20}; do
            sleep 2
            adb exec-out screencap -p > "$work/firefox.png"
            if /usr/bin/python3 tests/xfce/check_browser.py "$work/firefox.png"; then break; fi
        done
        /usr/bin/python3 tests/xfce/check_browser.py "$work/firefox.png"
        echo "${profile^^}"_ANDROID_FIREFOX_JS_HTTPS_PASS
        continue
    fi
    if [[ "$app" == web || "$app" == office ]]; then sleep 22; else sleep 6; fi
    adb exec-out screencap -p > "$work/$app.png"
done
if [[ "$profile" == plasma ]]; then
    guest cat files/pocketlinux.log > "$work/plasma.log"
    if grep -Ei '_XSERVTransSocketUNIXAccept|couldn.t create worker|ConnectionServer::listenForRemote failed|Can not create a socket for launching a KIO worker' "$work/plasma.log"; then exit 1; fi
    echo PLASMA_KIO_PASS
fi
guest cat files/rootfs/tmp/probe.log | tail -40
guest cat files/rootfs/tmp/office.log | tail -20 || true
guest ls files/rootfs/tmp/term-ready
if [[ "$profile" == xfce ]]; then guest ls files/rootfs/tmp/https-ready; fi
/usr/bin/python3 - "$work" "$profile" <<'PY'
from PIL import Image, ImageChops
from pathlib import Path
import sys
def load(name):
    frame = Image.open(Path(sys.argv[1]) / (name + '.png')).convert('RGB')
    assert frame.size == (2340, 1080)
    return frame
prev = load('desktop')
assert prev.convert("L").histogram()[0] < prev.width * prev.height // 3
for app in ['files', 'term', 'web', 'firefox', 'office']:
    if app == "web" and sys.argv[2] == "plasma": continue
    frame = load(app)
    assert sum(ImageChops.difference(prev, frame).convert('L').histogram()[15:]) > 120000, app
    prev = frame
PY
echo "${profile^^}"_ANDROID_DESKTOP_PASS


# Cold starts with the HTTP server stopped. Make sure a previous ready flag
# cannot conceal a failed startup, and that personal files survive.
guest touch files/rootfs/root/kept
adb shell input keyevent KEYCODE_HOME
sleep 2
adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity"
sleep 2
guest ls files/rootfs/root/kept
echo ANDROID_BACKGROUND_RETURN_PASS
for attempt in {2..20}; do
    adb shell am force-stop "$id"
    for marker in show-files show-term show-web show-firefox show-office "$profile-ready"; do
        guest mv "files/rootfs/tmp/$marker" "files/$marker.prev" 2>/dev/null || true
    done
    guest mv files/pocketlinux.log files/pocketlinux.prev
    adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity" --es gpu off >/dev/null
    for i in {1..85}; do
        if guest grep -q the.desktop.is.seen files/pocketlinux.log 2>/dev/null; then break; fi
        sleep 1
    done
    guest grep the.desktop.is.seen files/pocketlinux.log
    guest ls files/rootfs/root/kept "files/rootfs/run/pocket/$profile/session-ready"
    if [[ "$profile" == plasma ]]; then
        guest grep -q applications:firefox-esr.desktop files/rootfs/root/.config/plasma-org.kde.plasma.desktop-appletsrc
    fi
    echo "${profile^^}"_COLD_START_PASS "$attempt"
done
sleep 5
adb exec-out screencap -p > "$work/restarted.png"
if [[ "${browser_failed:-0}" == 1 ]]; then echo "Firefox checks failed"; exit 1; fi

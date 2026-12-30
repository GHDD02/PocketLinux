# Sourced on a clean emulator. Never unpack files via adb on this path.
python3 tests/xfce/serve.py "$work/root.tar.zst" >"$work/http.log" 2>&1 &
image_server=$!
adb reverse tcp:17891 tcp:17891
if [[ "${PLX_SETTINGS_TEST:-false}" == true ]]; then
    adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity"
else
    adb shell am start -W -n "$id/com.pocketlinux.app.MainActivity" --es gpu off
fi
sleep 5
# A cold AVD can display the system's own ANR dialog during boot.
# Only wait for Android System UI. Never dismiss an app crash or app ANR.
for try in 1 2 3; do
    adb shell uiautomator dump /sdcard/window.xml
    adb exec-out cat /sdcard/window.xml > "$work/setup.xml"
    wait_button=$(python3 - "$work/setup.xml" <<'PYTHON'
import re, sys, xml.etree.ElementTree as ET
nodes = list(ET.parse(sys.argv[1]).iter("node"))
if any(n.get("text") == "System UI isn't responding" for n in nodes):
    for n in nodes:
        if n.get("resource-id") == "android:id/aerr_wait" and n.get("text") == "Wait":
            x,y,r,b = map(int,re.findall(r'\d+',n.get("bounds")))
            print((x+r)//2, (y+b)//2)
PYTHON
    )
    [[ -n "$wait_button" ]] || break
    echo "Waiting for Android System UI after emulator boot"
    read -r wx wy <<< "$wait_button"
    adb shell input tap "$wx" "$wy"
    sleep 5
done
adb exec-out screencap -p > "$work/setup.png"
position="$(python3 - "$work/setup.xml" "$work/root.tar.zst" <<'PY'
import os, re, sys, xml.etree.ElementTree as ET
screen = open(sys.argv[1], encoding='utf-8').read()
assert 'x86_64' in screen
assert f'{os.path.getsize(sys.argv[2]) // 1_000_000} МБ' in screen
for n in ET.parse(sys.argv[1]).iter('node'):
    if n.get('text','').lower() == 'установить debian 13' and n.get('enabled') == 'true':
        x,y,r,b = map(int,re.findall(r'\d+',n.get('bounds')))
        print((x+r)//2, (y+b)//2)
        break
else:
    raise SystemExit('Install button missing')
PY
)"
read -r x y <<<"$position"
adb shell input tap "$x" "$y"
sleep 3
adb exec-out screencap -p > "$work/download.png"
for i in {1..330}; do
    if adb shell run-as "$id" ls files/rootfs/usr/local/bin/pocketlinux-session >/dev/null 2>&1; then break; fi
    if [[ $i == 20 || $i == 60 ]]; then
        cat "$work/http.log"
        adb shell run-as "$id" ls -l files
        adb exec-out screencap -p > "$work/install-$i.png"
    fi
    sleep 1
done
cat "$work/http.log"
grep -q '^CUT ' "$work/http.log"
grep -q '^RESUME [1-9]' "$work/http.log"
grep -q '^DELIVERED ' "$work/http.log"
adb shell run-as "$id" ls files/rootfs/usr/local/bin/pocketlinux-session
if adb shell run-as "$id" ls "files/$profile.tar.zst.part" 2>/dev/null; then exit 1; fi
kill "$image_server"
adb reverse --remove tcp:17891
echo ONE_TAP_RESUME_INSTALL_PASS

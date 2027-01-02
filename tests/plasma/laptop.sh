#!/usr/bin/env bash
# One emulator running real Plasma and one X11 desktop hosting the release viewer.
set -euo pipefail
id=$1
work=$2
export SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software
guest() { adb shell run-as "$id" "$@"; }
capture() { import -window root "$work/laptop-$1.png"; }
openbox >/dev/null 2>&1 &
wm=$!
viewer=
cleanup() {
    if [[ -n "$viewer" ]]; then kill "$viewer" 2>/dev/null || true; fi
    capture last || true
    adb exec-out screencap -p > "$work/laptop-phone.png" || true
    cat "$work/laptop.log" || true
    kill "$wm" || true
}
trap cleanup EXIT
PYTHONPATH=tests/gpu python3 -B - <<'PY'
from controls import click
click('Показать или скрыть меню')
click('Ноутбук Linux')
click('ADB')
PY
sleep 1
clients/linux/target/release/pocketlinux-desktop --adb > "$work/laptop.log" 2>&1 &
viewer=$!
for i in {1..35}; do
    kill -0 "$viewer"
    if grep -q '^Debian 1280x720' "$work/laptop.log"; then break; fi
    sleep 1
done
grep '^Debian 1280x720' "$work/laptop.log"
sleep 3
win=$(xdotool search --onlyvisible --name 'PocketLinux Desktop' | tail -1)
geometry() { xdotool getwindowgeometry --shell "$win" | grep -E '^(WIDTH|HEIGHT)='; }
full() { geometry | grep -qx WIDTH=1280 && geometry | grep -qx HEIGHT=720; }
geometry
full
check_output() {
    guest touch "files/rootfs/tmp/check-$1"
    for i in {1..20}; do
        if guest ls "files/rootfs/tmp/$1-scale.json" >/dev/null 2>&1; then break; fi
        sleep .5
    done
    guest cat "files/rootfs/tmp/$1-scale.json" > "$work/$1.json"
    /usr/bin/python3 - "$work/$1.json" "$2" <<'PYTHON'
import json,sys
outputs = json.load(open(sys.argv[1]))['outputs']
output = next(o for o in outputs if o['name'] == 'WL-0')
print('KWIN_OUTPUT', sys.argv[1], output['scale'], output.get('size'), flush=True)
assert abs(output['scale']-float(sys.argv[2])) < .01, output
PYTHON
}
check_output phone 2
check_output laptop 1
capture kde
/usr/bin/python3 - "$work/laptop-kde.png" <<'PY'
import sys
from PIL import Image, ImageStat
image = Image.open(sys.argv[1]).convert('RGB')
assert image.size == (1280,720)
for edge in [(0,0,10,720),(1270,0,1280,720),(0,0,1280,10),(0,710,1280,720)]:
    assert max(ImageStat.Stat(image.crop(edge)).mean) > 15, edge
assert max(ImageStat.Stat(image).stddev) > 25
PY
echo PLASMA_LAPTOP_FULLSCREEN_PASS
xdotool mousemove 560 300 click 3
sleep 2
capture menu
/usr/bin/python3 - "$work" <<'PYTHON'
import sys
from pathlib import Path
from PIL import Image, ImageChops
def desktop(name):
    return Image.open(Path(sys.argv[1], 'laptop-'+name+'.png')).convert('RGB').crop((0,60,1280,640))
diff = ImageChops.difference(desktop('kde'), desktop('menu')).convert('L')
assert sum(diff.histogram()[25:]) > 3000, 'No visible response to the first right click'
PYTHON
xdotool key Escape
sleep .5
echo PLASMA_LAPTOP_MOUSE_PASS
xdotool key ctrl+alt+g
sleep 1
geometry
if full; then exit 1; fi
capture window
xdotool key ctrl+alt+Return
sleep 1
full
echo PLASMA_LAPTOP_RELEASE_PASS
guest touch files/rootfs/tmp/test-dock files/rootfs/tmp/show-files files/rootfs/tmp/show-term
for i in {1..25}; do
    if guest ls files/rootfs/tmp/term-ready >/dev/null 2>&1; then break; fi
    sleep 1
done
guest ls files/rootfs/tmp/term-ready >/dev/null 2>&1
sleep 3
xdotool mousemove 640 360 click 1
xdotool type --delay 85 'touch /tmp/laptop-ok'
xdotool key Return
sleep 2
capture terminal
guest ls files/rootfs/tmp/laptop-ok
echo PLASMA_LAPTOP_KONSOLE_PASS
xdotool key ctrl+alt+d
wait "$viewer"
viewer=
sleep 3
if adb forward --list | grep -q pocketlinux.desktop.v1; then exit 1; fi
guest ls files/rootfs/run/pocket/plasma/session-ready
adb shell dumpsys activity services "$id" | grep 'isForeground=true'
check_output restored 2
echo PLASMA_LAPTOP_DISCONNECT_PASS

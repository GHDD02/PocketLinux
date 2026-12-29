# Sourced by test_emulator.sh after the initial Android dialogs are dismissed.
guest() { adb shell run-as "$id" "$@"; }
for i in {1..65}; do
    if guest ls files/rootfs/tmp/xfce-ready >/dev/null 2>&1; then break; fi
    sleep 1
done
sleep 5
adb exec-out screencap -p > "$work/desktop.png"
guest cat files/rootfs/tmp/probe.log
guest cat files/rootfs/tmp/xfce-ready | grep ready
adb shell dumpsys activity services "$id" | grep 'isForeground=true'
echo XFCE_AUTOSTART_PASS
for app in files term web office; do
    guest touch "files/rootfs/tmp/show-$app"
    if [[ "$app" == web || "$app" == office ]]; then sleep 22; else sleep 6; fi
    adb exec-out screencap -p > "$work/$app.png"
done
guest cat files/rootfs/tmp/probe.log | tail -40
guest cat files/rootfs/tmp/office.log | tail -20 || true
guest ls files/rootfs/tmp/term-ready files/rootfs/tmp/https-ready
/usr/bin/python3 - "$work" <<'PY'
from PIL import Image, ImageChops
from pathlib import Path
import sys
def load(name):
    frame = Image.open(Path(sys.argv[1]) / (name + '.png')).convert('RGB')
    assert frame.size == (2340, 1080)
    return frame
prev = load('desktop')
assert prev.convert("L").histogram()[0] < prev.width * prev.height // 3
for app in ['files', 'term', 'web', 'office']:
    frame = load(app)
    assert sum(ImageChops.difference(prev, frame).convert('L').histogram()[15:]) > 120000, app
    prev = frame
PY
echo XFCE_ANDROID_DESKTOP_PASS

# Exercise the exact Dolphin action from inside the installed Debian runtime.
guest test -x files/rootfs/root/.local/share/kio/servicemenus/pocket-video.desktop
guest cat files/rootfs/root/.local/share/kio/servicemenus/pocket-video.desktop |
    tr -d '\r' | grep -Fx 'Exec=/usr/bin/python3 -IS /run/pocket/plasma/video.py %f'
adb shell -T "run-as $id sh -c 'cat >files/rootfs/root/play.mp4'" < tests/gpu/play.mp4
guest ls -l files/rootfs/root/play.mp4
adb shell dumpsys window | grep 'mCurrentFocus' || true
adb logcat -c
adb shell "run-as $id $lib/libpocketlinux.so --root files/rootfs -- /usr/bin/python3 -IS /run/pocket/plasma/video.py /root/play.mp4"
for attempt in {1..20}; do
    if adb logcat -d -s PocketLinux:I | grep 'VIDEO_SURFACE 640x360'; then break; fi
    sleep .5
done
adb logcat -d -s PocketLinux:I | grep 'VIDEO_SURFACE 640x360' || {
    adb logcat -d -s PocketLinux:I ActivityTaskManager:I AndroidRuntime:E VideoView:I MediaPlayer:I | tail -60
    exit 1
}
sleep 1
adb exec-out screencap -p > "$work/video.png"
/usr/bin/python3 - "$work/video.png" <<'PY'
from PIL import Image
import sys
frame = Image.open(sys.argv[1]).convert("RGB")
r, g, b = frame.getpixel((frame.width//2, frame.height//2))
assert r < 32 and g > 220 and b > 220, (r,g,b)
PY
adb shell input keyevent KEYCODE_BACK
sleep 2
adb shell dumpsys activity activities | grep -E '(mResumedActivity|topResumedActivity).*MainActivity'
echo PLASMA_VIDEO_RETURN_PASS

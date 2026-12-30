# The test AVD is CPU-only. Bypass the software-driver guard for this one
# disposable Mesa application, after verifying the guard in fallback.sh.
grep 'DEBIAN_DRAW_PASS' "$work/driver.txt"
guest test -S files/rootfs/run/pocket/virgl.sock
for driver in llvmpipe virpipe; do
    surface_option=
    if [[ "$driver" == virpipe ]]; then surface_option=allow_rgb10_configs=false; fi
    timeout 52 adb shell "run-as $id $lib/libpocketlinux.so --root files/rootfs -- /usr/bin/env \
        WAYLAND_DEBUG=client WAYLAND_DISPLAY=wayland-plasma XDG_RUNTIME_DIR=/run/user/0 EGL_PLATFORM=wayland \
        LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=$driver $surface_option VTEST_SOCKET_NAME=/run/pocket/virgl.sock \
        /usr/bin/timeout -s TERM -k 2 22 /usr/bin/stdbuf -oL /usr/bin/es2gears_wayland.x86_64-linux-gnu -info" \
        > "$work/$driver.log" 2>&1 &
    pid=$!
    for frame in 1 2 3; do
        sleep 4
        adb exec-out screencap -p > "$work/gears-$driver-$frame.png"
    done
    status=0
    wait "$pid" || status=$?
    grep -E "create_buffer\(|frames in |EGL_VERSION" "$work/$driver.log" |tail -10
    guest cat files/pocketlinux.log | grep PLX_READBACK |sort -u |tail -5 || true
    [[ "$status" == 124 || "$status" == 0 ]]
    grep -q 'frames in .* FPS' "$work/$driver.log"
done
/usr/bin/python3 - "$work" <<'PY'
import sys
from pathlib import Path
from PIL import Image, ImageChops

for driver in ('llvmpipe', 'virpipe'):
    prev = None
    for i in range(1, 4):
        screen = Image.open(Path(sys.argv[1]) / f'gears-{driver}-{i}.png').convert('RGB')
        w,h = screen.size
        window = screen.crop((w//2-290,h//2-290,w//2+290,h//2+290))
        pixels = list(window.getdata())
        red = sum(r>100 and g<70 and b<70 for r,g,b in pixels)
        green = sum(g>100 and r<70 and b<70 for r,g,b in pixels)
        blue = sum(b>100 and r<70 and g<70 for r,g,b in pixels)
        print(driver,i,red,green,blue)
        assert red>400 and green>400 and blue>400, (driver,i,red,green,blue)
        assert red>blue*2, "Red and blue gears are swapped"
        if prev is not None:
            changed = sum(ImageChops.difference(window,prev).convert('L').histogram()[32:])
            assert changed>400, (driver,i,changed)
        prev = window
    print('KDE_GEARS_PASS',driver)
PY

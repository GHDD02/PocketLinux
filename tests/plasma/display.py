"""Compare the composed Android screen with the original XRGB grid at native resolution."""
from pathlib import Path
import re
import subprocess
import sys
import time
from PIL import Image, ImageChops

work = Path(sys.argv[1])
package = 'com.pocketlinux.app.plasma'
component = package + '/com.pocketlinux.app.ScreenActivity'


def adb(*args):
    return subprocess.check_output(['adb', *args], timeout=30)


grid = bytes.fromhex('112233 eecc55') * 1170 + bytes.fromhex('1122dd 88aa99') * 1170
expected = Image.frombytes('RGB', (2340, 1080), grid * 540)
for step in ('initial', 'patch', 'bitmap', 'automatic', 'again', 'resume'):
    if step == 'patch':
        expected.paste((59, 162, 70), (973, 510, 1282, 581))
        expected.putpixel((2243, 1024), (171, 205, 239))
    if step == 'resume':
        adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
        time.sleep(2)
    adb('logcat', '-c')
    adb('shell', 'am', 'start', '-W', '-n', component, '--es', 'phase', step)
    path = work / ('display-' + step + '.png')
    # A cold AVD can take several seconds to allocate the first EGL surface.
    # Require the *new* renderer event as well as exact pixels, so a retained
    # snapshot from before a mode switch cannot satisfy the check.
    start_time = time.monotonic()
    event = {'initial': 'GLES_PRESENT ', 'automatic': 'GLES_SOFTWARE',
             'again': 'GLES_PRESENT ', 'resume': 'GLES_PRESENT ',
             'bitmap': 'SCREEN_TEST bitmap', 'patch': 'SCREEN_TEST patch'}[step]
    screen = None
    while time.monotonic() - start_time < 35:
        time.sleep(.5)
        logs = adb('logcat', '-d', '-s', 'PocketLinux:I').decode(errors='replace')
        if 'GLES presentation failed' in logs:
            raise AssertionError((step, logs[-1000:]))
        if event not in logs:
            continue
        path.write_bytes(adb('exec-out', 'screencap', '-p'))
        screen = Image.open(path).convert('RGB')
        if screen.size != expected.size:
            continue
        diff = ImageChops.difference(screen, expected)
        if diff.getbbox() is None:
            break
    else:
        mismatch = diff.getbbox() if screen and screen.size == expected.size else None
        raise AssertionError((step, mismatch, logs[-1000:]))
    if step == 'automatic':
        logs = adb('logcat', '-d').decode(errors='replace')
        assert 'GLES_SOFTWARE' in logs and 'GLES_PRESENT' not in logs, step
        print('DISPLAY_AUTO_PASS', next(line for line in logs.splitlines() if 'GLES_SOFTWARE' in line))
    if step in ('initial', 'again', 'resume'):
        logs = adb('logcat', '-d').decode(errors='replace')
        assert 'GLES_PRESENT ' in logs and 'GLES presentation failed' not in logs, step
    print('DISPLAY_SCREEN_PASS', step, screen.size, round(time.monotonic()-start_time,2), flush=True)

# Compare actual SurfaceFlinger layers, including frames outside the HWUI overlay.
for i, mode in enumerate(('again', 'bitmap', 'bitmap', 'again')):
    def start(phase):
        adb('shell', 'am', 'start', '-W', '-n', component, '--es', 'phase', phase)

    start(mode)
    time.sleep(1)
    adb('logcat', '-c')
    adb('shell', 'dumpsys', 'SurfaceFlinger', '--timestats', '-clear', '-enable')
    start('load')
    for _ in range(45):
        time.sleep(.5)
        log = adb('logcat', '-d', '-s', 'PocketLinux:I').decode(errors='replace')
        if 'SCREEN_LOAD' in log:
            break
    else:
        log = adb('logcat', '-d').decode(errors='replace')
    load = re.search(r'SCREEN_LOAD ms=(\d+) cpu_ms=(\d+)', log)
    assert load, 'no end of stream'
    print('DISPLAY_BENCH', i, 'gles' if mode == 'again' else 'bitmap', load.group(), flush=True)
    time.sleep(.5)
    stats = adb('shell', 'dumpsys', 'SurfaceFlinger', '--timestats', '-dump').decode(errors='replace')
    adb('shell', 'dumpsys', 'SurfaceFlinger', '--timestats', '-disable', '-clear')
    for line in stats.split('layerName = ')[1:]:
        if 'ScreenActivity' in line.splitlines()[0]:
            print('DISPLAY_LAYER', mode, line[:300].replace('\n', ' '), flush=True)
    (work / ('layer-' + str(i) + '.txt')).write_text(stats)
    expected.paste((0, 102, 85), (390, 216, 1890, 864))
    path = work / ('load-' + str(i) + '.png')
    path.write_bytes(adb('exec-out', 'screencap', '-p'))
    assert ImageChops.difference(Image.open(path).convert('RGB'), expected).getbbox() is None

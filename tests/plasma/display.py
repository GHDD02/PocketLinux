"""Compare the composed Android screen with the original XRGB grid at native resolution."""
from pathlib import Path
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
for step in ('initial', 'patch', 'bitmap', 'again', 'resume'):
    if step == 'patch':
        expected.paste((59, 162, 70), (973, 510, 1282, 581))
        expected.putpixel((2243, 1024), (171, 205, 239))
    if step == 'resume':
        adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
        time.sleep(2)
    adb('logcat', '-c')
    adb('shell', 'am', 'start', '-W', '-n', component, '--es', 'phase', step)
    path = work / ('display-' + step + '.png')
    for attempt in range(7):
        time.sleep(1)
        path.write_bytes(adb('exec-out', 'screencap', '-p'))
        screen = Image.open(path).convert('RGB')
        if screen.size != expected.size:
            continue
        diff = ImageChops.difference(screen, expected)
        if diff.getbbox() is None:
            break
    else:
        raise AssertionError((step, screen.size, None if screen.size != expected.size else diff.getbbox()))
    if step in ('initial', 'again', 'resume'):
        logs = adb('logcat', '-d').decode(errors='replace')
        assert 'GLES_PRESENT ' in logs and 'GLES presentation failed' not in logs, step
    print('DISPLAY_SCREEN_PASS', step, screen.size, flush=True)

"""Use the Russian Android controls and read the complete lab report on the AVD."""
import re
import sys
import time
from pathlib import Path
from controls import adb, bounds, click, screen


def bottom():
    scroll = max((n for n in screen() if n.get('class') == 'android.widget.ScrollView'),
                 key=lambda n: bounds(n)[3]-bounds(n)[1])
    l,t,r,b = bounds(scroll)
    x = (l+r)//2
    for _ in range(3):
        adb('shell', 'input', 'swipe', x, b-30, x, t+30, 150)
        time.sleep(.4)


click('Показать или скрыть меню')
click('Экран')
bottom()
click('Проверить GPU и видео')
end = time.monotonic() + 55
while time.monotonic() < end:
    bottom()
    report = '\n'.join(n.get('text', '') for n in screen())
    if 'AV1 ·' in report:
        break
else:
    raise AssertionError('No completed check in settings')
print(report, flush=True)
Path(sys.argv[1], 'gpu-settings.png').write_bytes(adb('exec-out', 'screencap', '-p'))
assert 'Debian · VirGL · Программный' in report, report
for fmt in ['H.264', 'HEVC', 'VP9', 'AV1']:
    assert re.search(re.escape(fmt) + r' · [^\n]+8/8', report), fmt
assert 'vulkan ' in report and 'gpu ' in report
print('PLASMA_SETTINGS_REPORT_PASS')

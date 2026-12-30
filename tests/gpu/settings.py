"""Use the Russian Android controls and read the complete lab report on the AVD."""
import re
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from pathlib import Path


def adb(*args):
    return subprocess.check_output(['adb', *map(str, args)], timeout=15)


def screen():
    time.sleep(.6)
    adb('shell', 'uiautomator', 'dump', '/sdcard/check.xml')
    return list(ET.fromstring(adb('exec-out', 'cat', '/sdcard/check.xml')).iter('node'))


def bounds(node):
    return list(map(int, re.findall(r'\d+', node.get('bounds'))))


def click(label):
    nodes = screen()
    for node in nodes:
        if label.casefold() in (node.get('text', '').casefold(), node.get('content-desc', '').casefold()):
            l, t, r, b = bounds(node)
            if b - t > 12 and r > l:
                adb('shell', 'input', 'tap', (l+r)//2, (t+b)//2)
                return
    raise AssertionError((label, [n.get('text') for n in nodes]))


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

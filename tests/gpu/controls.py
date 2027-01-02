"""Common controls on the disposable Android emulator."""
import re
import subprocess
import time
import xml.etree.ElementTree as ET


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

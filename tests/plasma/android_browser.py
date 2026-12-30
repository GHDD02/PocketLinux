"""Drive normal Firefox on the AVD and verify page content below the toolbar."""
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from PIL import Image


def adb(*args):
    return subprocess.check_output(['adb', *args], timeout=20)


def read_page(path):
    # Exclude browser title, tabs and address bar. Search terms alone are
    # never sufficient. Match the article heading or actual result text.
    with Image.open(path) as screen:
        width, height = screen.size
        body = screen.crop((0, int(height * .24), width, int(height * .89)))
        body = body.resize((1800, round(body.height * 1800 / width)))
        pixels = body.convert('RGB').tobytes()
        data = ('P6\n%d %d\n255\n' % body.size).encode() + pixels
    words = subprocess.check_output(
        ['tesseract', 'stdin', 'stdout', '-l', 'eng', '--psm', '11'],
        input=data, stderr=subprocess.DEVNULL, env=dict(os.environ, OMP_THREAD_LIMIT='1'), timeout=20)
    return ' '.join(words.decode(errors='replace').split())


PAGES = [
    ('site-debian', 'https://www.debian.org/', r'universal operating system|Debian Project|Debian community|the universal|Debian.{0,15}operating system'),
    ('site-plasma', 'https://kde.org/plasma-desktop/', r'Plasma is a Desktop|KDE for You|Get Involved'),
    ('search-web', 'https://duckduckgo.com/?q=debian+13+trixie', r'downloading debian|debian[. ]org.{0,30}(download|releases)|debian 13.{0,40}released'),
    ('search-man', 'https://manpages.debian.org/jump?q=apt-get', r'package handling utility|APT-GET.8.'),
    ('search-pathlib', 'https://docs.python.org/3/search.html?q=pathlib', r'found [0-9]+ pages|pages matching the search|object.oriented filesystem'),
    ('search-sqlite', 'https://docs.python.org/3/search.html?q=sqlite3', r'found [0-9]+ pages|pages matching the search|interface for SQLite'),
]


def check_keyboard(work):
    # Tap Firefox's location bar. A hardware key event cannot prove that
    # Android actually opened the IME, so also check the input manager.
    start = time.monotonic()
    adb('shell', 'input', 'tap', '930', '248')
    shown = False
    while time.monotonic() - start < 6:
        status = adb('shell', 'dumpsys', 'input_method')
        if b'mInputShown=true' in status or b'mIsInputViewShown=true' in status:
            shown = True
            print('ANDROID_IME_SHOWN_MS', round((time.monotonic()-start)*1000), flush=True)
            break
        time.sleep(.15)
    time.sleep(.8)
    (work / 'keyboard.png').write_bytes(adb('exec-out', 'screencap', '-p'))
    if not shown:
        print(adb('shell', 'logcat', '-d', '-s', 'PLXField:I', 'ImeTracker:I').decode(errors='replace')[-2200:], flush=True)
        for line in status.decode(errors='replace').splitlines():
            if any(k in line for k in ('mInputShown=', 'mIsInputViewShown=', 'mShowRequested=', 'mWindowVisible=', 'mCurFocusedWindow=')):
                print(line[:200])
    if shown:
        adb('shell', 'input', 'keycombination', 'KEYCODE_CTRL_LEFT', 'KEYCODE_A')
        adb('shell', 'input', 'text', 'pocketlinux')
        time.sleep(1)
        (work / 'keyboard-text.png').write_bytes(adb('exec-out', 'screencap', '-p'))
        adb('shell', 'input', 'keyevent', 'KEYCODE_BACK')
        time.sleep(1)
    adb('shell', 'input', 'keyevent', 'KEYCODE_ESCAPE')
    return shown


def run(work, package):
    passed = []
    keyboard = False
    previous = None
    for name, url, expected in PAGES:
        frame = work / (name + '.png')
        if previous is not None:
            adb('shell', 'input', 'keycombination', 'KEYCODE_CTRL_LEFT', 'KEYCODE_L')
            time.sleep(.6)
            adb('shell', "input text '" + url + "'")
            time.sleep(.4)
            adb('shell', 'input', 'keyevent', 'KEYCODE_ENTER')
        start = time.monotonic()
        opened_tab = False
        while True:
            time.sleep(3)
            frame.write_bytes(adb('exec-out', 'screencap', '-p'))
            body = read_page(frame)
            if re.search(expected, body, re.I) and (name != 'search-sqlite' or 'sqlite' in body.lower()):
                print('FIREFOX_SCREEN_PASS', name, body[:450], flush=True)
                passed.append(name)
                if not keyboard and name in ('site-debian', 'site-plasma', 'search-web'):
                    keyboard = check_keyboard(work)
                    print('ANDROID_IME_TEST', keyboard, flush=True)
                break
            if re.search('captcha|verify you are human|select all squares', body, re.I):
                print('CHALLENGE', name, flush=True)
                break
            elapsed = time.monotonic() - start
            if elapsed >= 45:
                print('UNCONFIRMED', name, body[:300], flush=True)
                break
            if elapsed >= 20 and not opened_tab:
                # A desktop using another keyboard layout may not receive
                # punctuation correctly. Ask the same Firefox to open a tab.
                adb('shell', 'run-as', package, 'touch', 'files/rootfs/tmp/open-' + name)
                opened_tab = True
                print('FIREFOX_NEW_TAB', name, flush=True)
        previous = name
    (work / 'firefox.png').write_bytes(frame.read_bytes())
    print('FIREFOX_CONFIRMED', passed, flush=True)
    assert 'site-debian' in passed and 'site-plasma' in passed
    assert len([n for n in passed if n.startswith('search-')]) >= 3
    print('PLASMA_ANDROID_LIVE_BROWSER_PASS')
    assert keyboard, 'Tapping the Firefox address bar did not show an Android keyboard'


if __name__ == '__main__':
    run(Path(sys.argv[1]), sys.argv[2])

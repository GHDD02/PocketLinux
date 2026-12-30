"""Drive normal Firefox on the AVD and verify page content below the toolbar."""
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from PIL import Image


def adb(*args):
    return subprocess.check_output(['adb', *args], timeout=20)


def read_page(path, banner=False):
    # Exclude browser title, tabs and address bar. Search terms alone are
    # never sufficient. Match the article heading or actual result text.
    with Image.open(path) as screen:
        width, height = screen.size
        # A second crop gives OCR a clean margin around the two-tone Debian banner.
        top, bottom = (275, 975) if banner else (int(height * .24), int(height * .89))
        body = screen.crop((0, top, width, bottom))
        body = body.resize((1800, round(body.height * 1800 / width)))
        pixels = body.convert('RGB').tobytes()
        data = ('P6\n%d %d\n255\n' % body.size).encode() + pixels
    words = subprocess.check_output(
        ['tesseract', 'stdin', 'stdout', '-l', 'eng', '--psm', '11'],
        input=data, stderr=subprocess.DEVNULL, env=dict(os.environ, OMP_THREAD_LIMIT='1'), timeout=20)
    return ' '.join(words.decode(errors='replace').split())


PAGES = [
    ('site-debian', 'https://www.debian.org/', r'universal operating system|Debian Project|Debian community'),
    ('site-plasma', 'https://kde.org/plasma-desktop/', r'Plasma is a Desktop|KDE for You|Get Involved'),
    ('search-web', 'https://duckduckgo.com/?q=debian+13+trixie', r'downloading debian|debian[. ]org.{0,30}(download|releases)|debian 13.{0,40}released'),
    ('search-man', 'https://manpages.debian.org/jump?q=apt-get', r'package handling utility|APT-GET.8.'),
    ('search-pathlib', 'https://docs.python.org/3/search.html?q=pathlib', r'found [0-9]+ pages|pages matching the search|object.oriented filesystem'),
    ('search-sqlite', 'https://docs.python.org/3/search.html?q=sqlite3', r'found [0-9]+ pages|pages matching the search|interface for SQLite'),
]


def wait_for_ime(visible):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        status = adb('shell', 'dumpsys', 'input_method')
        # mIsInputViewShown can remain true after the window disappears.
        if visible and b'mInputShown=true' in status and b'mWindowVisible=true' in status:
            return True
        if not visible and b'mInputShown=false' in status and b'mWindowVisible=false' in status:
            return True
        time.sleep(.25)
    return False


def check_keyboard(work):
    start = time.monotonic()
    adb('shell', 'input', 'tap', '930', '248')
    if not wait_for_ime(True):
        (work / 'no-keyboard.png').write_bytes(adb('exec-out', 'screencap', '-p'))
        return False
    print('ANDROID_IME_VISIBLE_MS', round((time.monotonic()-start)*1000), flush=True)
    time.sleep(1)
    (work / 'keyboard.png').write_bytes(adb('exec-out', 'screencap', '-p'))
    adb('shell', 'input', 'keycombination', 'KEYCODE_CTRL_LEFT', 'KEYCODE_A')
    # Pixel 6, API 36 at 2340x1080 with the app locale set to ru-RU.
    # Touch п р и в е т on Gboard. Injecting adb text would skip commitText.
    for x, y in [(1030,660), (1230,660), (1230,774), (627,660), (1030,547), (1420,774)]:
        adb('shell', 'input', 'tap', str(x), str(y))
        time.sleep(.15)
    time.sleep(1)
    path = work / 'keyboard-text.png'
    path.write_bytes(adb('exec-out', 'screencap', '-p'))
    with Image.open(path) as screen:
        cropped = screen.crop((517, 210, 1050, 271))
        data = io.BytesIO()
        cropped.resize((1599, 183)).save(data, 'PNG')
    entry = subprocess.check_output(['tesseract', 'stdin', 'stdout', '-l', 'rus', '--psm', '7'],
                                    input=data.getvalue(), stderr=subprocess.DEVNULL, timeout=15)
    print('GBOARD_READBACK', entry.decode().strip()[:50], flush=True)
    # The navigation bar down arrow dismisses Gboard even while the location
    # bar consumes Back or Escape. Verify the window has gone before browsing.
    adb('shell', 'input', 'tap', '238', '1015')
    if not wait_for_ime(False):
        adb('shell', 'input', 'keyevent', 'KEYCODE_BACK')
        assert wait_for_ime(False), 'IME remained visible after dismissal'
    adb('shell', 'input', 'keyevent', 'KEYCODE_ESCAPE')
    time.sleep(.8)
    (work / 'dismissed.png').write_bytes(adb('exec-out', 'screencap', '-p'))
    return 'привет' in entry.decode().lower()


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
            if name == 'site-debian' and not re.search(expected, body, re.I):
                body = read_page(frame, banner=True)
            if re.search(expected, body, re.I) and (name != 'search-sqlite' or 'sqlite' in body.lower()):
                print('FIREFOX_SCREEN_PASS', name, body[:450], flush=True)
                passed.append(name)
                if not keyboard and name in ('site-debian', 'site-plasma', 'search-web'):
                    keyboard = check_keyboard(work)
                    print('ANDROID_IME_TEST', keyboard, flush=True)
                    if not keyboard:
                        # Keep evidence even when a later field passes.
                        for shot in ('keyboard', 'keyboard-text', 'dismissed', 'no-keyboard'):
                            path = work / (shot + '.png')
                            if path.exists():
                                path.rename(work / (name + '-' + shot + '.png'))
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
    assert keyboard, 'Gboard did not deliver the expected word to Firefox'


if __name__ == '__main__':
    run(Path(sys.argv[1]), sys.argv[2])

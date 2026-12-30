"""Drive the Xfce or Plasma session through the PocketLinux display bridge."""
import mmap
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time

from PIL import Image, ImageChops
from check_browser import rendered
from mock_link import recv_lines_and_fds


def run(build, root, runtime, output, profile=Path("xfce")):
    plasma = profile.name == "plasma"
    here = Path(__file__).parent
    tmp = root / 'tmp'
    adapter = root / 'run/pocket' / profile
    ready = tmp / (profile.name + '-ready')
    if not plasma:
        shutil.copyfile(here / 'browser.html', tmp / 'browser.html')
    shutil.copyfile(here.parent / profile / 'probe', tmp / 'probe')
    if plasma:
        (tmp / 'test-dock').touch()
        probe = adapter / 'input.py'
        probe.write_text(probe.read_text()
                         .replace('request(display, context, 1, payload)', """if body.startswith(b'Test'):
            request(display, context, 2, payload + struct.pack('=II', 1, 0))
            import time
            time.sleep(.04)
        request(display, context, 1, payload)"""))
        test_script = tmp / 'probe'
        test_script.write_text(test_script.read_text().replace('firefox-esr --marionette https://www.debian.org/ &', 'MOZ_LOG=IMEHandler:4,sync WAYLAND_DEBUG=client firefox-esr --marionette https://www.debian.org/ 2>/tmp/input-gtk.log &'))
        script = adapter / 'workspace'
        script.write_text(script.read_text().replace('exec plasmashell', '/bin/sh /tmp/probe &\nexec plasmashell'))
    else:
        autostart = root / 'root/.config/autostart'
        autostart.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(here / 'probe.desktop', autostart / 'probe.desktop')
    name = f'plx-xfce-{os.getpid()}'
    dns = [l.split()[1] for l in Path('/etc/resolv.conf').read_text().splitlines()
           if l.startswith('nameserver ')]
    # Keep a 1170x540 logical desktop at each density. The pointer travels
    # in physical pixels, just like PanelView's production input.
    scale = int(os.getenv('PLX_PLASMA_SCALE', '240')) if plasma else 120
    def pixels(value):
        return (value * scale + 60) // 120
    width, height = pixels(1170), pixels(540)
    host = subprocess.Popen([
        build / 'pocketlinux_host', '--root', root, '--runtime', runtime, '--socket', name,
        '--size', f'{width}x{height}', *(['--plasma-scale', str(scale)] if plasma else []),
        '--dpi', '192', '--gpu', '0', '--desktop-language', 'ru',
        '--dns', ','.join(dns)
    ], stdin=subprocess.PIPE)
    frame, buf, fds = None, bytearray(), []
    with socket.socket(socket.AF_UNIX) as link:
        editors = []
        def pump(seconds):
            nonlocal frame
            until = time.monotonic() + seconds
            while time.monotonic() < until:
                try:
                    lines = recv_lines_and_fds(link, buf, fds)
                except socket.timeout:
                    continue
                if lines is None or host.poll() is not None:
                    raise RuntimeError('Desktop session exited')
                for line in lines:
                    if line.startswith('j '):
                        editors.append(int(line.split()[1]))
                        print("FOCUS_ANDROID", editors[-1], flush=True)
                    if line.startswith('f '):
                        w, h, stride, offset = map(int, line.split()[1:])
                        if frame:
                            frame[0].close()
                        fd = fds.pop(0)
                        frame = (mmap.mmap(fd, offset + stride * h, access=mmap.ACCESS_READ),
                                 (w, h), stride, offset)
                        os.close(fd)

        def capture(label):
            data, size, stride, offset = frame
            image = Image.frombytes('RGB', size, data[offset:], 'raw', 'BGRX', stride)
            image.save(output / (label + '.png'))
            return image

        try:
            link.settimeout(0.15)
            for _ in range(120):
                try:
                    link.connect('\0' + name)
                    break
                except (ConnectionRefusedError, FileNotFoundError):
                    time.sleep(0.1)
            link.sendall(f'z {width} {height}\n'.encode())
            for _ in range(90):
                if ready.is_file() and (adapter / 'session-ready').is_file():
                    break
                pump(0.5)
            pump(4)
            prev = capture('desktop')
            background = prev
            assert ready.is_file(), 'Desktop probe failed'
            assert (adapter / 'session-ready').is_file(), 'Desktop did not respond on D-Bus'
            for app in ('files', 'term', 'web', 'firefox', 'office'):
                if plasma and app == 'web':
                    continue
                if plasma and app == 'files':
                    # Use the real first launcher in the floating, eight-icon dock.
                    for button in (0, 1, 0):
                        link.sendall(f'm {pixels(368)} {pixels(505)} {button}\n'.encode())
                    link.sendall(f'm {pixels(945)} {pixels(210)} 0\n'.encode())
                (tmp / ('show-' + app)).touch()
                if app == 'firefox' and plasma:
                    sys.path.insert(0, str(here.parent / 'plasma'))
                    from live_browser import exercise
                    exercise(2828, pump, capture, lambda text: link.sendall(f't {text}\n'.encode()))
                else:
                    pump(10 if app in ('web', 'office') else 5)
                current = capture(app)
                if app == 'firefox' and not plasma:
                    for _ in range(25):
                        if rendered(current):
                            break
                        pump(1)
                        current = capture(app)
                    assert rendered(current), 'Firefox did not display the JavaScript and HTTPS result'
                    print(profile.name.upper() + '_ARM64_FIREFOX_JS_HTTPS_PASS', flush=True)
                assert sum(ImageChops.difference(prev, current).convert('L').histogram()[15:]) > 30000, app
                prev = current
            assert (tmp / 'term-ready').is_file()
            if not plasma:
                assert (tmp / 'https-ready').is_file(), 'HTTPS failed'
            assert background.size == (width, height)
            assert background.convert('L').histogram()[0] < background.width * background.height // 3
            if plasma:
                print('PLASMA_EDITOR_EVENTS', editors, flush=True)
                assert 1 in editors and 0 in editors, 'Expected editable field focus and blur from KWin'
            print('PLASMA_ARM64_DESKTOP_PASS' if plasma else 'XFCE_ARM64_PANEL_THUNAR_TERMINAL_WEB_OFFICE_PASS', flush=True)
        finally:
            if frame:
                capture('last')
                frame[0].close()
            for fd in fds:
                os.close(fd)
            host.stdin.close()
            host.terminate()
            try:
                host.wait(timeout=5)
            except subprocess.TimeoutExpired:
                host.kill()
                host.wait()
            if (tmp / 'input-gtk.log').is_file():
                messages = (tmp / 'input-gtk.log').read_text(errors='replace').splitlines()
                for msg in [s for s in messages if 'commit_string(' in s or 'OnCommitCompositionNative' in s or 'DispatchCompositionCommitEvent' in s][:30]:
                    print("IME_TEST", msg[:280])
            if (tmp / 'probe.log').is_file():
                print((tmp / 'probe.log').read_text(errors='replace')[-5600:])


if __name__ == '__main__':
    run(*map(Path, sys.argv[1:]))

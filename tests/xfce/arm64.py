"""Drive the stock Xfce session through the PocketLinux display bridge."""
import mmap
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time

from PIL import Image, ImageChops
from mock_link import recv_lines_and_fds


def run(build, root, runtime, output):
    here = Path(__file__).parent
    autostart = root / 'root/.config/autostart'
    autostart.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(here / 'probe.desktop', autostart / 'probe.desktop')
    tmp = root / 'tmp'
    shutil.copyfile(here / 'probe', tmp / 'probe')
    name = f'plx-xfce-{os.getpid()}'
    dns = [l.split()[1] for l in Path('/etc/resolv.conf').read_text().splitlines()
           if l.startswith('nameserver ')]
    host = subprocess.Popen([
        build / 'pocketlinux_host', '--root', root, '--runtime', runtime, '--socket', name,
        '--size', '1170x540', '--dpi', '192', '--gpu', '0', '--desktop-language', 'ru',
        '--dns', ','.join(dns)
    ], stdin=subprocess.PIPE)
    frame, buf, fds = None, bytearray(), []
    with socket.socket(socket.AF_UNIX) as link:
        def pump(seconds):
            nonlocal frame
            until = time.monotonic() + seconds
            while time.monotonic() < until:
                try:
                    lines = recv_lines_and_fds(link, buf, fds)
                except socket.timeout:
                    continue
                if lines is None or host.poll() is not None:
                    raise RuntimeError('Xfce session exited')
                for line in lines:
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
            link.sendall(b'z 1170 540\n')
            for _ in range(90):
                if (tmp / 'xfce-ready').is_file():
                    break
                pump(0.5)
            pump(4)
            prev = capture('desktop')
            background = prev
            if prev.convert('L').histogram()[0] >= 210600:
                # Keep the failing frame. Try Xfce's own reload and packaged
                # JPEG separately to isolate refresh and SVG loader failures.
                for step in ('reload', 'jpeg', 'restart'):
                    (tmp / ('diag-' + step)).touch()
                    pump(5)
                    capture(step)

            assert (tmp / 'xfce-ready').is_file(), 'Xfce autostart failed'
            for app in ('files', 'term', 'web', 'office'):
                (tmp / ('show-' + app)).touch()
                pump(10 if app in ('web', 'office') else 5)
                current = capture(app)
                assert sum(ImageChops.difference(prev, current).convert('L').histogram()[15:]) > 30000, app
                prev = current
            assert (tmp / 'term-ready').is_file()
            assert (tmp / 'https-ready').is_file(), 'HTTPS failed'
            assert background.size == (1170, 540) and background.convert('L').histogram()[0] < 210600
            print('XFCE_ARM64_PANEL_THUNAR_TERMINAL_WEB_OFFICE_PASS', flush=True)
        finally:
            if frame:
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
            if (tmp / 'probe.log').is_file():
                print((tmp / 'probe.log').read_text(errors='replace')[-5600:])


if __name__ == '__main__':
    run(*map(Path, sys.argv[1:]))

"""Repeat visibility changes with the actual Plasma applications still running."""
from pathlib import Path
import time


def exercise(host, root, link, width, height, pump, damage, capture):
    tmp = root / 'tmp'
    progress = root / 'root/scroll-checkpoints'
    for name in ('animate', 'animated', 'finish', 'finished'):
        (tmp / name).unlink(missing_ok=True)
    (tmp / 'soak-start').touch()
    for _ in range(60):
        pump(.25)
        if progress.exists():
            break
    assert progress.is_file(), 'No checkpoint from the live terminal'
    start = time.monotonic()
    proc = Path('/proc') / str(host.pid)
    cp = -1
    for cycle in range(36):
        damage.clear()
        pump(5)
        assert damage, 'No foreground updates'
        link.sendall(b'z 0 0\n')
        pump(.5)
        damage.clear()
        before = len(progress.read_bytes())
        pump(4)
        assert not damage, 'Display updated while hidden'
        assert progress.stat().st_size > before, 'Background job stalled'
        link.sendall(f'z {width} {height}\n'.encode())
        pump(.5)
        assert width * height in damage, 'Missing snapshot when returning'
        checks = [int(n) for n in progress.read_text().splitlines()]
        assert checks == list(range(len(checks))) and checks[-1] > cp
        cp = checks[-1]
        if cycle in (0, 17, 35):
            capture('soak-' + str(cycle + 1))
        if cycle % 6 == 5:
            rss = next(line for line in (proc / 'status').read_text().splitlines() if line.startswith('VmRSS:'))
            print('PLX_SOAK', cycle + 1, 'host', rss, 'fds', len(list((proc / 'fd').iterdir())),
                  'checkpoints', cp + 1, flush=True)
    (tmp / 'finish').touch()
    pump(2)
    assert int((tmp / 'finished').read_text()) >= cp * 15
    print('PLX_SOAK_PASS', round(time.monotonic()-start), 'seconds', 36, 'restores', cp + 1, 'checkpoints', flush=True)

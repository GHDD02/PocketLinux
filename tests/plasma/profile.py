"""Measure the disposable Android 16 AVD, without changing production code."""
from pathlib import Path
import csv
import os
import re
import statistics
import subprocess
import sys
import time

package, folder, version = sys.argv[1:]
work = Path(folder)
activity = package + '/com.pocketlinux.app.MainActivity'
root = 'files/rootfs/'
probe = root + 'tmp/'


def adb(*args, script=None):
    return subprocess.check_output(['adb', *args], input=script, timeout=60)


def guest(*args):
    return adb('shell', 'run-as', package, *args).decode().strip()


def wait_for(path):
    until = time.monotonic() + 85
    while time.monotonic() < until:
        if guest('sh', '-c', '"test -e ' + path + ' && echo yes || echo no"') == 'yes':
            return
        time.sleep(.25)
    raise TimeoutError(path)


def start():
    adb('shell', 'am', 'start', '-W', '-n', activity, '--es', 'gpu', 'off')


def shot(kind):
    (work / (version + '-' + kind + '.png')).write_bytes(adb('exec-out', 'screencap', '-p'))


def sample():
    # Only the test application's processes. Android's /proc/stat counters
    # are in USER_HZ (100 on the API 36 x86_64 image), RSS in 4 KiB pages.
    rows = adb('shell', 'ps', '-A', '-o', 'UID,PID').decode().splitlines()
    user = guest('id', '-u')
    pids = [r.split()[1] for r in rows if r.split() and r.split()[0] == user]
    assert pids, (user, rows[:3])
    cmd = 'cat ' + ' '.join('/proc/' + pid + '/stat' for pid in pids if pid.isdigit())
    data = adb('shell', '-T', 'run-as', package, 'sh',
               script=(cmd + ' 2>/dev/null || true\n').encode()).decode(errors='replace')
    procs = {}
    for row in data.splitlines():
        ident, _, tail = row.rpartition(') ')
        v = tail.split()
        if len(v) >= 22:
            procs[(ident, v[19])] = int(v[11]) + int(v[12]), int(v[21])
    assert len(procs) >= 3, (user, len(pids), len(procs), rows[:3])
    return time.monotonic(), procs


def memory(label, processes):
    # Summing RSS counts shared libraries multiple times. Count shared pages
    # proportionally when the Android kernel lets run-as read the rollups.
    pids = [pid.split()[0] for pid, _ in processes]
    paths = ' '.join('/proc/' + pid + '/smaps_rollup' for pid in pids if pid.isdigit())
    data = adb('shell', '-T', 'run-as', package, 'sh',
               script=('cat ' + paths + ' 2>/dev/null || true\n').encode()).decode()
    kb = re.findall(r'^Pss:\s+(\d+)', data, re.M)
    mib = round(sum(map(int, kb)) / 1024) if len(kb) == len(pids) else 'incomplete'
    print('PLX_MEMORY', version, label, 'pss_MiB', mib, 'read', len(kb), 'of', len(pids))


def timings(gfx, run):
    # Android keeps a ring of the most recent frames for each window. Ignore
    # incomplete records, re-layout frames, and clocks unavailable on this API.
    rows = []
    for block in gfx.split('---PROFILEDATA---')[1::2]:
        for row in csv.DictReader(block.strip().splitlines()):
            if row.get('Flags') == '0':
                rows.append(row)
    for begin, end in [('IntendedVsync', 'Vsync'), ('Vsync', 'SyncQueued'),
                       ('SyncQueued', 'SyncStart'), ('SyncStart', 'IssueDrawCommandsStart'),
                       ('IssueDrawCommandsStart', 'SwapBuffers'), ('SwapBuffers', 'FrameCompleted')]:
        ms = []
        for row in rows:
            a, b = row.get(begin), row.get(end)
            if a and b and a.isdigit() and b.isdigit() and 0 < int(a) <= int(b) < 2**63 - 1:
                ms.append((int(b)-int(a)) / 1e6)
        if ms:
            print('PLX_TIMING', version, run, begin, end, len(ms), 'p50_ms',
                  round(statistics.median(ms), 2), 'p95_ms', round(sorted(ms)[int(.95*len(ms))], 2))


def measure(label, duration):
    start_time, first = sample()
    time.sleep(duration)
    end_time, last = sample()
    ticks = {pid: last[pid][0] - first[pid][0] for pid in first.keys() & last.keys()}
    # A process that used one core for the whole interval reports 100%.
    dt = end_time - start_time
    print('PLX_LOAD', version, label, 'cpu_pct=%.1f' % (sum(ticks.values()) / dt),
          'sum_rss_MiB=%d' % (sum(p[1] for p in last.values()) / 256),
          'processes=%d' % len(last), 'top', [(p[0], round(ticks[p]/dt, 1))
            for p in sorted(ticks, key=ticks.get, reverse=True)[:5]], flush=True)
    return last


def cold_start():
    adb('shell', 'am', 'force-stop', package)
    guest('rm', '-f', probe+'plasma-ready', 'files/pocketlinux.log', probe+'animate',
          probe+'animated', probe+'finish', probe+'finished')
    t = time.monotonic()
    start()
    wait_for(probe + 'plasma-ready')
    ms = round(1000 * (time.monotonic() - t))
    assert guest('cat', root+'root/persistence-check') == 'work saved before restart'
    print('PLX_START_MS', version, ms, flush=True)
    return ms


wait_for(probe+'plasma-ready')
if version == 'rc4':
    assert guest('cat', root+'root/persistence-check') == 'work saved before restart'
else:
    guest('sh', '-c', '"echo work saved before restart > ' + root + 'root/persistence-check && sync"')
starts = [cold_start() for _ in range(5)]
print('PLX_START_MEDIAN_MS', version, statistics.median(starts), flush=True)
time.sleep(5)
memory('idle', measure('idle', 8))
guest('touch', probe+'animate')
wait_for(probe+'animated')
time.sleep(2)
for run in range(1, 4):
    adb('shell', 'dumpsys', 'gfxinfo', package, 'reset')
    procs = measure('terminal', 10)
    gfx = adb('shell', 'dumpsys', 'gfxinfo', package, 'framestats').decode()
    print('PLX_UI', version, run, re.findall(r'(?:Total frames rendered|Janky frames|\d+th percentile): .*', gfx)[:6])
    timings(gfx, run)
    if version != 'rc3':
        # The desktop has its own layer. gfxinfo only measures the Android UI above it.
        log = adb('logcat', '-d', '-t', '4000').decode(errors='replace')
        swaps = [row for row in log.splitlines() if 'GLES_PRESENT' in row or 'GLES_SOFTWARE' in row]
        print('PLX_GL', run, swaps[-1] if swaps else 'No surface log', flush=True)
        if 'GLES presentation failed' in log:
            print([row for row in log.splitlines() if 'GLES presentation failed' in row][-2:])
memory('terminal', procs)
shot('terminal')
adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
time.sleep(2)
memory('hidden-terminal', measure('hidden-terminal', 12))
guest('touch', probe+'finish')
wait_for(probe+'finished')
time.sleep(1)
start()
time.sleep(2)
shot('resumed')
counter = guest('cat', probe+'finished')
assert counter.isdigit()
# A running guest alone cannot tell us whether Android restored its final frame.
screen = subprocess.check_output(
    ['tesseract', work / (version + '-resumed.png'), 'stdout', '-l', 'eng', '--psm', '6'],
    env=dict(os.environ, OMP_THREAD_LIMIT='1'), timeout=30).decode()
assert 'BACKGROUND WORK FINISHED ' + counter in screen, (counter, screen[-400:])
print('PLX_RESUMED', version, counter, 'verified on screen', flush=True)
cold_start()

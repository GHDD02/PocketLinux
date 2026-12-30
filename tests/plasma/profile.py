"""Measure the disposable Android 16 AVD, without changing production code."""
from pathlib import Path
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
if version == 'rc3':
    assert guest('cat', root+'root/persistence-check') == 'work saved before restart'
else:
    guest('sh', '-c', '"echo work saved before restart > ' + root + 'root/persistence-check && sync"')
starts = [cold_start() for _ in range(5)]
print('PLX_START_MEDIAN_MS', version, statistics.median(starts), flush=True)
time.sleep(5)
measure('idle', 8)
guest('touch', probe+'animate')
wait_for(probe+'animated')
time.sleep(2)
adb('shell', 'dumpsys', 'gfxinfo', package, 'reset')
measure('terminal', 10)
shot('terminal')
gfx = adb('shell', 'dumpsys', 'gfxinfo', package).decode()
print('PLX_UI', version, re.findall(r'(?:Total frames rendered|Janky frames|\d+th percentile): .*', gfx)[:6])
adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
time.sleep(2)
measure('hidden-terminal', 12)
guest('touch', probe+'finish')
wait_for(probe+'finished')
time.sleep(1)
start()
time.sleep(2)
shot('resumed')
assert guest('cat', probe+'finished').isdigit()
print('PLX_RESUMED', version, guest('cat', probe+'finished'), flush=True)
cold_start()

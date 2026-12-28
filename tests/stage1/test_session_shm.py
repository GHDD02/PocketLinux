"""Start two guests through the real host, plus a separate CLI on the same filesystem."""
from pathlib import Path
import os
import socket
import subprocess
import sys
import time

build, root = map(Path, sys.argv[1:])
runtime = build / "pocketlinux"
sock = f"plx-ipc-{os.getpid()}"
binary = "/tests/test_sysvshm"
stale = root / "dev/shm/.plx-sysv-1"
stale.write_bytes(b"untouched")

host = subprocess.Popen([
    build / "pocketlinux_host", "--root", root, "--runtime", runtime,
    "--socket", sock, "--gpu", "0", "--guest-cmd", binary, "desktop",
], stdout=subprocess.PIPE, text=True)
try:
    deadline = time.monotonic() + 10
    while not (root / "tmp/desktop-ready").exists():
        if host.poll() is not None or time.monotonic() > deadline:
            raise RuntimeError("desktop did not start")
        time.sleep(0.02)
    subprocess.run([runtime, "--root", root, "--", binary, "independent"], check=True, timeout=5)
    with socket.socket(socket.AF_UNIX) as link:
        link.connect("\0" + sock)
        link.sendall(f"r\t{binary} peer\n".encode())
        out, _ = host.communicate(timeout=15)
    if host.returncode != 0 or "SYSV_SESSION_PASS" not in out:
        raise RuntimeError(f"session failed ({host.returncode}): {out}")
    if stale.read_bytes() != b"untouched" or list(stale.parent.glob(".plx-sysv-*")) != [stale]:
        raise RuntimeError("unexpected segment cleanup")
    print(out.strip())
finally:
    if host.poll() is None:
        host.terminate()
        try:
            host.wait(timeout=3)
        except subprocess.TimeoutExpired:
            host.kill()
            host.wait()

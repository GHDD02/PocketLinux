"""Run the Debian desktop in a disposable image and stand in for Android Link."""
import mmap
import os
from pathlib import Path
import socket
import subprocess
import sys
import time

from mock_link import recv_lines_and_fds


# Start real Wayland and X11 clients from Labwc's session. Querying the X11
# keymap also triggers Xwayland on images that start the X server on demand.
AUTOSTART = """#!/bin/sh
echo "$WAYLAND_DISPLAY $DISPLAY" > /tmp/desktop-started
xkbcomp -xkb "$DISPLAY" /tmp/desktop-keymap.xkb >/tmp/desktop-x11.log 2>&1 &
foot -o colors.background=175c73 /bin/sh -c '
    wlr-randr > /tmp/desktop-initial
    echo PocketLinux
    read -r line
    echo "$line" > /tmp/desktop-input
    wlr-randr > /tmp/desktop-outputs
    sleep 30
' >/tmp/desktop-foot.log 2>&1 &
"""


def run(build, root):
    autostart = root / "root/.config/labwc/autostart"
    autostart.parent.mkdir(parents=True, exist_ok=True)
    with autostart.open("x") as f:
        f.write(AUTOSTART)
    autostart.chmod(0o755)
    name = f"plx-desktop-{os.getpid()}"
    host = subprocess.Popen([
        build / "pocketlinux_host", "--root", root, "--runtime", build / "pocketlinux",
        "--socket", name, "--gpu", "0", "--size", "1024x640", "--dpi", "96",
    ])
    fb = None
    fds = []
    try:
        deadline = time.monotonic() + 30
        with socket.socket(socket.AF_UNIX) as link:
            while True:
                try:
                    link.connect("\0" + name)
                    break
                except (ConnectionRefusedError, FileNotFoundError):
                    if host.poll() is not None or time.monotonic() > deadline:
                        raise
                    time.sleep(0.05)
            link.settimeout(0.2)
            link.sendall(b"z 1024 640\n")
            buf = bytearray()
            shell = resizing = sent = False
            keyboard = root / "tmp/desktop-input"
            keymap = root / "tmp/desktop-keymap.xkb"
            initial = root / "tmp/desktop-initial"
            outputs = root / "tmp/desktop-outputs"
            while time.monotonic() < deadline:
                try:
                    lines = recv_lines_and_fds(link, buf, fds)
                except socket.timeout:
                    lines = []
                if lines is None or host.poll() is not None:
                    raise RuntimeError("desktop closed early")
                for line in lines:
                    if line == "h":
                        shell = True
                    elif line.startswith("f "):
                        width, height, stride, offset = map(int, line.split()[1:])
                        if (width, height) not in ((1024, 640), (640, 960)) or not fds:
                            raise RuntimeError(f"unexpected framebuffer {line}")
                        if fb is not None:
                            fb.close()
                        fb = mmap.mmap(fds[0], offset + height * stride, access=mmap.ACCESS_READ)
                        os.close(fds.pop(0))
                # Foot paints a distinctive background. The outer compositor's
                # first frame alone does not establish that the terminal drew.
                if shell and not sent and fb is not None and fb[:].count(b"\x73\x5c\x17") > 4096:
                    if not resizing and initial.exists() and "1024x640 px (current)" in initial.read_text():
                        print("LABWC_FRAME_PASS", flush=True)
                        link.sendall(b"z 640 960\n")
                        resizing = True
                    elif resizing and (width, height) == (640, 960):
                        link.sendall(b"t pocketlinux\nk 13 1\nk 13 0\n")
                        sent = True
                if sent and keyboard.exists() and keyboard.read_text() == "pocketlinux\n":
                    if (outputs.exists() and "640x960 px (current)" in outputs.read_text()
                            and keymap.exists() and b"xkb_symbols" in keymap.read_bytes()):
                        print("DEBIAN13_DESKTOP_PASS labwc pixman resize foot keyboard Xwayland", flush=True)
                        return
            raise RuntimeError(f"desktop timeout (shell={shell}, resizing={resizing}, input sent={sent})")
    except Exception:
        for path in sorted((root / "tmp").glob("desktop-*")):
            if path.suffix != ".xkb":
                print(path.name, path.read_text(errors="replace")[-1500:], file=sys.stderr)
        raise
    finally:
        if fb is not None:
            fb.close()
        for fd in fds:
            os.close(fd)
        host.terminate()
        try:
            host.wait(timeout=4)
        except subprocess.TimeoutExpired:
            host.kill()
            host.wait()


if __name__ == "__main__":
    build, root = map(Path, sys.argv[1:])
    run(build, root)
    if any((root / "run/user/0").glob("plx-x11-*")):
        raise RuntimeError("session Xauthority directory remained after shutdown")

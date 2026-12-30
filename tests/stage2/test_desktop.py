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
    # The outer framebuffer resize can precede Labwc publishing its new
    # output mode. Query the actual Wayland state until it catches up.
    tries=0
    while [ "$tries" -lt 50 ]; do
        wlr-randr > /tmp/desktop-outputs || exit 1
        grep -Fq "640x960 px (current)" /tmp/desktop-outputs && break
        tries=$((tries + 1))
        sleep 0.1
    done
    sleep 30
' >/tmp/desktop-foot.log 2>&1 &
"""


def run(build, root, android_runtime=None, terminal=False, profile=False):
    started = time.monotonic()
    if profile:
        width, height, dpi = 1170, 540, 192
        options = ["--desktop-language", "ru", "--log", root.parent / "profile.log"]
        marker = root / "tmp/profile-check"
        if marker.exists():
            raise RuntimeError("expected an unused profile test image")
    elif terminal:
        width, height, dpi = 2340, 1080, 192
        options = ["--terminal", "--log", root.parent / "terminal.log"]
        marker = root / "tmp/terminal-check"
        if marker.exists():
            raise RuntimeError("expected an unused test image")
    elif android_runtime:
        width, height, dpi = 2340, 1080, 192
        phone = root.parent / "phone"
        phone.mkdir(exist_ok=True)
        options = ["--gpu", "1", "--phone", phone, "--log", root.parent / "startup.log"]
    else:
        width, height, dpi = 1024, 640, 96
        options = ["--gpu", "0"]
        autostart = root / "root/.config/labwc/autostart"
        autostart.parent.mkdir(parents=True, exist_ok=True)
        with autostart.open("x") as f:
            f.write(AUTOSTART)
        autostart.chmod(0o755)
    size = (width, height)
    name = f"plx-desktop-{os.getpid()}"
    host = subprocess.Popen([
        build / "pocketlinux_host", "--root", root, "--runtime", android_runtime or build / "pocketlinux",
        "--socket", name, "--size", f"{width}x{height}", "--dpi", str(dpi), *options,
    ], stdin=subprocess.PIPE)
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
            link.sendall(f"z {width} {height}\n".encode())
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
                        if (width, height) not in (size, (640, 960)) or not fds:
                            raise RuntimeError(f"unexpected framebuffer {line}")
                        if fb is not None:
                            fb.close()
                        fb = mmap.mmap(fds[0], offset + height * stride, access=mmap.ACCESS_READ)
                        os.close(fds.pop(0))
                if profile:
                    if not shell or fb is None:
                        continue
                    pixels = fb[offset:offset + height * stride]
                    if not sent:
                        panel = pixels[-48 * stride:]
                        # Actual launcher and blue background, not just "h".
                        if (panel.count(b"\xd3\xe3\x63") < 400 or
                                pixels[:height * stride // 2].count(b"\x00\x00\x00") > 5000):
                            continue
                        print(f"PROFILE_FRAME_PASS {width}x{height} {time.monotonic()-started:.3f}s", flush=True)
                        # Click the visible Terminal button, then use Bash.
                        link.sendall(b"m 240 517 0\nm 240 517 1\nm 240 517 0\n")
                        sent = True
                    elif not resizing and pixels.count(b"\x38\x22\x10") > 4096:
                        time.sleep(0.35)
                        link.sendall(b"t [[ $- == *m* ]] && echo works > /tmp/profile-check\nk 13 1\nk 13 0\n")
                        resizing = True
                    elif resizing and marker.exists() and marker.read_text() == "works\n":
                        print("PROFILE_TERMINAL_CLICK_PASS", flush=True)
                        return
                    continue
                if terminal:
                    if shell and not sent and fb is not None and fb[:].count(b"\x73\x5c\x17") > 4096:
                        # Foot can paint its first background before Bash has
                        # configured the PTY and started accepting input.
                        time.sleep(0.35)
                        link.sendall(b"t echo ready > /tmp/terminal-check\nk 13 1\nk 13 0\n")
                        sent = True
                    if sent and marker.exists() and marker.read_text() == "ready\n":
                        print("TERMINAL_PASS Bash path input", flush=True)
                        return
                    continue
                if android_runtime:
                    # The stock v0.4.0 autostart launches Waybar. A black
                    # desktop or a connected socket alone must fail this test.
                    if shell and fb is not None and (width, height) == size:
                        panel = fb[offset + (height - 60) * stride:offset + height * stride]
                        if panel.count(b"\x27\x1f\x1b") > 4096 and panel.count(b"\x36\x86\x23") > 128:
                            print("STOCK_DESKTOP_PASS 2340x1080 Waybar menu", flush=True)
                            return
                    continue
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
        for log in (root.parent / "startup.log", root.parent / "terminal.log", root / "tmp/waybar.log"):
            if log.is_file():
                print(log.name, log.read_text(errors="replace")[-2000:], file=sys.stderr)
        for path in sorted((root / "tmp").glob("desktop-*")):
            if path.suffix != ".xkb":
                print(path.name, path.read_text(errors="replace")[-1500:], file=sys.stderr)
        raise
    finally:
        if fb is not None:
            fb.close()
        for fd in fds:
            os.close(fd)
        host.stdin.close()
        host.terminate()
        try:
            host.wait(timeout=4)
        except subprocess.TimeoutExpired:
            host.kill()
            host.wait()


if __name__ == "__main__":
    build, root = map(Path, sys.argv[1:3])
    runtime = Path(sys.argv[3]) if len(sys.argv) > 3 else None
    run(build, root, runtime)
    if runtime:
        run(build, root, runtime, terminal=True)
        if (root / "run/pocket/desktop/swaybg").exists():
            run(build, root, runtime, profile=True)
    if any((root / "run/user/0").glob("plx-x11-*")):
        raise RuntimeError("session Xauthority directory remained after shutdown")

#!/usr/bin/env python3
"""Mock Link.java client testing pocketlinux-host's abstract socket + SCM_RIGHTS + control socket."""
import array
import mmap
import os
import socket
import select
import struct
import sys
import time

def recv_lines_and_fds(sock, buf, fds):
    data, anc, _, _ = sock.recvmsg(8192, socket.CMSG_SPACE(16 * 4))
    if not data:
        return None
    for lvl, typ, cdata in anc:
        if lvl == socket.SOL_SOCKET and typ == socket.SCM_RIGHTS:
            arr = array.array("i")
            arr.frombytes(cdata[:len(cdata) - (len(cdata) % arr.itemsize)])
            fds.extend(arr)
    buf.extend(data)
    lines = []
    while True:
        nl = buf.find(b"\n")
        if nl < 0:
            break
        lines.append(bytes(buf[:nl]).decode("utf-8"))
        del buf[:nl + 1]
    return lines

def main():
    sock_name = sys.argv[1]
    ctrl_path = sys.argv[2]

    # Connect to pocketlinux-host abstract Unix socket
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    deadline = time.time() + 10.0
    while True:
        try:
            s.connect("\0" + sock_name)
            break
        except OSError:
            if time.time() > deadline:
                raise
            time.sleep(0.05)

    s.settimeout(10.0)
    s.sendall(b"z 640 480\n")

    buf = bytearray()
    fds = []
    fb_mm = None
    fb_w = fb_h = fb_stride = 0
    saw_shell = False
    saw_color1 = False
    saw_color2 = False
    saw_open = False
    sent_inputs = False
    editors = []

    def map_fb(line):
        nonlocal fb_mm, fb_w, fb_h, fb_stride
        parts = line.split()
        w, h, stride, off = int(parts[1]), int(parts[2]), int(parts[3]), int(parts[4])
        assert fds, f"missing SCM_RIGHTS fd for {line}"
        fd = fds.pop(0)
        if fb_mm is not None:
            fb_mm.close()
        fb_mm = mmap.mmap(fd, off + stride * h, mmap.MAP_SHARED, mmap.PROT_READ)
        os.close(fd)
        fb_w, fb_h, fb_stride = w, h, stride
        print(f"[mock_link] mapped fb {w}x{h} stride={stride}")

    def read_px(x, y):
        off = y * fb_stride + x * 4
        return struct.unpack_from("<I", fb_mm, off)[0] & 0xFFFFFF

    deadline = time.time() + 15.0
    while time.time() < deadline:
        lines = recv_lines_and_fds(s, buf, fds)
        if lines is None:
            break
        for line in lines:
            if line.startswith("f "):
                map_fb(line)
            elif line.startswith("d "):
                if fb_mm is not None:
                    px = read_px(10, 10)
                    if px == 0x112233 and not saw_color1:
                        saw_color1 = True
                        print("[mock_link] verified frame 1 pixel 0x112233")
                    elif px == 0x445566 and not saw_color2:
                        saw_color2 = True
                        print("[mock_link] verified frame 2 (resized 800x600) pixel 0x445566")
            elif line == "h":
                saw_shell = True
                print("[mock_link] received shell-ready (h)")
            elif line.startswith("j "):
                editors.append(line)
            elif line.startswith("s open "):
                print(f"[mock_link] received hand-over: {line}")
                if line == "s open https://debian.org":
                    saw_open = True
            elif line.startswith("x "):
                print(f"[mock_link] session ended: {line}")

        if saw_shell and saw_color1 and not sent_inputs:
            sent_inputs = True
            # Send pointer, click, wheel, US+RU text ("AП"), clipboard, control socket open, and resize!
            s.sendall(b"m 100 150 1\n")
            s.sendall(b"m 100 150 0\n")
            # Keep the guest alive and hide Android before the wheel event.
            # The client paints once, then becomes static. Restoration must
            # deliver those pixels without waiting for another Wayland commit.
            s.sendall(b"z 0 0\nw 120\n")
            while read_px(639, 479) != 0x8899AA and time.time() < deadline:
                time.sleep(.005)
            assert read_px(639, 479) == 0x8899AA, 'Guest stopped while hidden'
            while select.select([s], [], [], .08)[0]:
                hidden = recv_lines_and_fds(s, buf, fds)
                assert hidden is not None and not any(l.startswith('d ') for l in hidden), hidden
            s.sendall(b"z 640 480\n")
            restored = recv_lines_and_fds(s, buf, fds)
            assert restored and 'd 0 0 640 480' in restored, restored
            assert read_px(10, 10) == 0x8899AA
            print("BACKGROUND_SNAPSHOT_PASS")
            s.sendall("p clip_hello\\nworld\n".encode("utf-8"))
            s.sendall("t AП\n".encode("utf-8"))
            time.sleep(0.15)
            # Test control socket (xdg-open bridge)
            cs = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            cs.connect(ctrl_path)
            cs.sendall(b"open https://debian.org\n")
            # Burst, orderly blur, and a connection lost while focused.
            cs.sendall(b"editor 1\neditor 0\neditor 1\n")
            cs.close()
            time.sleep(0.1)
            # Trigger resize 800x600
            s.sendall(b"z 800 600\n")

        if saw_color1 and saw_shell and saw_open and saw_color2:
            break

    if fb_mm is not None:
        fb_mm.close()
    s.close()

    assert saw_shell, "did not receive h (shell ready)"
    assert saw_color1, "did not receive 0x112233 frame 1"
    assert saw_open, "did not receive control socket hand-over 's open https://debian.org'"
    assert saw_color2, "did not receive resized 800x600 0x445566 frame 2"
    assert editors == ['j 1', 'j 0', 'j 1', 'j 0'], editors
    print("MOCK_LINK_PASS")

if __name__ == "__main__":
    main()

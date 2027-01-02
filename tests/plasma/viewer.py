"""Run the release viewer in an isolated X server against a deterministic PLX1 peer."""
from pathlib import Path
import os
import socket
import struct
import subprocess as sp
import sys
import tempfile
import time
import zlib

viewer = Path(sys.argv[1]).resolve(strict=True)
env = dict(os.environ, SDL_RENDER_DRIVER='software', SDL_VIDEODRIVER='x11')


def xdo(*args):
    return sp.check_output(['xdotool', *map(str, args)], timeout=4).decode().strip()


def wait_for(check):
    for _ in range(60):
        if check():
            return
        time.sleep(.1)
    raise AssertionError('No expected change in the viewer')


def frame(x, y, w, h, color):
    data = zlib.compress(bytes(color)*w*h, 1)
    return b'PLX1' + struct.pack('!7I', 1280, 720, x, y, w, h, len(data)) + data


def test(path, listener, drop):
    port = listener.getsockname()[1]
    command = path / 'adb'
    command.write_text(f'''#!/bin/sh
case "$*" in
    "forward tcp:0 localabstract:pocketlinux.desktop.v1") echo {port} ;;
    "forward --remove tcp:{port}") touch removed ;;
    *) exit 1 ;;
esac
''')
    command.chmod(0o700)
    env['PATH'] = str(path) + ':' + os.environ['PATH']
    client = sp.Popen([viewer, '--adb'], cwd=path, env=env)
    try:
        peer, _ = listener.accept()
        peer.settimeout(4)
        with peer, peer.makefile('rb') as stream:
            peer.sendall(b'PLX1')
            assert stream.read(16) == struct.pack('!4I', 0x504c5831, 1280, 720, 0)
            peer.sendall(frame(0, 0, 1280, 720, (7, 93, 194, 0)))
            peer.sendall(frame(0, 0, 640, 360, (230, 120, 2, 0)))
            time.sleep(.7)
            win = xdo('search', '--onlyvisible', '--name', 'PocketLinux Desktop').splitlines()[-1]
            def size():
                return xdo('getwindowgeometry', '--shell', win)
            assert 'WIDTH=1280' in size() and 'HEIGHT=720' in size()
            for xy, rgb in [('10,10', (2,120,230)), ('1120,520', (194,93,7))]:
                pixel = sp.check_output(['import', '-window', 'root', '-crop', '1x1+'+xy.replace(',', '+'),
                                         '-depth', '8', 'rgb:-'], timeout=5)
                assert pixel == bytes(rgb), (xy, pixel)
            xdo('mousemove', 550, 321, 'click', 1)
            xdo('type', '--delay', 45, 'hello world')
            xdo('key', 'Return')
            xdo('mousedown', 1)
            if not drop:
                xdo('key', 'ctrl+alt+g')
                wait_for(lambda: 'WIDTH=960' in size())
                time.sleep(.6)
                xdo('mouseup', 1)
                xdo('key', 'ctrl+alt+Return')
                wait_for(lambda: 'WIDTH=1280' in size())
                time.sleep(.6)
                xdo('key', 'ctrl+alt+d')
                packets = []
                while True:
                    data = stream.read(16)
                    assert data, packets
                    msg = struct.unpack('!4i', data)
                    packets.append(msg)
                    if msg[0] == 6:
                        break
                assert (1, 550, 321, 1) in packets, packets
                assert (1, 550, 321, 0) in packets, packets
                assert sum(a == 1 and d == 1 for a,b,c,d in packets) >= 2, packets
                assert ''.join(chr(b) for a,b,c,d in packets if a == 4) == 'hello world'
                assert (3, 13, 1, 0) in packets and (3, 13, 0, 0) in packets
                assert (5, 0, 0, 0) in packets
        assert client.wait(timeout=5) == int(drop)
        (path / 'removed').unlink()
    finally:
        if client.poll() is None:
            client.kill()
            client.wait()
        xdo('mouseup', 1)


with tempfile.TemporaryDirectory() as folder, socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    sock.settimeout(8)
    sock.listen()
    for disconnect in (False, True):
        test(Path(folder), sock, disconnect)
print('PLASMA_RUST_PIXELS_INPUT_AND_DROP_PASS')

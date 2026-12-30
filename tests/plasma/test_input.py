"""Feed a fake KWin socket with activation and unrelated Wayland events."""
from pathlib import Path
from threading import Thread
import runpy
import socket
import struct

watch = runpy.run_path(str(Path(__file__).resolve().parents[2] /
                           'desktop/plasma/defaults/input.py'))['watch']


def event(obj, opcode, data):
    return struct.pack('=IHH', obj, opcode, 8 + len(data)) + data


def word(value):
    return struct.pack('=I', value)


kwin, display = socket.socketpair()
android, control = socket.socketpair()
with kwin, display, android, control:
    name = b'zwp_input_method_v1\0'
    registry = word(41) + word(len(name)) + name
    ctx = 0xff000001
    kwin.sendall(event(2, 0, registry + word(1)) + event(3, 0, word(ctx)) +
                 event(ctx, 0, b'do not forward!!') + event(3, 1, word(ctx)))
    kwin.shutdown(socket.SHUT_WR)
    watch(display, control)
    display.shutdown(socket.SHUT_WR)
    control.shutdown(socket.SHUT_WR)
    assert android.makefile('rb').read() == b'editor 1\neditor 0\n'
    assert kwin.makefile('rb').read() == (
        event(1, 1, word(2)) + event(2, 0, registry + word(1) + word(3)) +
        event(ctx, 0, b''))
    print('PLASMA_FOCUS_ONLY_PASS')

# A late commit must not go into a different editor. Exercise real Wayland
# packet framing, mixed alphabets and a multibyte character on a chunk edge.

kwin, display = socket.socketpair()
android, control = socket.socketpair(type=socket.SOCK_SEQPACKET)
with kwin, display, android, control:
    kwin.settimeout(3)
    android.settimeout(3)
    worker = Thread(target=watch, args=(display, control), daemon=True)
    worker.start()
    kwin.sendall(event(2, 0, registry + word(1)) + event(3, 0, word(ctx)) +
                 event(3, 1, word(ctx)) + event(3, 0, word(ctx)) +
                 event(ctx, 4, word(9)))
    assert android.recv(60) == b'editor 1\n'
    assert android.recv(60) == b'editor 0\n'
    assert android.recv(60) == b'editor 2\n'
    android.sendall(word(1) + b'stale')
    android.sendall(word(2) + b'z'*3999 + 'Привет 13'.encode())
    data = kwin.makefile('rb')
    for _ in range(3):
        obj, code, size = struct.unpack('=IHH', data.read(8))
        data.read(size - 8)
    for expected in [b'z'*3999, 'Привет 13'.encode()]:
        obj, code, size = struct.unpack('=IHH', data.read(8))
        assert obj == ctx and code == 1 and size % 4 == 0
        payload = data.read(size - 8)
        assert payload[:8] == word(9) + word(len(expected)+1)
        assert payload[8:] == expected + bytes(len(payload)-8-len(expected))
    kwin.shutdown(socket.SHUT_WR)
    worker.join(timeout=3)
    assert not worker.is_alive()
    print('PLASMA_UTF8_FOCUS_SWITCH_PASS')

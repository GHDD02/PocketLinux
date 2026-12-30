"""Feed a fake KWin socket with activation and unrelated Wayland events."""
from pathlib import Path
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

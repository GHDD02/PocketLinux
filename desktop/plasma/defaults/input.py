"""Notify Android when KWin activates an editable field. No panel or key grab.

Use only KWin's inherited input-method socket. No accessibility daemon, polling
or additional Debian packages. Never forward, log or persist surrounding text.
"""
import os
import socket
import struct
import sys


def request(sock, obj, opcode, payload=b''):
    sock.sendall(struct.pack('=IHH', obj, opcode, 8 + len(payload)) + payload)


def watch(display, control):
    # wl_display.get_registry(new id 2), followed by wl_registry.bind(id 3).
    request(display, 1, 1, struct.pack('=I', 2))
    bound = False
    context = None
    with display.makefile('rb') as stream:
        while header := stream.read(8):
            obj, opcode, size = struct.unpack('=IHH', header)
            if size < 8 or size % 4:
                raise ValueError('invalid Wayland event size')
            data = stream.read(size - 8)
            if len(data) != size - 8:
                break
            if obj == 1 and opcode == 0:
                raise RuntimeError('KWin rejected input method')
            if obj == 2 and opcode == 0 and not bound:
                name, length = struct.unpack_from('=II', data)
                if data[8:8+length] == b'zwp_input_method_v1\0':
                    # Keep the padded interface name and request protocol v1.
                    request(display, 2, 0, data[:-4] + struct.pack('=II', 1, 3))
                    bound = True
                    print('[plasma] input method bound', file=sys.stderr)
            elif obj == 3 and opcode == 0:  # activate
                context, = struct.unpack('=I', data)
                control.sendall(b'editor 1\n')
            elif obj == 3 and opcode == 1:  # deactivate
                old, = struct.unpack('=I', data)
                request(display, old, 0)  # zwp_input_method_context_v1.destroy
                if old == context:
                    context = None
                    control.sendall(b'editor 0\n')


if __name__ == '__main__':
    with socket.socket(fileno=int(os.environ.pop('WAYLAND_SOCKET'))) as display, \
            socket.socket(socket.AF_UNIX) as control:
        control.connect('/run/pocket/control.sock')
        watch(display, control)

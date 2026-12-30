"""Notify Android when KWin activates an editable field. No panel or key grab.

Use only KWin's inherited input-method socket. No accessibility daemon, polling
or additional Debian packages. Never forward, log or persist surrounding text.
"""
import os
import select
import socket
import struct
import sys


def request(sock, obj, opcode, payload=b''):
    sock.sendall(struct.pack('=IHH', obj, opcode, 8 + len(payload)) + payload)


def commit(display, context, serial, body):
    # The wire limit is 4 KiB per Wayland event. Split only on UTF-8 boundaries.
    while body:
        length = min(len(body), 4000)
        while length < len(body) and length > 0 and body[length] & 0xc0 == 0x80:
            length -= 1
        if not length:
            return
        text = body[:length] + b'\0'
        payload = struct.pack('=II', serial, len(text)) + text + bytes(-len(text) % 4)
        request(display, context, 1, payload)
        body = body[length:]


def watch(display, control):
    # wl_display.get_registry(new id 2), followed by wl_registry.bind(id 3).
    request(display, 1, 1, struct.pack('=I', 2))
    bound = False
    context = None
    generation = serial = 0
    while True:
        ready, _, _ = select.select([display, control], [], [])
        if display in ready:
            header = display.recv(8, socket.MSG_WAITALL)
            if not header:
                break
            obj, opcode, size = struct.unpack('=IHH', header)
            if size < 8 or size % 4:
                raise ValueError('invalid Wayland event size')
            data = display.recv(size - 8, socket.MSG_WAITALL) if size > 8 else b""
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
                generation = generation % 0xffffffff + 1
                serial = 0
                control.sendall(f'editor {generation}\n'.encode())
            elif obj == context and opcode == 4:  # commit_state
                serial, = struct.unpack('=I', data)
            elif obj == 3 and opcode == 1:  # deactivate
                old, = struct.unpack('=I', data)
                request(display, old, 0)  # zwp_input_method_context_v1.destroy
                if old == context:
                    context = None
                    control.sendall(b'editor 0\n')

        elif control in ready:
            packet = control.recv(65536)
            if not packet:
                break
            if context and len(packet) > 4 and struct.unpack_from('=I', packet)[0] == generation:
                commit(display, context, serial, packet[4:])


if __name__ == '__main__':
    fd = int(os.environ.pop('POCKETLINUX_INPUT_FD', '-1'))
    if sys.argv[1:] == ['workspace']:
        # Never pass this socket to desktop applications or D-Bus activation.
        if fd >= 0:
            try:
                os.close(fd)
            except OSError:
                pass
        os.execl('/bin/sh', 'sh', '/run/pocket/plasma/workspace')
    with socket.socket(fileno=int(os.environ.pop('WAYLAND_SOCKET'))) as display:
        try:
            channel = socket.socket(fileno=fd)
        except (ValueError, OSError):
            # A launcher may close inherited descriptors. Focus still works
            # over the one-way control protocol.
            channel = socket.socket(socket.AF_UNIX)
            channel.connect('/run/pocket/control.sock')
        with channel:
            watch(display, channel)

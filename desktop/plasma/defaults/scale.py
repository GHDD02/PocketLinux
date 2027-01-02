"""Change only the nested Plasma output, keeping the initial phone preference."""
import json
import os
import socket
import struct
import subprocess
import sys

PATH = '/run/pocket/plasma/scale.sock'


def doctor(arg):
    return subprocess.check_output(['kscreen-doctor', arg], timeout=5,
                                   env=dict(os.environ, LC_ALL='C'), text=True)


def current():
    outputs = json.loads(doctor('-j'))['outputs']
    output = next(o for o in outputs if o['name'] == 'WL-0' and o['enabled'])
    return round(output['scale'] * 120)


class Display:
    def __init__(self):
        self.phone = None

    def change(self, requested):
        if requested != 0 and not 120 <= requested <= 420:
            raise ValueError('invalid output scale')
        if self.phone is None:
            self.phone = current()
        target = requested or self.phone
        doctor(f'output.WL-0.scale.{target / 120:.6f}')
        applied = current()
        print(f'[plasma] scale requested={requested} applied={applied}', file=sys.stderr, flush=True)
        if not requested and applied == self.phone:
            self.phone = None
        return applied


def serve():
    display = Display()
    with socket.socket(socket.AF_UNIX) as server:
        try:
            os.unlink(PATH)
        except FileNotFoundError:
            pass
        server.bind(PATH)
        os.chmod(PATH, 0o600)
        server.listen(2)
        while True:
            client, _ = server.accept()
            with client:
                try:
                    client.settimeout(3)
                    request, = struct.unpack('!I', client.recv(4, socket.MSG_WAITALL))
                    client.sendall(struct.pack('!I', display.change(request)))
                except (OSError, ValueError, KeyError, StopIteration, struct.error,
                        subprocess.SubprocessError) as error:
                    print('[plasma] scale change failed', error, file=sys.stderr, flush=True)


if __name__ == '__main__':
    serve()

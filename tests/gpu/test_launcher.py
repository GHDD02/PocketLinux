"""Test launcher decisions without touching a user's session or opening a GPU."""
import contextlib
import io
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
from unittest.mock import patch

path = Path(__file__).resolve().parents[2] / 'desktop/plasma/defaults/pocket-gpu'
source = compile(path.read_text(), str(path), 'exec')
good = 'DEBIAN_GL virgl (test renderer)\nDEBIAN_DRAW_PASS 131072 pixels\n'
args = ['pocket-gpu', '/usr/bin/example', 'file with spaces', '--help']


def check(result, accelerate=False, probe_only=False):
    with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as stack:
        # Keep the actual socket mode check, with a temporary local socket.
        sock = stack.enter_context(socket.socket(socket.AF_UNIX))
        endpoint = os.path.join(tmp, 'vtest')
        sock.bind(endpoint)
        stack.enter_context(patch.object(sys, 'argv', [args[0], '--check'] if probe_only else args))
        stack.enter_context(patch.dict(os.environ, {'QT_QUICK_BACKEND': 'software', 'LANG': 'ru_RU.UTF-8'}, clear=True))
        control = stack.enter_context(patch('socket.socket'))
        real_stat = os.lstat
        stack.enter_context(patch('os.lstat', lambda p: real_stat(endpoint if p == '/run/pocket/virgl.sock' else p)))
        run = stack.enter_context(patch('subprocess.run'))
        if isinstance(result, Exception):
            run.side_effect = result
        else:
            run.return_value.stdout = result
        launch = stack.enter_context(patch('os.execvpe'))
        stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
        stack.enter_context(contextlib.redirect_stderr(io.StringIO()))
        status = 0
        try:
            exec(source, {'__name__': '__main__'})
        except SystemExit as error:
            status = error.code
        control.return_value.__enter__.return_value.sendall.assert_called_once_with(b'virgl\n')
        run.assert_called_once()
        assert run.call_args.kwargs['timeout'] <= 12
        if probe_only:
            launch.assert_not_called()
            assert status == (0 if accelerate else 1)
            return
        assert status == 0
        launch.assert_called_once()
        program, argv, env = launch.call_args.args
        assert program == args[1] and argv == args[1:]
        if accelerate:
            assert env['GALLIUM_DRIVER'] == 'virpipe' and 'QT_QUICK_BACKEND' not in env
            assert env['allow_rgb10_configs'] == 'false'
            assert env['LANG'] == os.environ['LANG']
        else:
            assert env == dict(os.environ)


for only in (False, True):
    check(good, True, only)
    for problem in (good.replace('test renderer', 'Android Emulator OpenGL ES Translator'),
                    good.replace('test renderer', 'SwiftShader'), 'no pixels',
                    subprocess.TimeoutExpired('draw', 12), subprocess.CalledProcessError(1, 'draw'),
                    OSError('unavailable')):
        check(problem, False, only)
print('GPU_LAUNCHER_POLICY_PASS')

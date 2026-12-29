"""Loopback-only download fixture. Break the first response to exercise Range."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import sys

archive = Path(sys.argv[1])
size = archive.stat().st_size


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != '/root.tar.zst':
            self.send_error(404)
            return
        header = self.headers.get('Range')
        match = re.fullmatch(r'bytes=(\d+)-', header or '')
        start = int(match[1]) if match else 0
        if start >= size:
            self.send_error(416)
            return
        self.send_response(206 if start else 200)
        self.send_header('Content-Length', str(size - start))
        if start:
            print('RESUME', start, flush=True)
            self.send_header('Content-Range', f'bytes {start}-{size-1}/{size}')
        self.end_headers()
        with archive.open('rb') as f:
            f.seek(start)
            end = size if start else 8 * 1024 * 1024
            while f.tell() < end:
                self.wfile.write(f.read(256 * 1024))
        print('DELIVERED' if start else 'CUT', end, flush=True)


ThreadingHTTPServer(('127.0.0.1', 17891), Handler).serve_forever()

from __future__ import annotations
import argparse, functools, http.server, os, pathlib, tempfile, urllib.parse

HOST_FILE = pathlib.Path(__file__).with_name('svg_live_host.html')

class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    # On Windows SO_REUSEADDR allows a second process to bind a live port, which
    # left stale bridges serving an old editor page. Fail fast instead.
    allow_reuse_address = os.name != 'nt'

class Handler(http.server.SimpleHTTPRequestHandler):
    def send_bytes(self, status, content_type, data, extra_headers=None):
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', str(len(data)))
        for name, value in (extra_headers or {}).items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/api/svg':
            path = pathlib.Path(urllib.parse.parse_qs(parsed.query).get('file', [''])[0])
            try:
                self.send_bytes(200, 'image/svg+xml', path.read_bytes())
            except OSError:
                self.send_error(404)
            return
        if parsed.path in ('/rona-live.html', '/rona-live'):
            try:
                # Always serve the current host page from tools/ rather than a copy.
                self.send_bytes(200, 'text/html; charset=utf-8', HOST_FILE.read_bytes())
            except OSError:
                self.send_error(500)
            return
        super().do_GET()

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/api/svg':
            path = pathlib.Path(urllib.parse.parse_qs(parsed.query).get('file', [''])[0])
            length = int(self.headers.get('Content-Length', '0'))
            data = self.rfile.read(length)
            try:
                path.parent.mkdir(parents=True, exist_ok=True)
                # Write atomically so RONA's file watcher never reads a half-written SVG.
                fd, tmp_name = tempfile.mkstemp(prefix=path.name + '.', suffix='.tmp', dir=str(path.parent))
                try:
                    with os.fdopen(fd, 'wb') as tmp:
                        tmp.write(data)
                    os.replace(tmp_name, path)
                except OSError:
                    try:
                        os.unlink(tmp_name)
                    except OSError:
                        pass
                    raise
                self.send_response(204)
                self.send_header('Cache-Control', 'no-store')
                self.end_headers()
            except OSError:
                self.send_error(500)
            return
        self.send_error(404)

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--port', type=int, default=18400)
parser.add_argument('--file', required=True)
args = parser.parse_args()
root = pathlib.Path(args.root)
if not (root / 'Editor.js').exists():
    raise SystemExit(f'SVG-Edit build not found at {root}')
Handler.directory = str(root)
print(f'RONA live SVG editor: http://127.0.0.1:{args.port}/rona-live.html?file={urllib.parse.quote(args.file)}', flush=True)
handler = functools.partial(Handler, directory=str(root))
Server(('127.0.0.1', args.port), handler).serve_forever()

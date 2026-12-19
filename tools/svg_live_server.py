from __future__ import annotations
import argparse, functools, http.server, pathlib, urllib.parse

class Handler(http.server.SimpleHTTPRequestHandler):
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/api/svg':
            path = pathlib.Path(urllib.parse.parse_qs(parsed.query).get('file', [''])[0])
            try:
                data = path.read_bytes()
                self.send_response(200); self.send_header('Content-Type','image/svg+xml'); self.end_headers(); self.wfile.write(data)
            except OSError:
                self.send_error(404)
            return
        super().do_GET()

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == '/api/svg':
            path = pathlib.Path(urllib.parse.parse_qs(parsed.query).get('file', [''])[0])
            length = int(self.headers.get('Content-Length', '0'))
            data = self.rfile.read(length)
            try:
                path.parent.mkdir(parents=True, exist_ok=True); path.write_bytes(data)
                self.send_response(204); self.end_headers()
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
(root / 'rona-live.html').write_text(pathlib.Path(__file__).with_name('svg_live_host.html').read_text(encoding='utf-8'), encoding='utf-8')
Handler.directory = str(root)
print(f'RONA live SVG editor: http://127.0.0.1:{args.port}/rona-live.html?file={urllib.parse.quote(args.file)}')
handler = functools.partial(Handler, directory=str(root))
http.server.ThreadingHTTPServer(('127.0.0.1', args.port), handler).serve_forever()

"""Look at the setup page without a camera: python test/companion/setup_preview.py

Serves the page with a pretend board (fake_board.js) in place of Web Serial.
Choose the board with ?board=empty (default), new, set-up, old-layout, faulty,
stuck, loose, otg or none. The networks are Lab ("correct horse") and Cafe (open).
"""
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PAGE = "/companion/src/cambot/static/setup/"


class Handler(SimpleHTTPRequestHandler):
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map, ".js": "text/javascript"}

    def __init__(self, *args):
        super().__init__(*args, directory=str(ROOT))

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def do_GET(self):
        path = self.path.partition("?")[0]
        if path == "/":
            self.send_response(302)
            self.send_header("Location", PAGE + self.path[1:])
            return self.end_headers()
        if path != PAGE:
            return super().do_GET()
        page = (ROOT / PAGE[1:] / "index.html").read_text().replace(
            '<script type="module" src="page.js">',
            '<script type="module" src="/test/companion/setup_preview.js"></script>\n  <script type="module" src="page.js">')
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.end_headers()
        return self.wfile.write(page.encode())


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8790
    print(f"http://127.0.0.1:{port}/?board=empty", flush=True)
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()

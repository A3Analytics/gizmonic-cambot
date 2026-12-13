"""Local web server: the UI bundle, companion routes, and the camera proxy.

Routes
  GET  /, /static/*                 UI bundle
  GET  /api/app                     version and whether mDNS discovery works
  GET  /api/cameras                 saved cameras with online state; a camera
                                    that does not answer is looked up again
                                    by mDNS in the background (relocate.py)
  POST /api/cameras                 add a camera: {"host", "password"}
  DELETE /api/cameras/<id>          forget a camera and its token
  GET  /api/discover                cameras advertising _cambot._tcp
  *    /cam/<id>/api/v1/..., /mcp   forwarded to the camera with its token

The UI calls camera routes as `<base>/api/v1/...`, where base is `/cam/<id>`
here and empty when the camera serves the same bundle (requirement A-14).

The server listens on 127.0.0.1 only. It holds camera tokens, so it refuses
requests whose Host is not this server (DNS rebinding) and API requests
without the X-Cambot-Client header (a page on another site cannot add that
header without a CORS preflight, which this server never approves).
"""

from __future__ import annotations

import json
import mimetypes
import re
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from importlib import resources
from urllib.parse import urlsplit

from cambot import __version__, camera, discovery
from cambot.relocate import Relocator
from cambot.store import Camera, CameraStore, mdns_name, normalize_host, now_iso, valid_camera_id

CLIENT_HEADER = "X-Cambot-Client"
MAX_BODY = 256 * 1024
_CAM_ROUTE = re.compile(r"^/cam/([A-Za-z0-9_-]{1,64})(/.*)$")
_STATIC_NAME = re.compile(r"^[A-Za-z0-9_.-]+$")


def camera_path_allowed(path: str) -> bool:
    if ".." in path or "%" in path or "\\" in path or "//" in path:
        return False
    return path.startswith("/api/v1/") or path == "/mcp"


class CompanionServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, port: int, store: CameraStore) -> None:
        self.store = store
        self.relocator = Relocator(store)
        self.no_tokens: set[str] = set()  # cameras whose firmware predates tokens
        super().__init__(("127.0.0.1", port), Handler)

    @property
    def allowed_hosts(self) -> set[str]:
        port = self.server_address[1]
        return {f"127.0.0.1:{port}", f"localhost:{port}"}


class Handler(BaseHTTPRequestHandler):
    server: CompanionServer
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt: str, *args) -> None:  # keep the terminal quiet
        pass

    # ---- helpers -------------------------------------------------------
    def _send(self, status: int, body: bytes, content_type: str, extra: dict | None = None) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _json(self, status: int, data) -> None:
        self._send(status, json.dumps(data).encode(), "application/json")

    def _error(self, status: int, message: str) -> None:
        self._json(status, {"error": message})

    def _body(self) -> bytes | None:
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            return None
        if length < 0 or length > MAX_BODY:
            return None
        return self.rfile.read(length) if length else b""

    def _guard(self, api: bool) -> bool:
        if self.headers.get("Host", "") not in self.server.allowed_hosts:
            self._error(403, "Open the companion at http://127.0.0.1 or http://localhost.")
            return False
        origin = self.headers.get("Origin")
        if origin and urlsplit(origin).netloc not in self.server.allowed_hosts:
            self._error(403, "Requests from other sites are not allowed.")
            return False
        if api and self.headers.get(CLIENT_HEADER) != "1":
            self._error(403, "Missing client header.")
            return False
        return True

    # ---- dispatch ------------------------------------------------------
    def do_GET(self) -> None:
        self._dispatch("GET")

    def do_POST(self) -> None:
        self._dispatch("POST")

    def do_PUT(self) -> None:
        self._dispatch("PUT")

    def do_DELETE(self) -> None:
        self._dispatch("DELETE")

    def _dispatch(self, method: str) -> None:
        parts = urlsplit(self.path)
        path = parts.path
        api = path.startswith("/api/") or path.startswith("/cam/")
        if not self._guard(api):
            return
        m = _CAM_ROUTE.match(path)
        if m:
            return self._proxy(method, m.group(1), m.group(2), parts.query)
        if method == "GET" and (path == "/" or path.startswith("/static/")):
            return self._static("index.html" if path == "/" else path[len("/static/"):])
        if path == "/api/app" and method == "GET":
            return self._json(200, {"version": __version__, "discovery": discovery.available()})
        if path == "/api/cameras" and method == "GET":
            return self._list_cameras()
        if path == "/api/cameras" and method == "POST":
            return self._add_camera()
        if path.startswith("/api/cameras/") and method == "DELETE":
            camera_id = path[len("/api/cameras/"):]
            if not valid_camera_id(camera_id) or not self.server.store.remove(camera_id):
                return self._error(404, "No such camera.")
            return self._json(200, {"ok": True})
        if path == "/api/discover" and method == "GET":
            return self._discover()
        self._error(404, "Not found.")

    # ---- routes --------------------------------------------------------
    def _static(self, name: str) -> None:
        if not _STATIC_NAME.match(name):
            return self._error(404, "Not found.")
        try:
            data = resources.files("cambot").joinpath("static", name).read_bytes()
        except (FileNotFoundError, IsADirectoryError, OSError):
            return self._error(404, "Not found.")
        ctype = mimetypes.guess_type(name)[0] or "application/octet-stream"
        if ctype.startswith("text/") or ctype in ("application/javascript",):
            ctype += "; charset=utf-8"
        extra = {}
        if name == "index.html":
            extra["Content-Security-Policy"] = (
                "default-src 'self'; img-src 'self' blob:; style-src 'self'; "
                "script-src 'self'; connect-src 'self'; frame-ancestors 'none'"
            )
        self._send(200, data, ctype, extra)

    def _list_cameras(self) -> None:
        cams = self.server.store.list()

        def state(cam: Camera) -> dict:
            try:
                info = camera.ping(cam.host, timeout=1.5)
                online, fw = info.get("id") == cam.id, str(info.get("fw", ""))
            except camera.CameraError:
                online, fw = False, ""
            if not online:
                # Maybe the router gave it a new address; look in the background.
                self.server.relocator.request(cam.id)
            return {"id": cam.id, "name": cam.name, "host": cam.host, "online": online, "fw": fw,
                    "searching": not online and self.server.relocator.searching(cam.id)}

        with ThreadPoolExecutor(max_workers=8) as pool:
            out = list(pool.map(state, cams))
        self._json(200, {"cameras": out})

    def _add_camera(self) -> None:
        raw = self._body()
        try:
            data = json.loads(raw or b"")
        except ValueError:
            data = None
        if not isinstance(data, dict):
            return self._error(400, "Send JSON with host and password.")
        try:
            host = normalize_host(str(data.get("host", "")))
        except ValueError as exc:
            return self._error(400, str(exc))
        password = str(data.get("password", ""))
        if not password:
            return self._error(400, "Enter the camera password.")
        try:
            info = camera.ping(host)
            credential = self._login(host, password)
        except camera.CameraError as exc:
            status = {401: 400, 429: 429, 409: 409}.get(exc.status, 502)
            return self._error(status, str(exc))
        camera_id = str(info["id"])
        if not valid_camera_id(camera_id):
            return self._error(502, "The camera sent an id this app cannot use.")
        existing = self.server.store.get(camera_id)
        old = self.server.store.token(camera_id) if existing else ""
        cam = Camera(
            id=camera_id,
            host=host,
            name=str(data.get("name") or (existing.name if existing else camera_id))[:64],
            added=existing.added if existing else now_iso(),
            mdns=mdns_name(camera_id),
        )
        self.server.store.save(cam, credential)
        if old and old != credential and camera.is_token(old):
            try:  # the token this computer had before; keep the camera's list short
                camera.revoke_current_token(host, old)
            except camera.CameraError:
                pass
        self._json(200, {"id": cam.id, "name": cam.name, "host": cam.host, "online": True,
                         "fw": str(info.get("fw", ""))})

    @staticmethod
    def _login(host: str, password: str) -> str:
        """Exchange the camera password for a named token (X-1). Firmware
        from before tokens gets the password itself, checked as before."""
        try:
            return camera.create_token(host, password)
        except camera.NoTokens:
            camera.check_token(host, password)
            return password

    def _credential(self, cam: Camera) -> str:
        """The saved token. A password saved by an older companion is swapped
        for a token the first time it is used, and the token saved instead."""
        saved = self.server.store.token(cam.id)
        if not saved or camera.is_token(saved) or cam.id in self.server.no_tokens:
            return saved
        try:
            token = camera.create_token(cam.host, saved)
        except camera.NoTokens:
            self.server.no_tokens.add(cam.id)
            return saved
        except camera.CameraError:
            return saved  # try again on a later request
        self.server.store.set_token(cam.id, token, saved)
        return token

    def _discover(self) -> None:
        if not discovery.available():
            return self._json(200, {"available": False, "cameras": []})
        try:
            found = discovery.browse()
        except OSError as exc:
            return self._json(200, {"available": True, "cameras": [], "error": str(exc)})
        saved = {c.id for c in self.server.store.list()}
        for item in found:
            item["saved"] = item.get("id") in saved
        self._json(200, {"available": True, "cameras": found})

    def _proxy(self, method: str, camera_id: str, path: str, query: str) -> None:
        if method not in ("GET", "POST", "PUT"):
            return self._error(405, "Method not allowed.")
        if not camera_path_allowed(path):
            return self._error(404, "Not a camera API path.")
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        body = None
        if method != "GET":
            body = self._body()
            if body is None:
                return self._error(413, "Request too large.")
        target = path + ("?" + query if query else "")
        try:
            resp = camera.request(
                cam.host,
                target,
                token=self._credential(cam),
                method=method,
                body=body,
                content_type=self.headers.get("Content-Type", "") if body is not None else "",
                timeout=30.0 if path == "/mcp" else 8.0,
            )
        except camera.CameraError as exc:
            if exc.status == 502:
                self.server.relocator.request(camera_id)
            return self._error(exc.status, str(exc))
        headers = dict(resp.headers)
        ctype = headers.pop("Content-Type", "application/octet-stream")
        self._send(resp.status, resp.body, ctype, headers)


def make_server(port: int = 8766, store: CameraStore | None = None) -> CompanionServer:
    return CompanionServer(port, store or CameraStore())

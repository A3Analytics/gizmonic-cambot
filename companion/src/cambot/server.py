"""Local web server: the UI bundle, companion routes, and the camera proxy.

Routes
  GET  /, /static/*                 UI bundle
  GET  /setup/*                     the browser setup page (S-11): flashing and
                                    Wi-Fi over USB, from static/setup/
  GET  /api/app                     version and whether mDNS discovery works
  GET  /api/cameras                 saved cameras with online state; a camera
                                    that does not answer is looked up again
                                    by mDNS in the background (relocate.py)
  POST /api/cameras                 add a camera: {"host", "password"}
  POST /api/cameras/setup           set up a new camera: {"host", "password",
                                    "code"} or {"host", "password", "boot": true};
                                    with "reset": true and a BOOT press, also
                                    replace the password of a set-up camera
  POST /api/cameras/<id>/details    after setup: {"name", "tz"}
  POST /api/cameras/<id>/mcp-token  {"password", "name"}: a new camera token
                                    for another app, returned once and not
                                    saved here (C-6)
  GET  /api/cameras/<id>/tokens     the apps and computers with a token on the
                                    camera: names and dates, never values (X-1)
  DELETE /api/cameras/<id>/tokens/<n>  revoke one, but not this computer's own
  DELETE /api/cameras/<id>          forget a camera, its token and its history
  GET  /api/discover                cameras advertising _cambot._tcp
  GET  /api/probe?host=             whether a camera answers there: its id, and
                                    if it has a password and is saved here
  GET  /api/cameras/<id>/timeline?from=&to=
                                    history between two Unix times: recorded
                                    minutes, index records, sync state (A-9, A-12)
  POST /api/cameras/<id>/sync       run a history sync pass soon
  GET  /api/cameras/<id>/frame?t=   the recorded frame nearest a Unix time
  POST /api/cameras/<id>/clip       {"from", "to", "download"}: a short-lived
                                    /clip/<ticket> URL for an <img> or a link
  GET  /clip/<ticket>               the clip, played (multipart) or downloaded
  *    /cam/<id>/api/v1/..., /mcp   forwarded to the camera with its token

The UI calls camera routes as `<base>/api/v1/...`, where base is `/cam/<id>`
here and empty when the camera serves the same bundle (requirement A-14).

The server listens on 127.0.0.1 only. It holds camera tokens, so it refuses
requests whose Host is not this server (DNS rebinding) and API requests
without the X-Cambot-Client header (a page on another site cannot add that
header without a CORS preflight, which this server never approves).
"""

from __future__ import annotations

import http.client
import json
import mimetypes
import re
import secrets
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from importlib import resources
from urllib.parse import parse_qs, urlsplit

from cambot import __version__, camera, discovery
from cambot.history import History, iso
from cambot.relocate import Relocator
from cambot.sync import Syncer
from cambot.store import Camera, CameraStore, mdns_name, normalize_host, now_iso, valid_camera_id

CLIENT_HEADER = "X-Cambot-Client"
MAX_BODY = 256 * 1024
_CAM_ROUTE = re.compile(r"^/cam/([A-Za-z0-9_-]{1,64})(/.*)$")
_STATIC_NAME = re.compile(r"^(setup/|setup/vendor/|setup/firmware/)?[A-Za-z0-9_-][A-Za-z0-9_.-]*$")
# Windows can map .js to text/plain in its registry, and browsers refuse that.
_TYPES = {".js": "text/javascript", ".css": "text/css", ".html": "text/html", ".json": "application/json",
          ".bin": "application/octet-stream"}
_DETAILS_ROUTE = re.compile(r"^/api/cameras/([A-Za-z0-9_-]{1,64})/details$")
_MCP_TOKEN_ROUTE = re.compile(r"^/api/cameras/([A-Za-z0-9_-]{1,64})/mcp-token$")
_TOKENS_ROUTE = re.compile(r"^/api/cameras/([A-Za-z0-9_-]{1,64})/tokens(?:/([0-9]{1,10}))?$")
_TZ = re.compile(r"^(UTC|[A-Za-z][A-Za-z0-9_+-]{0,30}(/[A-Za-z0-9_+-]{1,30}){1,2})$")
_NAME = re.compile(r"^[^\x00-\x1f\x7f]{1,64}$")
_HISTORY_ROUTE = re.compile(r"^/api/cameras/([A-Za-z0-9_-]{1,64})/(timeline|sync|frame|clip)$")
_CLIP_ROUTE = re.compile(r"^/clip/([A-Za-z0-9_-]{20,64})$")
MAX_TIMELINE_S = 8 * 86400   # one request covers at most this much history
MAX_CLIP_S = 10 * 60         # the camera streams a clip on its only HTTP task
CLIP_TICKET_S = 120.0
CLIP_BOUNDARY = "cambotframe"
# Camera errors the UI can act on keep their status; anything else is 502.
_PASS_STATUS = {401: 400, 400: 400, 403: 403, 409: 409, 429: 429}


def camera_path_allowed(path: str) -> bool:
    if ".." in path or "%" in path or "\\" in path or "//" in path:
        return False
    return path.startswith("/api/v1/") or path == "/mcp"


class CompanionServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, port: int, store: CameraStore, history: History | None = None,
                 sync: bool = False) -> None:
        self.store = store
        self.relocator = Relocator(store)
        self.history = history or History(store.root / "history.sqlite")
        self.syncer = Syncer(store, self.history)
        self.clip_tickets: dict[str, dict] = {}
        self.camera_locks: dict[str, threading.Lock] = {}
        self.camera_busy: dict[str, str] = {}   # camera id -> "frame" or "clip" while the lock is held
        self._locks_lock = threading.Lock()
        super().__init__(("127.0.0.1", port), Handler)
        if sync:
            self.syncer.start()

    def camera_lock(self, camera_id: str) -> threading.Lock:
        """One recorded-video request (frame or clip) per camera at a time:
        both scan the card on the camera's only HTTP task."""
        with self._locks_lock:
            return self.camera_locks.setdefault(camera_id, threading.Lock())

    def busy_with(self, camera_id: str) -> str:
        """"frame" or "clip" while this companion holds the camera for one,
        else "". The live view gives way meanwhile (see _proxy)."""
        lock = self.camera_locks.get(camera_id)
        return self.camera_busy.get(camera_id, "") if lock and lock.locked() else ""

    def server_close(self) -> None:
        self.syncer.stop()
        super().server_close()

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

    def _error(self, status: int, message: str, code: str = "") -> None:
        self._json(status, {"error": message, "code": code} if code else {"error": message})

    def _camera_error(self, exc: camera.CameraError) -> None:
        self._error(_PASS_STATUS.get(exc.status, 502), str(exc), exc.code)

    def _json_body(self) -> dict | None:
        raw = self._body()
        try:
            data = json.loads(raw or b"")
        except ValueError:
            return None
        return data if isinstance(data, dict) else None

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
        c = _CLIP_ROUTE.match(path)
        if c and method == "GET":
            return self._clip_stream(c.group(1))
        m = _CAM_ROUTE.match(path)
        if m:
            return self._proxy(method, m.group(1), m.group(2), parts.query)
        if method == "GET" and (path == "/" or (path.startswith("/static/") and path.count("/") == 2)):
            return self._static("index.html" if path == "/" else path[len("/static/"):])
        if method == "GET" and path == "/setup":
            return self._send(302, b"", "text/plain", {"Location": "/setup/"})
        if method == "GET" and path.startswith("/setup/"):
            return self._static(path[1:] + ("index.html" if path == "/setup/" else ""))
        if path == "/api/app" and method == "GET":
            return self._json(200, {"version": __version__, "discovery": discovery.available()})
        if path == "/api/cameras" and method == "GET":
            return self._list_cameras()
        if path == "/api/cameras" and method == "POST":
            return self._add_camera()
        if path == "/api/cameras/setup" and method == "POST":
            return self._setup_camera()
        d = _DETAILS_ROUTE.match(path)
        if d and method == "POST":
            return self._camera_details(d.group(1))
        t = _MCP_TOKEN_ROUTE.match(path)
        if t and method == "POST":
            return self._mcp_token(t.group(1))
        k = _TOKENS_ROUTE.match(path)
        if k and (method, k.group(2) is None) in (("GET", True), ("DELETE", False)):
            return self._tokens(k.group(1), k.group(2))
        h = _HISTORY_ROUTE.match(path)
        if h:
            route = (method, h.group(2))
            query = parse_qs(parts.query)
            if route == ("GET", "timeline"):
                return self._timeline(h.group(1), query)
            if route == ("POST", "sync"):
                return self._sync_now(h.group(1))
            if route == ("GET", "frame"):
                return self._frame_at(h.group(1), query)
            if route == ("POST", "clip"):
                return self._clip_ticket(h.group(1))
            return self._error(405, "Method not allowed.")
        if path.startswith("/api/cameras/") and method == "DELETE":
            camera_id = path[len("/api/cameras/"):]
            if not valid_camera_id(camera_id) or not self.server.store.remove(camera_id):
                return self._error(404, "No such camera.")
            self.server.history.forget(camera_id)
            return self._json(200, {"ok": True})
        if path == "/api/discover" and method == "GET":
            return self._discover()
        if path == "/api/probe" and method == "GET":
            return self._probe(parse_qs(parts.query))
        self._error(404, "Not found.")

    # ---- routes --------------------------------------------------------
    def _static(self, name: str) -> None:
        if not _STATIC_NAME.match(name):
            return self._error(404, "Not found.")
        try:
            data = resources.files("cambot").joinpath("static", name).read_bytes()
        except (FileNotFoundError, IsADirectoryError, OSError):
            return self._error(404, "Not found.")
        ctype = _TYPES.get(name[name.rfind("."):]) or mimetypes.guess_type(name)[0] or "application/octet-stream"
        if ctype.startswith("text/"):
            ctype += "; charset=utf-8"
        extra = {}
        if name.endswith("index.html"):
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
        data = self._json_body()
        if data is None:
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
            credential = camera.create_token(host, password)
        except camera.CameraError as exc:
            return self._camera_error(exc)
        self._save_camera(host, str(info["id"]), credential, str(info.get("fw", "")), data.get("name"))

    def _setup_camera(self) -> None:
        """First-run setup (A-5): set the admin password with the setup code
        or a BOOT press, and keep the token the camera returns. With
        `"reset": true` and a BOOT press it also replaces the password of a
        camera that is already set up (a forgotten password); the camera then
        revokes every token, this computer's included, and this computer keeps
        the new one. The password and code are only passed on to the camera;
        they are never saved or put in a message."""
        data = self._json_body()
        if data is None:
            return self._error(400, "Send JSON with host, password and code.")
        try:
            host = normalize_host(str(data.get("host", "")))
        except ValueError as exc:
            return self._error(400, str(exc))
        password = str(data.get("password", ""))
        problem = camera.password_problem(password)
        if problem:
            return self._error(400, problem, "password")
        reset = data.get("reset") is True
        if reset and data.get("boot") is not True:
            return self._error(400, "Resetting a camera's password needs the BOOT button.", "code_format")
        code: str | None = None
        if data.get("boot") is not True:
            try:
                code = camera.parse_setup_code(str(data.get("code", "")))
            except ValueError as exc:
                return self._error(400, str(exc), "code_format")
        try:
            info = camera.ping(host)
            if camera.is_configured(host) is True and not reset:
                # The camera would take a BOOT press and replace the password,
                # revoking every token. That is a reset, which the user asks
                # for explicitly ("reset": true), never a side effect of setup.
                return self._error(
                    409, "This camera is already set up. Add it with its admin password, "
                    "or reset the password with the BOOT button.", "configured")
            camera_id, token = camera.setup(host, password, code)
        except camera.CameraError as exc:
            return self._camera_error(exc)
        if camera_id and camera_id != str(info["id"]):
            return self._error(502, "The camera answered setup with a different id.")
        self._save_camera(host, str(info["id"]), token, str(info.get("fw", "")), None, setup=True)

    def _save_camera(self, host: str, camera_id: str, credential: str, fw: str,
                     name, setup: bool = False) -> None:
        if not valid_camera_id(camera_id):
            return self._error(502, "The camera sent an id this app cannot use.")
        existing = self.server.store.get(camera_id)
        old = self.server.store.token(camera_id) if existing else ""
        cam = Camera(
            id=camera_id,
            host=host,
            name=str(name or (existing.name if existing else camera_id))[:64],
            added=existing.added if existing else now_iso(),
            mdns=mdns_name(camera_id),
        )
        self.server.store.save(cam, credential)
        if old and old != credential and camera.is_token(old) and not setup:
            try:  # the token this computer had before; keep the camera's list short
                camera.revoke_current_token(host, old)
            except camera.CameraError:
                pass
        out = {"id": cam.id, "name": cam.name, "host": cam.host, "online": True, "fw": fw}
        if setup:
            out["setup"] = True
        self._json(200, out)

    def _camera_details(self, camera_id: str) -> None:
        """Name and time zone after setup. The name is kept here; both go to
        the camera once its firmware has the settings API (P-1)."""
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        data = self._json_body()
        if data is None:
            return self._error(400, "Send JSON with name and tz.")
        name = str(data.get("name", "")).strip()
        tz = str(data.get("tz", "")).strip()
        if name and not _NAME.match(name):
            return self._error(400, "Use a name of 1 to 64 characters.", "name")
        if tz and not _TZ.match(tz):
            return self._error(400, "Use an IANA time zone such as Europe/London or America/New_York.", "tz")
        if name:
            self.server.store.rename(camera_id, name)
        values = {k: v for k, v in (("name", name), ("tz", tz)) if v}
        result, message = "unchanged", ""
        if values:
            try:
                saved = camera.write_settings(cam.host, self._credential(cam), values)
                result = "saved" if saved else "later"
            except camera.CameraError as exc:
                result, message = "error", str(exc)
        self._json(200, {"id": camera_id, "name": name or cam.name, "tz": tz, "camera": result,
                         "message": message})

    def _mcp_token(self, camera_id: str) -> None:
        """Make a token for an AI app (C-6). The password goes to the camera
        only; the token goes to the page only. This computer's own token is
        not handed out, so each app can be revoked by itself."""
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        data = self._json_body()
        if data is None:
            return self._error(400, "Send JSON with password and name.")
        password = str(data.get("password", ""))
        name = str(data.get("name", "")).strip()
        if not password:
            return self._error(400, "Enter the camera password.", "password")
        if not camera.token_name_ok(name):
            return self._error(400, "Give the connection a name of 1 to 31 plain letters, digits or "
                                    "punctuation, without quotes or backslashes.", "name")
        # The name outlives a change of address; use it where it works.
        stable = cam.host == cam.mdns or camera.mdns_answers(cam.mdns, cam.id)
        try:
            # Never send the password to another device that took the address.
            if camera.ping(cam.host).get("id") != cam.id:
                return self._error(502, "Another device answers at this camera's address. Try again in a minute.")
            token = camera.create_token(cam.host, password, name)
        except camera.CameraError as exc:
            return self._camera_error(exc)
        host = cam.mdns if stable else cam.host
        self._json(200, {"id": cam.id, "url": f"http://{host}/mcp", "token": token, "stable": stable})

    def _tokens(self, camera_id: str, token_id: str | None) -> None:
        """List the camera's tokens, or revoke one (X-1). This computer's own
        is refused: revoking it would sign the app out of the camera."""
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        token = self._credential(cam)
        try:
            tokens = camera.list_tokens(cam.host, token)
            if token_id is None:
                return self._json(200, {"tokens": tokens})
            if any(t["current"] and t["id"] == int(token_id) for t in tokens):
                return self._error(409, "That is this computer's own connection. Use Forget to remove the camera "
                                        "from this computer.", "current")
            camera.revoke_token(cam.host, token, int(token_id))
        except camera.CameraError as exc:
            return self._camera_error(exc)
        self._json(200, {"ok": True})

    def _credential(self, cam: Camera) -> str:
        """The saved token. A password saved by an older companion is swapped
        for a token (by logging in with it) the first time it is used, and the
        token saved instead. The camera never takes a password as a Bearer value."""
        saved = self.server.store.token(cam.id)
        if not saved or camera.is_token(saved):
            return saved
        try:
            token = camera.create_token(cam.host, saved)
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
        # Cameras whose TXT record does not say: ask /health (no password).
        unknown = [item for item in found if item.get("configured") is None]
        if unknown:
            with ThreadPoolExecutor(max_workers=8) as pool:
                states = pool.map(lambda item: camera.is_configured(item["host"], timeout=1.5), unknown)
                for item, value in zip(unknown, states):
                    item["configured"] = value
        self._json(200, {"available": True, "cameras": found})

    def _probe(self, query: dict) -> None:
        """After Wi-Fi setup: can this computer reach the camera, and does it
        still need a password? Asks the camera only for public facts."""
        try:
            host = normalize_host(query.get("host", [""])[0])
        except ValueError as exc:
            return self._error(400, str(exc))
        try:
            camera_id = str(camera.ping(host)["id"])
            configured = camera.is_configured(host)
        except camera.CameraError as exc:
            return self._camera_error(exc)
        self._json(200, {"id": camera_id, "host": host, "configured": configured,
                         "saved": valid_camera_id(camera_id) and self.server.store.get(camera_id) is not None})

    # ---- history and timeline (A-9, A-12) --------------------------------
    @staticmethod
    def _number(query: dict, key: str) -> float | None:
        try:
            value = float(query.get(key, [""])[0])
        except ValueError:
            return None
        return value if value == value and abs(value) < 1e11 else None  # not NaN, sane range

    def _timeline(self, camera_id: str, query: dict) -> None:
        if self.server.store.get(camera_id) is None:
            return self._error(404, "No such camera.")
        start, end = self._number(query, "from"), self._number(query, "to")
        if start is None or end is None or end <= start:
            return self._error(400, "Give from and to as Unix seconds, from before to.")
        if end - start > MAX_TIMELINE_S:
            return self._error(400, "Ask for at most 8 days at a time.")
        history = self.server.history
        records, thinned = history.records(camera_id, start, end)
        sync = history.sync_state(camera_id)
        self._json(200, {
            "from": start,
            "to": end,
            "now": time.time(),
            "minutes": history.minutes(camera_id, start, end),
            "records": records,
            "thinned": thinned,
            "history": history.counts(camera_id),
            "sync": {
                "running": self.server.syncer.busy(camera_id),
                "last_ok": sync["last_ok"],
                "last_try": sync["last_try"],
                "error": sync["last_error"],
                "online": sync["online"],
                "time_synced": sync["time_synced"],
                "indexing": sync["indexing"],
                "watch": sync["watch"],
                "recording": sync["recording"],
                "hours_kept": sync["hours_kept"],
                "face_mask": sync["face_mask"],
                "motion_api": sync["motion_api"],
                "caught_up": sync["backfill_done"],
            },
        })

    def _sync_now(self, camera_id: str) -> None:
        if self.server.store.get(camera_id) is None:
            return self._error(404, "No such camera.")
        self._json(200, {"queued": self.server.syncer.nudge(camera_id)})

    def _frame_at(self, camera_id: str, query: dict) -> None:
        """The recorded frame nearest a time (within 60 s). The camera answers
        slow requests one by one, so only one runs per camera; a second waits
        briefly, then gives up."""
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        when = self._number(query, "t")
        if when is None:
            return self._error(400, "Give t as Unix seconds.")
        lock = self.server.camera_lock(camera_id)
        if not lock.acquire(timeout=2.0):
            return self._error(409, "The camera is still busy with the last picture or clip.", "busy")
        self.server.camera_busy[camera_id] = "frame"
        try:
            resp = camera.request(cam.host, f"/api/v1/frame/{iso(when)}", token=self._credential(cam),
                                  timeout=30.0)
        except camera.CameraError as exc:
            return self._error(502, str(exc))
        finally:
            lock.release()
        if resp.status == 404:
            return self._error(404, "The camera has no picture near that time.", "no_frame")
        if resp.status == 401:
            return self._error(401, "The camera no longer accepts this computer's token.")
        if resp.status == 503 and resp.headers.get("X-Cambot-Privacy") == "dropped":
            return self._error(502, "The camera could not mask faces in that picture, so it was not sent. Try again.",
                               "not_masked")
        if resp.status == 503:
            return self._error(502, "The camera could not read that picture from its SD card. Try again.",
                               "card_failed")
        if resp.status != 200 or not resp.body.startswith(b"\xff\xd8"):
            return self._error(502, f"The camera answered HTTP {resp.status} for that picture.")
        extra = {k: resp.headers[k] for k in ("X-Cambot-Privacy", "X-Cambot-Time") if k in resp.headers}
        self._send(200, resp.body, "image/jpeg", extra)

    def _clip_ticket(self, camera_id: str) -> None:
        cam = self.server.store.get(camera_id)
        if cam is None:
            return self._error(404, "No such camera.")
        data = self._json_body()
        if data is None:
            return self._error(400, "Send JSON with from and to.")
        try:
            start, end = float(data.get("from")), float(data.get("to"))
        except (TypeError, ValueError):
            return self._error(400, "Give from and to as Unix seconds.")
        if not (end > start) or start < 0 or end > 1e11:
            return self._error(400, "Choose a range with an end after its start.")
        if end - start > MAX_CLIP_S:
            return self._error(400, "Choose at most 10 minutes for a clip.", "too_long")
        now = time.time()
        tickets = self.server.clip_tickets
        for key in [k for k, v in tickets.items() if v["expires"] < now]:
            tickets.pop(key, None)
        ticket = secrets.token_urlsafe(24)
        frames = sum(m["frames"] for m in self.server.history.minutes(camera_id, start, end))
        tickets[ticket] = {"camera": camera_id, "from": int(start), "to": int(end) + (end % 1 > 0),
                           "download": bool(data.get("download")), "expires": now + CLIP_TICKET_S,
                           "frames": frames}
        self._json(200, {"url": f"/clip/{ticket}"})

    def _clip_stream(self, ticket: str) -> None:
        """Stream a clip from the camera. Play: multipart/x-mixed-replace that
        an <img> shows, paced to about the recorded frame rate. Download: the
        masked JPEGs back to back (.mjpg, plays in VLC or `ffplay -f mjpeg`)."""
        info = self.server.clip_tickets.get(ticket)
        if not info or info["expires"] < time.time():
            return self._error(404, "That clip link has expired. Choose the range again.")
        cam = self.server.store.get(info["camera"])
        if cam is None:
            return self._error(404, "No such camera.")
        lock = self.server.camera_lock(cam.id)
        if not lock.acquire(timeout=2.0):
            return self._error(409, "The camera is still busy with another picture or clip.")
        self.server.camera_busy[cam.id] = "clip"
        try:
            path = f"/api/v1/clip.mjpg?from={iso(info['from'])}&to={iso(info['to'])}"
            try:
                upstream = camera.open_stream(cam.host, path, self._credential(cam), timeout=30.0)
            except camera.CameraError as exc:
                return self._error(exc.status if exc.status in (400, 401, 404) else 502, str(exc))
            with upstream:
                self._relay_clip(upstream, info, cam.id)
        finally:
            lock.release()

    def _relay_clip(self, upstream, info: dict, camera_id: str) -> None:
        download = info["download"]
        self.send_response(200)
        if download:
            stamp = time.strftime("%Y%m%d-%H%M%S", time.localtime(info["from"]))
            self.send_header("Content-Type", "video/x-motion-jpeg")
            self.send_header("Content-Disposition", f'attachment; filename="{camera_id}-{stamp}.mjpg"')
        else:
            self.send_header("Content-Type", f"multipart/x-mixed-replace; boundary={CLIP_BOUNDARY}")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True
        # Play at about the recorded rate; the camera may be slower (it masks every frame).
        span = max(1, info["to"] - info["from"])
        gap = span / info["frames"] if info["frames"] else 0.0
        gap = min(gap, 2.0)
        splitter = camera.JpegSplitter()
        next_at = time.monotonic()
        try:
            while True:
                chunk = upstream.read(16384)
                frames = splitter.feed(chunk) if chunk else splitter.finish()
                for jpeg in frames:
                    if download:
                        self.wfile.write(jpeg)
                        continue
                    wait = next_at - time.monotonic()
                    if wait > 0:
                        time.sleep(wait)
                    next_at = max(next_at, time.monotonic()) + gap
                    self.wfile.write(
                        f"--{CLIP_BOUNDARY}\r\nContent-Type: image/jpeg\r\nContent-Length: {len(jpeg)}\r\n\r\n".encode()
                        + jpeg + b"\r\n")
                    self.wfile.flush()
                if not chunk:
                    break
            if not download:
                self.wfile.write(f"--{CLIP_BOUNDARY}--\r\n".encode())
        except (OSError, TimeoutError, http.client.HTTPException):
            pass  # the viewer closed the page, or the camera stopped sending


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
        busy = self.server.busy_with(camera_id) if path == "/api/v1/frame.jpg" else ""
        if busy:
            # This companion is reading a recorded picture or clip from the
            # camera: the live view gives way, as the firmware does (and older
            # firmware, which cannot say so, would only stall).
            return self._send(503, json.dumps({
                "error": "Live view paused while the camera answers another request.",
                "live": "paused", "reason": "request", "request": busy, "waiting": 1,
            }).encode(), "application/json",
                {"X-Cambot-Live": "paused", "Retry-After": "1"})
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


def make_server(port: int = 8766, store: CameraStore | None = None, sync: bool = False) -> CompanionServer:
    """sync=True starts the background history sync (the `cambot` command does)."""
    return CompanionServer(port, store or CameraStore(), sync=sync)

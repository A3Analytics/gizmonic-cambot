"""Companion app: camera store, local server guard, add-camera and the proxy.

A fake camera on 127.0.0.1 stands in for the board until the LAN simulator
(T-4) exists.
"""

from __future__ import annotations

import json
import os
import stat
import threading
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

from cambot.server import camera_path_allowed, make_server
from cambot.store import Camera, CameraStore, normalize_host

PASSWORD = "fake-camera-password"
TOKEN = "cbt_" + "0123456789abcdef" * 2
JPEG = b"\xff\xd8\xff\xe0fake-jpeg\xff\xd9"


class FakeCamera(BaseHTTPRequestHandler):
    seen: list[tuple[str, str, str]] = []
    tokens: dict[str, int] = {}  # value -> id
    has_tokens = True  # False: firmware from before /api/v1/tokens
    limited = False

    def log_message(self, *args):
        pass

    def _authed(self) -> bool:
        value = self.headers.get("Authorization", "").removeprefix("Bearer ")
        return value in FakeCamera.tokens or (value == PASSWORD and not FakeCamera.has_tokens)

    def _send(self, status, body, ctype="application/json", extra=None):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        FakeCamera.seen.append(("GET", self.path, self.headers.get("Authorization", "")))
        if self.path == "/api/v1/ping":
            return self._send(200, b'{"ok":true,"id":"cambot-ab12","fw":"test"}')
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if self.path == "/api/v1/status":
            return self._send(200, b'{"ok":true}')
        if self.path == "/api/v1/tokens" and FakeCamera.has_tokens:
            me = FakeCamera.tokens[self.headers["Authorization"].removeprefix("Bearer ")]
            items = [{"id": i, "name": "n", "created": None, "current": i == me} for i in FakeCamera.tokens.values()]
            return self._send(200, json.dumps({"tokens": items}).encode())
        if self.path == "/api/v1/frame.jpg":
            return self._send(200, JPEG, "image/jpeg", {"X-Cambot-Privacy": "masked", "X-Secret": "x"})
        return self._send(404, b'{"error":"nope"}')

    def do_POST(self):
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length)
        FakeCamera.seen.append(("POST", self.path, body.decode()))
        if self.path == "/api/v1/tokens" and not FakeCamera.has_tokens:
            return self._send(404, b"Nothing matches the given URI", "text/plain")
        if self.path == "/api/v1/tokens":
            if FakeCamera.limited:
                return self._send(429, b'{"error":"rate_limited","retry_after":4}')
            data = json.loads(body)
            if data.get("password") != PASSWORD:
                return self._send(401, b'{"error":"password"}')
            value = TOKEN if TOKEN not in FakeCamera.tokens else "cbt_" + f"{len(FakeCamera.tokens):032x}"
            FakeCamera.tokens[value] = len(FakeCamera.tokens) + 1
            reply = {"id": FakeCamera.tokens[value], "name": data["name"], "created": None, "token": value}
            return self._send(201, json.dumps(reply).encode())
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        return self._send(200, body)

    def do_DELETE(self):
        FakeCamera.seen.append(("DELETE", self.path, ""))
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        wanted = int(self.path.rsplit("/", 1)[1])
        for value, i in list(FakeCamera.tokens.items()):
            if i == wanted:
                del FakeCamera.tokens[value]
                self.send_response(204)
                self.end_headers()
                return
        return self._send(404, b'{"error":"token"}')


@pytest.fixture
def fake_camera():
    srv = ThreadingHTTPServer(("127.0.0.1", 0), FakeCamera)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    FakeCamera.seen = []
    FakeCamera.tokens = {}
    FakeCamera.has_tokens = True
    FakeCamera.limited = False
    yield f"127.0.0.1:{srv.server_address[1]}"
    srv.shutdown()
    srv.server_close()


@pytest.fixture
def companion(tmp_path):
    srv = make_server(0, CameraStore(tmp_path))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield srv
    srv.shutdown()
    srv.server_close()


def call(srv, path, method="GET", body=None, headers=None, client=True):
    port = srv.server_address[1]
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method,
                                 data=json.dumps(body).encode() if body is not None else None)
    if client:
        req.add_header("X-Cambot-Client", "1")
    if body is not None:
        req.add_header("Content-Type", "application/json")
    for k, v in (headers or {}).items():
        req.add_header(k, v)
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, resp.read(), resp.headers
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read(), exc.headers


# ---- store ---------------------------------------------------------------

def test_tokens_kept_apart_and_private(tmp_path):
    store = CameraStore(tmp_path)
    store.save(Camera("cam1", "10.0.0.5", "Bench", "t"), "secret-token")
    assert "secret-token" not in store.cameras_path.read_text()
    assert store.token("cam1") == "secret-token"
    if os.name != "nt":
        assert stat.S_IMODE(store.tokens_path.stat().st_mode) == 0o600
    assert store.remove("cam1")
    assert store.token("cam1") == ""
    assert store.list() == []


@pytest.mark.parametrize("raw,expected", [
    ("192.168.1.42", "192.168.1.42"),
    (" cambot-ab12.local ", "cambot-ab12.local"),
    ("10.0.0.5:8080", "10.0.0.5:8080"),
])
def test_normalize_host_accepts(raw, expected):
    assert normalize_host(raw) == expected


@pytest.mark.parametrize("raw", ["", "http://10.0.0.5", "10.0.0.5/x", "a@b", "10.0.0.5:0", "bad host", "x:y"])
def test_normalize_host_rejects(raw):
    with pytest.raises(ValueError):
        normalize_host(raw)


@pytest.mark.parametrize("path,ok", [
    ("/api/v1/frame.jpg", True),
    ("/api/v1/frame/1700000000.jpg", True),
    ("/mcp", True),
    ("/api/v1/../../etc", False),
    ("/api/v1/%2e%2e/x", False),
    ("/api/register", False),
    ("/", False),
])
def test_camera_path_allowed(path, ok):
    assert camera_path_allowed(path) is ok


# ---- server guard --------------------------------------------------------

def test_static_index_served(companion):
    status, body, headers = call(companion, "/", client=False)
    assert status == 200 and b"<title>Cambot</title>" in body
    assert "script-src 'self'" in headers["Content-Security-Policy"]


def test_api_needs_client_header(companion):
    status, _, _ = call(companion, "/api/cameras", client=False)
    assert status == 403


def test_foreign_host_refused(companion):
    status, _, _ = call(companion, "/api/cameras", headers={"Host": "evil.example:80"})
    assert status == 403


def test_foreign_origin_refused(companion):
    status, _, _ = call(companion, "/api/cameras", headers={"Origin": "http://evil.example"})
    assert status == 403


# ---- add camera and proxy ------------------------------------------------

def test_add_camera_wrong_password(companion, fake_camera):
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": "nope"})
    assert status == 400
    assert "did not accept" in json.loads(body)["error"]
    assert companion.store.list() == []


def test_add_camera_and_live_frame(companion, fake_camera):
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 200, body
    assert json.loads(body)["id"] == "cambot-ab12"

    # The token is saved, never the password; its name says which computer.
    assert companion.store.token("cambot-ab12") == TOKEN
    assert PASSWORD not in companion.store.tokens_path.read_text()
    login = next(json.loads(b) for m, p, b in FakeCamera.seen if p == "/api/v1/tokens")
    assert login["name"].startswith("cambot on ") and len(login["name"]) <= 31

    status, body, _ = call(companion, "/api/cameras")
    cams = json.loads(body)["cameras"]
    assert [(c["id"], c["online"]) for c in cams] == [("cambot-ab12", True)]
    assert TOKEN not in body.decode()

    status, body, headers = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 200 and body == JPEG
    assert headers["Content-Type"] == "image/jpeg"
    assert headers["X-Cambot-Privacy"] == "masked"
    assert headers.get("X-Secret") is None
    assert ("GET", "/api/v1/frame.jpg", f"Bearer {TOKEN}") in FakeCamera.seen


def test_proxy_post_and_refusals(companion, fake_camera):
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    status, body, _ = call(companion, "/cam/cambot-ab12/mcp", "POST", {"jsonrpc": "2.0", "id": 1})
    assert status == 200 and json.loads(body)["id"] == 1

    status, _, _ = call(companion, "/cam/cambot-ab12/api/register")
    assert status == 404
    status, _, _ = call(companion, "/cam/unknown/api/v1/frame.jpg")
    assert status == 404


def test_unreachable_camera_reports_cleanly(companion):
    companion.store.save(Camera("gone", "127.0.0.1:9", "Gone", "t"), TOKEN)
    status, body, _ = call(companion, "/cam/gone/api/v1/frame.jpg")
    assert status == 502
    message = json.loads(body)["error"]
    assert "Could not reach" in message and TOKEN not in message


def test_forget_camera(companion, fake_camera):
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    status, _, _ = call(companion, "/api/cameras/cambot-ab12", "DELETE")
    assert status == 200
    assert companion.store.token("cambot-ab12") == ""


def test_add_camera_rate_limited(companion, fake_camera):
    FakeCamera.limited = True
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 429
    assert "Wait 4 seconds" in json.loads(body)["error"]
    assert companion.store.list() == []


def test_adding_again_revokes_the_old_token(companion, fake_camera):
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    first = companion.store.token("cambot-ab12")
    status, _, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 200
    second = companion.store.token("cambot-ab12")
    assert second != first and second.startswith("cbt_")
    assert list(FakeCamera.tokens) == [second]


def test_saved_password_is_swapped_for_a_token(companion, fake_camera):
    # A camera saved by an older companion holds the password itself.
    companion.store.save(Camera("cambot-ab12", fake_camera, "Bench", "t"), PASSWORD)
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 200 and body == JPEG
    assert companion.store.token("cambot-ab12") == TOKEN
    assert ("GET", "/api/v1/frame.jpg", f"Bearer {TOKEN}") in FakeCamera.seen


def test_firmware_without_tokens_keeps_the_password(companion, fake_camera):
    FakeCamera.has_tokens = False
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 200, body
    assert companion.store.token("cambot-ab12") == PASSWORD
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 200 and body == JPEG
    assert companion.store.token("cambot-ab12") == PASSWORD

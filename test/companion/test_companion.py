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

from cambot import camera
from cambot.server import _proxy_timeout, camera_path_allowed, make_server
from cambot.store import Camera, CameraStore, normalize_host

PASSWORD = "fake-camera-password"
TOKEN = "cbt_" + "0123456789abcdef" * 2
SETUP_CODE = "ABCDEFGHJK23"
NEW_PASSWORD = "new-camera-pass!"
JPEG = b"\xff\xd8\xff\xe0fake-jpeg\xff\xd9"


class FakeCamera(BaseHTTPRequestHandler):
    seen: list[tuple[str, str, str]] = []
    tokens: dict[str, int] = {}  # value -> id
    has_tokens = True  # False: firmware from before /api/v1/tokens
    limited = False
    # First-run setup (A-5). A fresh fixture is an already configured camera.
    configured = True
    has_setup = True  # False: firmware from before /api/v1/setup
    setup_code = SETUP_CODE
    boot_pressed = False
    setup_limited = False  # answer 429 with only a Retry-After header
    setup_gives_token = True
    has_settings = False  # firmware older than the settings API answers 404
    settings: dict = {}
    zones = ["America/New_York", "Europe/London", "UTC"]
    password = PASSWORD
    example: tuple = ()  # (Content-Type, bytes) of the last example picture stored

    def log_message(self, *args):
        pass

    def _authed(self) -> bool:
        value = self.headers.get("Authorization", "").removeprefix("Bearer ")
        return value in FakeCamera.tokens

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
        if self.path == "/health":
            return self._send(200, json.dumps({"status": "ok" if FakeCamera.configured else "setup",
                                               "id": "cambot-ab12", "configured": FakeCamera.configured}).encode())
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
        if self.path == "/api/v1/setup":
            return self._setup(json.loads(body))
        if self.path == "/api/v1/tokens" and not FakeCamera.configured:
            return self._send(409, b'{"error":"not_configured"}')
        if self.path == "/api/v1/tokens":
            if FakeCamera.limited:
                return self._send(429, b'{"error":"rate_limited","retry_after":4}')
            data = json.loads(body)
            if data.get("password") != FakeCamera.password:
                return self._send(401, b'{"error":"password"}')
            value = TOKEN if TOKEN not in FakeCamera.tokens else "cbt_" + f"{len(FakeCamera.tokens):032x}"
            FakeCamera.tokens[value] = len(FakeCamera.tokens) + 1
            reply = {"id": FakeCamera.tokens[value], "name": data["name"], "created": None, "token": value}
            return self._send(201, json.dumps(reply).encode())
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if self.path == "/api/v1/settings":
            if not FakeCamera.has_settings:
                return self._send(404, b"Nothing matches the given URI", "text/plain")
            data = json.loads(body)
            if "tz" in data and data["tz"] not in FakeCamera.zones:
                return self._send(400, b'{"error":"invalid","field":"tz"}')
            FakeCamera.settings.update(data)
            return self._send(200, json.dumps(FakeCamera.settings).encode())
        return self._send(200, body)

    def _new_token(self):
        value = TOKEN if TOKEN not in FakeCamera.tokens else "cbt_" + f"{len(FakeCamera.tokens):032x}"
        FakeCamera.tokens[value] = len(FakeCamera.tokens) + 1
        return value

    def _setup(self, data):
        # Like setup_page.c: the code, or a recent BOOT press without one.
        if not FakeCamera.has_setup:
            return self._send(404, b"Nothing matches the given URI", "text/plain")
        if FakeCamera.setup_limited:
            self.send_response(429)
            self.send_header("Retry-After", "7")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if "code" in data:
            if data["code"] != FakeCamera.setup_code:
                return self._send(403, b'{"error":"code"}')
        elif not FakeCamera.boot_pressed:
            return self._send(403, b'{"error":"boot"}')
        if not isinstance(data.get("password"), str) or not 10 <= len(data["password"]) <= 64:
            return self._send(400, b'{"error":"password"}')
        FakeCamera.configured = True
        FakeCamera.password = data["password"]
        FakeCamera.tokens = {}
        reply = {"ok": True, "id": "cambot-ab12"}
        if FakeCamera.setup_gives_token and data.get("token_name"):
            reply.update(token=self._new_token(), token_id=1, created=None)
        return self._send(200, json.dumps(reply).encode())


    def do_PUT(self):
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length)
        FakeCamera.seen.append(("PUT", self.path, body.decode(errors="replace")))
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if "/examples/" in self.path:
            FakeCamera.example = (self.headers.get("Content-Type"), body)
            return self._send(200, b'{"ok":true}')
        if self.path == "/api/v1/keys/jev":
            return self._send(200, b'{"keys":{"jev":{"set":true,"last4":"wxyz"}}}')
        return self._send(200, body)

    def do_DELETE(self):
        FakeCamera.seen.append(("DELETE", self.path, ""))
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if self.path == "/api/v1/keys/jev":
            return self._send(200, b'{"keys":{"jev":{"set":false,"last4":null}}}')
        if self.path.startswith("/api/v1/nouls/"):
            self.send_response(204)
            self.end_headers()
            return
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
    FakeCamera.example = ()
    FakeCamera.tokens = {}
    FakeCamera.has_tokens = True
    FakeCamera.limited = False
    FakeCamera.configured = True
    FakeCamera.has_setup = True
    FakeCamera.setup_code = SETUP_CODE
    FakeCamera.boot_pressed = False
    FakeCamera.setup_limited = False
    FakeCamera.setup_gives_token = True
    FakeCamera.has_settings = False
    FakeCamera.settings = {}
    FakeCamera.password = PASSWORD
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


def test_proxy_puts_and_deletes_keys_and_nouls(companion, fake_camera):
    """The Scene page sets and clears keys and deletes nouls through the proxy."""
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/keys/jev", "PUT", {"key": "k" * 20})
    assert status == 200 and json.loads(body)["keys"]["jev"]["last4"] == "wxyz"
    assert ("PUT", "/api/v1/keys/jev", json.dumps({"key": "k" * 20})) in FakeCamera.seen
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/keys/jev", "DELETE")
    assert status == 200 and json.loads(body)["keys"]["jev"]["set"] is False
    status, body, _ = call(companion, "/cam/cambot-ab12/api/v1/nouls/hand", "DELETE")
    assert status == 204 and body == b""
    assert ("DELETE", "/api/v1/nouls/hand", "") in FakeCamera.seen
    status, _, _ = call(companion, "/cam/cambot-ab12/api/v1/../x", "DELETE")
    assert status == 404
    status, _, _ = call(companion, "/cam/cambot-ab12/api/v1/keys/jev", "PATCH")
    assert status in (404, 405, 501)


def test_proxy_stores_an_example_picture_as_sent(companion, fake_camera):
    """The Scene page's example pictures (A-10): JPEG bytes reach the camera
    unchanged, with their type."""
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    jpeg = b"\xff\xd8\xff\xe0" + bytes(range(256)) * 200 + b"\xff\xd9"  # 51 KB, not text
    port = companion.server_address[1]
    req = urllib.request.Request(f"http://127.0.0.1:{port}/cam/cambot-ab12/api/v1/nouls/hand/examples/yes-1",
                                 method="PUT", data=jpeg)
    req.add_header("X-Cambot-Client", "1")
    req.add_header("Content-Type", "image/jpeg")
    with urllib.request.urlopen(req, timeout=10) as resp:
        assert resp.status == 200
    assert FakeCamera.example == ("image/jpeg", jpeg)


def test_noul_tests_wait_for_the_model():
    """A noul test blocks on the camera for up to 45 s while JEV answers."""
    assert _proxy_timeout("/api/v1/nouls/test") > 45
    assert _proxy_timeout("/mcp") == 30.0
    assert _proxy_timeout("/api/v1/frame.jpg") == 8.0
    assert _proxy_timeout("/api/v1/nouls/hand/examples/yes-1") == 20.0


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


def test_firmware_without_tokens_is_refused(companion, fake_camera):
    FakeCamera.has_tokens = False
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})
    assert status == 502
    assert "too old" in json.loads(body)["error"]
    assert companion.store.list() == []



# ---- first-run setup (A-5) -----------------------------------------------

@pytest.fixture
def new_camera(fake_camera):
    """The fake camera with no admin password yet, as after Improv Wi-Fi setup."""
    FakeCamera.configured = False
    return fake_camera


def setup_calls():
    return [json.loads(b) for m, p, b in FakeCamera.seen if m == "POST" and p == "/api/v1/setup"]


def assert_no_secrets(companion, *texts):
    saved = companion.store.cameras_path.read_text() if companion.store.cameras_path.exists() else ""
    saved += companion.store.tokens_path.read_text() if companion.store.tokens_path.exists() else ""
    for secret in (NEW_PASSWORD, SETUP_CODE):
        assert secret not in saved
        for text in texts:
            assert secret not in (text.decode() if isinstance(text, bytes) else text)


@pytest.mark.parametrize("raw", [
    "ABCDEFGHJK23",
    " abcd-efgh-jk23 ",
    "http://192.168.1.42/setup#code=ABCDEFGHJK23",
    "code=abcdefghjk23",
])
def test_parse_setup_code(raw):
    from cambot.camera import parse_setup_code
    assert parse_setup_code(raw) == SETUP_CODE


@pytest.mark.parametrize("raw", ["", "ABCDEFGHJK2", "ABCDEFGHJK230", "ABCDEFGHJK10", "http://x/setup"])
def test_parse_setup_code_rejects(raw):
    from cambot.camera import parse_setup_code
    with pytest.raises(ValueError) as info:
        parse_setup_code(raw)
    assert raw.strip() not in str(info.value) or not raw.strip()


@pytest.mark.parametrize("password,ok", [
    ("0123456789", True), ("x" * 64, True), ("short", False), ("x" * 65, False),
    ("has a space1", False), ("café-café-x", False),
])
def test_password_rules_match_firmware(password, ok):
    from cambot.camera import password_problem
    assert (password_problem(password) == "") is ok


def test_setup_with_link_saves_token(companion, new_camera):
    link = f"http://{new_camera}/setup#code={SETUP_CODE.lower()}"
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": link, "password": NEW_PASSWORD})
    assert status == 200, body
    data = json.loads(body)
    assert data["id"] == "cambot-ab12" and data["setup"] is True
    assert companion.store.token("cambot-ab12") == TOKEN
    sent = setup_calls()
    assert sent == [{"password": NEW_PASSWORD, "code": SETUP_CODE, "token_name": sent[0]["token_name"]}]
    assert sent[0]["token_name"].startswith("cambot on ")
    assert FakeCamera.configured
    assert_no_secrets(companion, body)

    # The token works through the proxy, as for a camera added by password.
    status, frame, _ = call(companion, "/cam/cambot-ab12/api/v1/frame.jpg")
    assert status == 200 and frame == JPEG


def test_setup_with_boot_press(companion, new_camera):
    FakeCamera.boot_pressed = True
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "boot": True, "password": NEW_PASSWORD})
    assert status == 200, body
    assert "code" not in setup_calls()[0]
    assert companion.store.token("cambot-ab12") == TOKEN


def test_setup_without_boot_press(companion, new_camera):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "boot": True, "password": NEW_PASSWORD})
    assert status == 403
    data = json.loads(body)
    assert data["code"] == "boot" and "BOOT" in data["error"]
    assert companion.store.list() == []


def test_setup_wrong_or_expired_code(companion, new_camera):
    FakeCamera.setup_code = "ZZZZZZZZZZZZ"  # the camera's code expired or was replaced
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 403
    data = json.loads(body)
    assert data["code"] == "code" and "30 minutes" in data["error"]
    assert companion.store.list() == []
    assert_no_secrets(companion, body)


def test_setup_rate_limited_uses_retry_after(companion, new_camera):
    FakeCamera.setup_limited = True
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 429
    data = json.loads(body)
    assert data["code"] == "rate_limited" and "Wait 7 seconds" in data["error"]


def test_setup_refuses_configured_camera(companion, fake_camera):
    # Setup on a camera with a password would reset it and revoke every token.
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": fake_camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 409
    assert json.loads(body)["code"] == "configured"
    assert setup_calls() == []


def test_reset_configured_camera_with_boot(companion, fake_camera):
    # A forgotten password: BOOT press plus an explicit reset.
    FakeCamera.boot_pressed = True
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": fake_camera, "boot": True, "reset": True, "password": NEW_PASSWORD})
    assert status == 200, body
    assert "code" not in setup_calls()[0]
    assert FakeCamera.password == NEW_PASSWORD
    assert companion.store.token("cambot-ab12") == TOKEN
    assert_no_secrets(companion, body)


def test_reset_without_boot_press(companion, fake_camera):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": fake_camera, "boot": True, "reset": True, "password": NEW_PASSWORD})
    assert status == 403 and json.loads(body)["code"] == "boot"
    assert companion.store.list() == []


def test_reset_needs_boot_not_code(companion, fake_camera):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": fake_camera, "code": SETUP_CODE, "reset": True, "password": NEW_PASSWORD})
    assert status == 400 and "BOOT" in json.loads(body)["error"]
    assert setup_calls() == []


def test_setup_refuses_boot_on_configured_camera_without_reset(companion, fake_camera):
    FakeCamera.boot_pressed = True
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": fake_camera, "boot": True, "password": NEW_PASSWORD})
    assert status == 409 and json.loads(body)["code"] == "configured"
    assert setup_calls() == []


@pytest.mark.parametrize("password", ["short", "has spaces in it", "x" * 65])
def test_setup_checks_password_before_calling_camera(companion, new_camera, password):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": SETUP_CODE, "password": password})
    assert status == 400 and json.loads(body)["code"] == "password"
    assert password not in body.decode()
    assert FakeCamera.seen == []


def test_setup_checks_code_format(companion, new_camera):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": "not-a-code", "password": NEW_PASSWORD})
    assert status == 400 and json.loads(body)["code"] == "code_format"
    assert FakeCamera.seen == []


def test_setup_on_old_firmware(companion, new_camera):
    FakeCamera.has_setup = False
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 502 and json.loads(body)["code"] == "old_firmware"


def test_setup_without_returned_token_logs_in(companion, new_camera):
    FakeCamera.setup_gives_token = False
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": new_camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 200, body
    assert companion.store.token("cambot-ab12") == TOKEN


def test_add_unconfigured_camera_points_to_setup(companion, new_camera):
    status, body, _ = call(companion, "/api/cameras", "POST", {"host": new_camera, "password": PASSWORD})
    assert status == 409
    assert json.loads(body)["code"] == "not_configured"


def setup_done(companion, camera):
    status, body, _ = call(companion, "/api/cameras/setup", "POST",
                           {"host": camera, "code": SETUP_CODE, "password": NEW_PASSWORD})
    assert status == 200, body


def test_details_before_settings_api(companion, new_camera):
    setup_done(companion, new_camera)
    status, body, _ = call(companion, "/api/cameras/cambot-ab12/details", "POST",
                           {"name": "Bench OT-2", "tz": "Europe/London"})
    assert status == 200, body
    assert json.loads(body)["camera"] == "later"
    assert companion.store.get("cambot-ab12").name == "Bench OT-2"


def test_details_with_settings_api(companion, new_camera):
    FakeCamera.has_settings = True
    setup_done(companion, new_camera)
    status, body, _ = call(companion, "/api/cameras/cambot-ab12/details", "POST",
                           {"name": "Bench OT-2", "tz": "America/New_York"})
    assert status == 200 and json.loads(body)["camera"] == "saved"
    assert FakeCamera.settings == {"name": "Bench OT-2", "tz": "America/New_York"}
    assert ("POST", "/api/v1/settings", json.dumps(FakeCamera.settings)) in FakeCamera.seen


def test_details_zone_the_camera_lacks(companion, new_camera):
    FakeCamera.has_settings = True
    setup_done(companion, new_camera)
    status, body, _ = call(companion, "/api/cameras/cambot-ab12/details", "POST",
                           {"name": "Bench OT-2", "tz": "Asia/Kathmandu"})
    reply = json.loads(body)
    assert status == 200 and reply["camera"] == "error"
    assert "Asia/Kathmandu" in reply["message"]
    assert FakeCamera.settings == {}


@pytest.mark.parametrize("payload", [{"tz": "not a zone"}, {"tz": "../etc"}, {"name": "x" * 65}])
def test_details_rejects_bad_values(companion, new_camera, payload):
    setup_done(companion, new_camera)
    status, _, _ = call(companion, "/api/cameras/cambot-ab12/details", "POST", payload)
    assert status == 400


def test_discover_marks_new_cameras(companion, new_camera, monkeypatch):
    from cambot import discovery
    monkeypatch.setattr(discovery, "available", lambda: True)
    monkeypatch.setattr(discovery, "browse", lambda: [
        {"name": "cambot-ab12", "host": new_camera, "id": "cambot-ab12", "fw": "", "configured": None},
        {"name": "cambot-cd34", "host": "127.0.0.1:9", "id": "cambot-cd34", "fw": "", "configured": True},
    ])
    status, body, _ = call(companion, "/api/discover")
    found = {c["id"]: c["configured"] for c in json.loads(body)["cameras"]}
    assert found == {"cambot-ab12": False, "cambot-cd34": True}


# ---- a token for an AI app (C-6) ---------------------------------------------

@pytest.fixture
def saved_camera(companion, fake_camera):
    assert call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": PASSWORD})[0] == 200
    FakeCamera.seen.clear()
    return fake_camera


def mcp_token(companion, password=PASSWORD, name="Cursor on my laptop", camera_id="cambot-ab12"):
    status, body, _ = call(companion, f"/api/cameras/{camera_id}/mcp-token", "POST",
                           {"password": password, "name": name})
    return status, json.loads(body)


def test_mcp_token_is_new_named_and_not_saved(companion, saved_camera):
    status, data = mcp_token(companion)
    assert status == 200, data
    assert data["url"] == f"http://{saved_camera}/mcp" and data["stable"] is False
    assert data["token"].startswith("cbt_") and data["token"] != TOKEN
    login = next(json.loads(b) for m, p, b in FakeCamera.seen if (m, p) == ("POST", "/api/v1/tokens"))
    assert login == {"password": PASSWORD, "name": "Cursor on my laptop"}
    # This computer keeps its own token, and neither the new one nor the password.
    assert companion.store.token("cambot-ab12") == TOKEN
    for path in companion.store.root.rglob("*"):
        if path.is_file():
            assert data["token"].encode() not in path.read_bytes() and PASSWORD.encode() not in path.read_bytes()


def test_mcp_token_uses_the_mdns_name_when_it_works(companion, saved_camera, monkeypatch):
    monkeypatch.setattr(camera, "mdns_answers", lambda mdns, camera_id: True)
    _, data = mcp_token(companion)
    assert data["url"] == "http://cambot-ab12.local/mcp" and data["stable"] is True


def test_mcp_token_refusals(companion, saved_camera):
    status, data = mcp_token(companion, password="not-the-password")
    assert status == 400 and "did not accept that password" in data["error"]
    assert "not-the-password" not in data["error"]
    assert mcp_token(companion, camera_id="cambot-none")[0] == 404
    FakeCamera.seen.clear()
    assert mcp_token(companion, password="")[0] == 400
    for name in ("", "x" * 32, 'a "quote"', "back\\slash", "caf\u00e9"):
        status, data = mcp_token(companion, name=name)
        assert (status, data["code"]) == (400, "name"), name
    assert not [p for m, p, b in FakeCamera.seen if m == "POST"]


def test_mcp_token_not_asked_of_another_device(companion, saved_camera, monkeypatch):
    monkeypatch.setattr(camera, "ping", lambda host, timeout=3.0: {"id": "cambot-zz99"})
    assert mcp_token(companion)[0] == 502
    assert not [p for m, p, b in FakeCamera.seen if m == "POST"]


# ---- apps and computers with access (X-1) --------------------------------------

def tokens(companion, method="GET", token_id="", camera_id="cambot-ab12"):
    path = f"/api/cameras/{camera_id}/tokens" + (f"/{token_id}" if token_id else "")
    status, body, _ = call(companion, path, method)
    return status, json.loads(body)


def test_tokens_are_listed_without_values_and_removed(companion, saved_camera):
    _, made = mcp_token(companion)
    status, data = tokens(companion)
    assert status == 200
    assert [(t["id"], t["current"]) for t in data["tokens"]] == [(1, True), (2, False)]
    assert all(set(t) == {"id", "name", "created", "current"} for t in data["tokens"])
    assert TOKEN not in json.dumps(data) and made["token"] not in json.dumps(data)

    assert tokens(companion, "DELETE", "2") == (200, {"ok": True})
    assert made["token"] not in FakeCamera.tokens and TOKEN in FakeCamera.tokens
    assert tokens(companion, "DELETE", "2")[0] == 200  # already gone


def test_this_computers_own_token_is_not_removed(companion, saved_camera):
    status, data = tokens(companion, "DELETE", "1")
    assert (status, data["code"]) == (409, "current")
    assert TOKEN in FakeCamera.tokens


def test_tokens_errors(companion, saved_camera):
    assert tokens(companion, camera_id="cambot-none")[0] == 404
    assert call(companion, "/api/cameras/cambot-ab12/tokens", "DELETE")[0] == 404
    assert companion.store.get("cambot-ab12") is not None
    FakeCamera.tokens.clear()  # someone reset the camera's password
    status, data = tokens(companion)
    assert status == 400 and "did not accept this computer" in data["error"]
